// Replays a recorded allocation trace against the allocator and reports how
// much heap it needed and how fast it ran.
//   replay [--csv] trace.rep
//
// Peak fragmentation = 1 - (peak bytes in allocated blocks / heap bytes):
// the share of the heap that was not in use even at the busiest moment.
// Requests of MMAP_THRESHOLD bytes or more never touch the heap, so they are
// left out of both numbers.
#include "mm.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

struct Op {
    char kind;
    unsigned id;
    std::size_t size;
};

static std::size_t heap_block_bytes(void *p) {
    return p == nullptr || GET_MMAP(HDRP(p)) ? 0 : GET_SIZE(HDRP(p));
}

int main(int argc, char **argv) {
    const bool csv = argc == 3 && std::strcmp(argv[1], "--csv") == 0;
    if (argc != 2 && !csv) {
        std::fprintf(stderr, "usage: %s [--csv] trace.rep\n", argv[0]);
        return 2;
    }
    const char *path = argv[argc - 1];
    std::FILE *file = std::fopen(path, "r");
    unsigned blocks = 0;
    std::size_t count = 0;
    if (file == nullptr || std::fscanf(file, "%u %zu", &blocks, &count) != 2) {
        std::fprintf(stderr, "cannot read %s\n", path);
        return 2;
    }
    std::vector<Op> ops(count);
    for (Op &op : ops) {
        op.size = 0;
        const bool ok = std::fscanf(file, " %c %u", &op.kind, &op.id) == 2 && op.id < blocks &&
                        (op.kind == 'f' || std::fscanf(file, "%zu", &op.size) == 1);
        if (!ok) {
            std::fprintf(stderr, "malformed trace %s\n", path);
            return 2;
        }
    }
    std::fclose(file);
    std::vector<void *> ptrs(blocks, nullptr);

    if (mm_init() == nullptr) return 1;
    std::size_t in_use = 0, peak = 0;
    const auto start = std::chrono::steady_clock::now();
    for (const Op &op : ops) {
        void *&p = ptrs[op.id];
        in_use -= heap_block_bytes(p);
        if (op.kind == 'f') {
            mm_free(p);
            p = nullptr;
        } else {
            const std::size_t size = std::max<std::size_t>(op.size, 1);
            p = op.kind == 'a' ? mm_malloc(size) : mm_realloc(p, size);
            if (p == nullptr) {
                std::fprintf(stderr, "out of memory\n");
                return 1;
            }
        }
        in_use += heap_block_bytes(p);
        peak = std::max(peak, in_use);
    }
    const std::chrono::duration<double> seconds = std::chrono::steady_clock::now() - start;

    if (mm_checkheap() != 0) return 1;
    const double heap = static_cast<double>(mm_heap_bytes());
    const double fragmentation = 100.0 * (1.0 - static_cast<double>(peak) / heap);
    const double mops = static_cast<double>(count) / seconds.count() / 1e6;
    if (csv)
        std::printf("%s,%s,%zu,%zu,%.0f,%.2f,%.2f\n", path, mm_policy_name(), count, peak, heap,
                    fragmentation, mops);
    else
        std::printf("%-22s heap %8.0f KB  fragmentation %6.2f%%  %8.2f Mops/s\n",
                    mm_policy_name(), heap / 1024, fragmentation, mops);
}
