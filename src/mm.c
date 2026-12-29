#define _DEFAULT_SOURCE
#include "mm.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef PLACEMENT_POLICY
#define PLACEMENT_POLICY POLICY_FIRST_FIT
#endif

#define USES_FREE_LISTS (PLACEMENT_POLICY != POLICY_IMPLICIT_FIRST)

/* The heap is one or more segments, each contiguous:
 *   | link | prologue hdr | prologue ftr | blocks ... | epilogue hdr |
 * There is normally one segment. If something else in the process moves the
 * program break, the next sbrk() is not adjacent to our heap, so a new segment
 * is started. link holds the next segment's prologue payload, or 0. */
static char *heap_listp;   /* first segment's prologue payload */
static char *last_segment; /* most recent segment's prologue payload */
static char *heap_end;     /* one past the last epilogue */
static size_t heap_bytes;  /* total bytes obtained from sbrk() */

#define SEGMENT_LINK(seg) ((char *)(seg) - DSIZE)
#define NEXT_SEGMENT(seg) ((char *)GET(SEGMENT_LINK(seg)))

/* ---------- Explicit free lists ---------- */

#if USES_FREE_LISTS

/* Free blocks store their list neighbours in the payload. */
#define NEXT_FREE(bp) (*(void **)(bp))
#define PREV_FREE(bp) (*(void **)((char *)(bp) + WSIZE))

#if PLACEMENT_POLICY == POLICY_SEGREGATED
/* Classes 0-30 hold exactly one size each (32, 48, ... 512 bytes). Above that,
 * one class per power of two: 513-1024, 1025-2048, and so on. */
#define EXACT_MAX 512
#define EXACT_CLASSES ((EXACT_MAX - MIN_BLOCK) / DSIZE + 1)
#define NUM_LISTS (EXACT_CLASSES + 20)

static int list_index(size_t size) {
    if (size <= EXACT_MAX)
        return (int)((size - MIN_BLOCK) / DSIZE);
    int i = EXACT_CLASSES;
    for (size_t limit = 2 * EXACT_MAX; size > limit && i < NUM_LISTS - 1; limit *= 2)
        i++;
    return i;
}
#else
#define NUM_LISTS 1
static int list_index(size_t size) { (void)size; return 0; }
#endif

static void *free_lists[NUM_LISTS];

static void insert_free(void *bp) {
    void **head = &free_lists[list_index(GET_SIZE(HDRP(bp)))];
    NEXT_FREE(bp) = *head;
    PREV_FREE(bp) = NULL;
    if (*head != NULL)
        PREV_FREE(*head) = bp;
    *head = bp;
}

/* Must be called before the block's size changes, as size picks the list. */
static void remove_free(void *bp) {
    void *next = NEXT_FREE(bp), *prev = PREV_FREE(bp);
    if (prev != NULL)
        NEXT_FREE(prev) = next;
    else
        free_lists[list_index(GET_SIZE(HDRP(bp)))] = next;
    if (next != NULL)
        PREV_FREE(next) = prev;
}

#else
static void insert_free(void *bp) { (void)bp; }
static void remove_free(void *bp) { (void)bp; }
#endif

/* ---------- Block helpers ---------- */

static void set_block(void *bp, size_t size, size_t alloc) {
    PUT(HDRP(bp), PACK(size, alloc));
    PUT(FTRP(bp), PACK(size, alloc));
}

/* Round a request up to a block size. Returns 0 if it would overflow. */
static size_t block_size(size_t size) {
    if (size > SIZE_MAX - 2 * DSIZE)
        return 0;
    if (size <= DSIZE)
        return MIN_BLOCK;
    return DSIZE * ((size + DSIZE + (DSIZE - 1)) / DSIZE);
}

/* Merge a newly free block with free neighbours in O(1) using their boundary
 * tags, then add the result to its free list. bp must not be on a list yet. */
static void *coalesce(void *bp) {
    size_t size = GET_SIZE(HDRP(bp));
    void *prev = PREV_BLKP(bp), *next = NEXT_BLKP(bp);

    if (!GET_ALLOC(HDRP(next))) {
        remove_free(next);
        size += GET_SIZE(HDRP(next));
    }
    if (!GET_ALLOC((char *)bp - DSIZE)) { /* previous block's footer */
        remove_free(prev);
        size += GET_SIZE(HDRP(prev));
        bp = prev;
    }
    set_block(bp, size, 0);
    insert_free(bp);
    return bp;
}

/* Mark a block of csize bytes (not on any list) as allocated, giving back the
 * tail if it is large enough to be a block of its own. */
static void allocate_and_split(void *bp, size_t csize, size_t asize) {
    if (csize - asize >= MIN_BLOCK) {
        set_block(bp, asize, 1);
        void *rest = NEXT_BLKP(bp);
        set_block(rest, csize - asize, 0);
        coalesce(rest);
    } else {
        set_block(bp, csize, 1);
    }
}

/* ---------- Growing the heap ---------- */

static int new_segment(void) {
    char *p = sbrk(0);
    size_t pad = (DSIZE - (uintptr_t)p % DSIZE) % DSIZE;
    if ((p = sbrk((intptr_t)(pad + 4 * WSIZE))) == (void *)-1)
        return -1;
    heap_bytes += pad + 4 * WSIZE;
    p += pad;

    PUT(p, 0);                              /* link to the next segment */
    PUT(p + 1 * WSIZE, PACK(DSIZE, 1));     /* prologue header */
    PUT(p + 2 * WSIZE, PACK(DSIZE, 1));     /* prologue footer */
    PUT(p + 3 * WSIZE, PACK(0, 1));         /* epilogue header */

    char *segment = p + 2 * WSIZE;
    if (last_segment != NULL)
        PUT(SEGMENT_LINK(last_segment), (size_t)segment);
    last_segment = segment;
    heap_end = p + 4 * WSIZE;
    return 0;
}

/* size must be a multiple of DSIZE */
static void *extend_heap(size_t size) {
    if (sbrk(0) != (void *)heap_end && new_segment() != 0)
        return NULL;

    char *bp = sbrk((intptr_t)size);
    if (bp == (void *)-1)
        return NULL;
    heap_bytes += size;
    heap_end += size;

    set_block(bp, size, 0);               /* overwrites the old epilogue */
    PUT(HDRP(NEXT_BLKP(bp)), PACK(0, 1)); /* new epilogue */
    return coalesce(bp);
}

void *mm_init(void) {
#if USES_FREE_LISTS
    for (int i = 0; i < NUM_LISTS; i++)
        free_lists[i] = NULL;
#endif
    heap_bytes = 0;
    last_segment = NULL;
    if (new_segment() != 0)
        return NULL;
    heap_listp = last_segment;
    if (extend_heap(CHUNKSIZE) == NULL)
        return NULL;
    return heap_listp;
}

/* ---------- Placement ---------- */

#if PLACEMENT_POLICY == POLICY_IMPLICIT_FIRST
static void *find_fit(size_t asize) {
    for (char *seg = heap_listp; seg != NULL; seg = NEXT_SEGMENT(seg))
        for (char *bp = seg; GET_SIZE(HDRP(bp)) > 0; bp = NEXT_BLKP(bp))
            if (!GET_ALLOC(HDRP(bp)) && asize <= GET_SIZE(HDRP(bp)))
                return bp;
    return NULL;
}
#elif PLACEMENT_POLICY == POLICY_BEST_FIT
static void *find_fit(size_t asize) {
    void *best = NULL;
    size_t best_size = SIZE_MAX;
    for (void *bp = free_lists[0]; bp != NULL; bp = NEXT_FREE(bp)) {
        size_t size = GET_SIZE(HDRP(bp));
        if (size == asize)
            return bp;
        if (size > asize && size < best_size) {
            best = bp;
            best_size = size;
        }
    }
    return best;
}
#else /* first fit, over one list or over each size class from asize's up */
static void *find_fit(size_t asize) {
    for (int i = list_index(asize); i < NUM_LISTS; i++)
        for (void *bp = free_lists[i]; bp != NULL; bp = NEXT_FREE(bp))
            if (asize <= GET_SIZE(HDRP(bp)))
                return bp;
    return NULL;
}
#endif

/* ---------- Large requests ---------- */

/* Layout: | unused word | header (size, mmap flag, allocated) | payload ... |
 * The flag is in the block's own header, so mm_free() never has to guess. */
static void *malloc_mmap(size_t size) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    if (size > SIZE_MAX - DSIZE - page)
        return NULL;
    size_t total = (size + DSIZE + page - 1) / page * page;
    char *region = mmap(NULL, total, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (region == MAP_FAILED)
        return NULL;
    PUT(region + WSIZE, PACK3(total, 1, 1));
    return region + DSIZE;
}

/* ---------- Public API ---------- */

void *mm_malloc(size_t size) {
    if (size == 0)
        return NULL;
    if (size >= MMAP_THRESHOLD)
        return malloc_mmap(size);

    size_t asize = block_size(size);
    void *bp = find_fit(asize);
    if (bp == NULL && (bp = extend_heap(MAX(asize, CHUNKSIZE))) == NULL)
        return NULL;
    remove_free(bp);
    allocate_and_split(bp, GET_SIZE(HDRP(bp)), asize);
    return bp;
}

void mm_free(void *bp) {
    if (bp == NULL)
        return;
    if (GET_MMAP(HDRP(bp))) {
        munmap((char *)bp - DSIZE, GET_SIZE(HDRP(bp)));
        return;
    }
    coalesce(bp);
}

void *mm_realloc(void *ptr, size_t size) {
    if (ptr == NULL)
        return mm_malloc(size);
    if (size == 0) {
        mm_free(ptr);
        return NULL;
    }

    size_t old_size = GET_SIZE(HDRP(ptr));
    size_t capacity = old_size - DSIZE; /* payload bytes available now */

    if (GET_MMAP(HDRP(ptr))) {
        if (size >= MMAP_THRESHOLD && size <= capacity)
            return ptr;
    } else {
        size_t asize = block_size(size);
        if (asize == 0)
            return NULL;
        if (asize <= old_size) {
            allocate_and_split(ptr, old_size, asize);
            return ptr;
        }
        /* Grow in place by absorbing a free right neighbour. */
        void *next = NEXT_BLKP(ptr);
        size_t joined = old_size + GET_SIZE(HDRP(next));
        if (!GET_ALLOC(HDRP(next)) && joined >= asize) {
            remove_free(next);
            allocate_and_split(ptr, joined, asize);
            return ptr;
        }
    }

    void *new_ptr = mm_malloc(size);
    if (new_ptr == NULL)
        return NULL;
    memcpy(new_ptr, ptr, size < capacity ? size : capacity);
    mm_free(ptr);
    return new_ptr;
}

/* ---------- Diagnostics ---------- */

size_t mm_heap_bytes(void) { return heap_bytes; }

const char *mm_policy_name(void) {
    static const char *const names[] = {"explicit first-fit", "explicit best-fit",
                                        "segregated-fit", "implicit first-fit"};
    return names[PLACEMENT_POLICY];
}

static int fail(const char *what, void *bp) {
    fprintf(stderr, "mm_checkheap: %s at %p\n", what, bp);
    return 1;
}

int mm_checkheap(void) {
    size_t free_in_heap = 0;
    for (char *seg = heap_listp; seg != NULL; seg = NEXT_SEGMENT(seg)) {
        int prev_free = 0;
        for (char *bp = seg; GET_SIZE(HDRP(bp)) > 0; bp = NEXT_BLKP(bp)) {
            int is_free = !GET_ALLOC(HDRP(bp));
            if ((uintptr_t)bp % DSIZE != 0)
                return fail("misaligned block", bp);
            if (GET(HDRP(bp)) != GET(FTRP(bp)))
                return fail("header and footer differ", bp);
            if (is_free && prev_free)
                return fail("two adjacent free blocks", bp);
            free_in_heap += (size_t)is_free;
            prev_free = is_free;
        }
    }
#if USES_FREE_LISTS
    size_t free_in_lists = 0;
    for (int i = 0; i < NUM_LISTS; i++) {
        void *prev = NULL;
        for (void *bp = free_lists[i]; bp != NULL; prev = bp, bp = NEXT_FREE(bp)) {
            if (GET_ALLOC(HDRP(bp)))
                return fail("allocated block on a free list", bp);
            if (PREV_FREE(bp) != prev)
                return fail("broken list link", bp);
            if (list_index(GET_SIZE(HDRP(bp))) != i)
                return fail("block in the wrong size class", bp);
            if (++free_in_lists > free_in_heap)
                return fail("more listed blocks than free blocks", bp);
        }
    }
    if (free_in_lists != free_in_heap)
        return fail("free block missing from the lists", NULL);
#endif
    return 0;
}
