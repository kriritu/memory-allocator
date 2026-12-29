// Randomised test: mixes malloc, free and realloc, checks that no payload is
// ever corrupted, and verifies every heap invariant as it goes.
#include "mm.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                  \
        }                                                                  \
    } while (0)

namespace {

struct Allocation {
    unsigned char *ptr;
    std::size_t size;
    unsigned char fill;
};

void check_fill(const Allocation &a, std::size_t n) {
    for (std::size_t i = 0; i < n; i++)
        CHECK(a.ptr[i] == a.fill);
}

std::size_t random_size(std::mt19937 &rng) {
    const auto roll = rng() % 1000;
    if (roll < 800) return 1 + rng() % 512;
    if (roll < 995) return 1 + rng() % 16384;
    return MMAP_THRESHOLD - 64 + rng() % (2 * MMAP_THRESHOLD);
}

bool is_mapped(void *p) {
    const auto page = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
    unsigned char status;
    return mincore(reinterpret_cast<void *>(reinterpret_cast<std::uintptr_t>(p) & ~(page - 1)),
                   1, &status) == 0;
}

// Regression: large blocks were never unmapped, because the stored size was
// overwritten with 0 right after being written.
void test_mmap_is_released() {
    void *p = mm_malloc(200000);
    CHECK(p != nullptr && is_mapped(p));
    mm_free(p);
    CHECK(!is_mapped(p));
}

// Regression: mm_free() decided whether a block was mmapped by looking at the
// word before its header, which is the previous block's footer. A small block
// after a free block of 128 KB or more was passed to munmap() and leaked.
void test_small_block_after_big_free_block() {
    std::vector<void *> blocks(64);
    for (void *&b : blocks) b = mm_malloc(4080);
    void *guard = mm_malloc(64);
    for (void *b : blocks) mm_free(b);
    CHECK(mm_checkheap() == 0);
    const std::size_t before = mm_heap_bytes();
    void *big = mm_malloc(100000); // two of these fit only if all blocks were freed
    void *big2 = mm_malloc(100000);
    CHECK(big != nullptr && big2 != nullptr && mm_heap_bytes() == before);
    mm_free(big);
    mm_free(big2);
    mm_free(guard);
}

void test_realloc_across_threshold() {
    Allocation a{static_cast<unsigned char *>(mm_malloc(1000)), 1000, 0x5A};
    std::memset(a.ptr, a.fill, a.size);
    for (std::size_t size : {std::size_t{300000}, std::size_t{900000}, std::size_t{500}}) {
        a.ptr = static_cast<unsigned char *>(mm_realloc(a.ptr, size));
        CHECK(a.ptr != nullptr);
        check_fill(a, 500);
    }
    mm_free(a.ptr);
    CHECK(mm_checkheap() == 0);
}

void test_edge_cases() {
    CHECK(mm_malloc(0) == nullptr);
    CHECK(mm_malloc(SIZE_MAX) == nullptr);
    CHECK(mm_malloc(SIZE_MAX - 4096) == nullptr);
    mm_free(nullptr);
    void *p = mm_realloc(nullptr, 10);
    CHECK(p != nullptr);
    CHECK(mm_realloc(p, SIZE_MAX) == nullptr); // p stays valid
    CHECK(mm_realloc(p, 0) == nullptr);        // frees p
}

void test_random(unsigned seed, int steps) {
    std::mt19937 rng(seed);
    std::vector<Allocation> live;
    for (int step = 0; step < steps; step++) {
        const auto roll = rng() % 100;
        if (live.empty() || roll < 45) {
            Allocation a{nullptr, random_size(rng), static_cast<unsigned char>(rng())};
            a.ptr = static_cast<unsigned char *>(mm_malloc(a.size));
            CHECK(a.ptr != nullptr);
            CHECK(reinterpret_cast<std::uintptr_t>(a.ptr) % 16 == 0);
            std::memset(a.ptr, a.fill, a.size);
            live.push_back(a);
        } else {
            const std::size_t i = rng() % live.size();
            Allocation &a = live[i];
            if (roll < 85) {
                check_fill(a, a.size);
                mm_free(a.ptr);
                a = live.back();
                live.pop_back();
            } else {
                const std::size_t size = random_size(rng);
                a.ptr = static_cast<unsigned char *>(mm_realloc(a.ptr, size));
                CHECK(a.ptr != nullptr);
                check_fill(a, size < a.size ? size : a.size);
                a.size = size;
                std::memset(a.ptr, a.fill, a.size);
            }
        }
        if (step % 5000 == 0) // someone else moves the break: forces a new segment
            CHECK(sbrk(24) != reinterpret_cast<void *>(-1));
        if (step % 100 == 0)
            CHECK(mm_checkheap() == 0);
    }
    for (const Allocation &a : live) {
        check_fill(a, a.size);
        mm_free(a.ptr);
    }
    CHECK(mm_checkheap() == 0);
}

} // namespace

int main() {
    CHECK(mm_init() != nullptr);
    test_mmap_is_released();
    test_small_block_after_big_free_block();
    test_realloc_across_threshold();
    test_edge_cases();
    for (unsigned seed = 1; seed <= 5; seed++)
        test_random(seed, 40000);
    std::printf("%-20s all stress tests passed\n", mm_policy_name());
}
