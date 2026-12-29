#ifndef MM_H
#define MM_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Placement policies, chosen at compile time with -DPLACEMENT_POLICY=<n> */
#define POLICY_FIRST_FIT      0  /* explicit free list, first fit */
#define POLICY_BEST_FIT       1  /* explicit free list, best fit */
#define POLICY_SEGREGATED     2  /* one explicit list per size class */
#define POLICY_IMPLICIT_FIRST 3  /* baseline: walk every block, first fit */

/* Basic size constants */
#define WSIZE 8            /* word size (bytes): header/footer size */
#define DSIZE 16           /* double word size (bytes): alignment unit */
#define MIN_BLOCK 32       /* header + next + prev + footer */
#define CHUNKSIZE (1<<12)  /* extend heap by at least this many bytes */
#define MMAP_THRESHOLD (128 * 1024) /* requests this large bypass the heap */

#define MAX(x, y) ((x) > (y) ? (x) : (y))

/* A header or footer is: size | mmap flag (bit 1) | allocated flag (bit 0).
 * Sizes are multiples of 16, so the low 4 bits are free for flags. */
#define PACK(size, alloc) ((size) | (alloc))
#define PACK3(size, mmap_flag, alloc) ((size) | ((mmap_flag) << 1) | (alloc))

/* Read and write a word at address p */
#define GET(p)       (*(size_t *)(p))
#define PUT(p, val)  (*(size_t *)(p) = (val))

/* Read the fields of the header or footer at address p */
#define GET_SIZE(p)  (GET(p) & ~(size_t)0xF)
#define GET_ALLOC(p) (GET(p) & 0x1)
#define GET_MMAP(p)  ((GET(p) >> 1) & 0x1)

/* Given block ptr bp (pointer to payload), compute its header and footer */
#define HDRP(bp) ((char *)(bp) - WSIZE)
#define FTRP(bp) ((char *)(bp) + GET_SIZE(HDRP(bp)) - DSIZE)

/* Given block ptr bp, compute the next and previous blocks */
#define NEXT_BLKP(bp) ((char *)(bp) + GET_SIZE(((char *)(bp) - WSIZE)))
#define PREV_BLKP(bp) ((char *)(bp) - GET_SIZE(((char *)(bp) - DSIZE)))

void *mm_init(void);
void *mm_malloc(size_t size);
void mm_free(void *bp);
void *mm_realloc(void *ptr, size_t size);

/* Diagnostics */
size_t mm_heap_bytes(void);      /* bytes obtained from sbrk() so far */
const char *mm_policy_name(void);
int mm_checkheap(void);          /* 0 if every heap invariant holds */

#ifdef __cplusplus
}
#endif

#endif
