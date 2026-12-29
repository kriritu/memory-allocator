# Custom Memory Allocator (C, with C++17 tests and benchmarks)

`malloc()`, `free()` and `realloc()` written from scratch on `sbrk()` and
`mmap()`, with no standard library heap functions. The allocator is C11. The
stress test and the trace benchmark are C++17.

## Features

- Explicit doubly linked free lists, with links stored inside free blocks
- Boundary tags for O(1) coalescing with both neighbours
- Three placement policies: first-fit, best-fit and segregated-fit, plus an
  implicit-list first-fit baseline to compare against
- `mm_realloc()` that grows in place when the right neighbour is free
- `mmap()`/`munmap()` for requests of 128 KB or more
- Benchmarks on allocation traces recorded from real programs
- Checked with Valgrind, AddressSanitizer and UBSan

## Design

### Block layout

```
allocated: | header | payload ...                  | footer |
free:      | header | next | prev | (unused) ...   | footer |
```

Header and footer hold `size | mmap flag | allocated flag`. Sizes are multiples
of 16, which leaves the low bits free. The footer is what lets `mm_free()` find
the previous block, so merging takes constant time. The smallest block is 32
bytes: header, two links and footer.

### Placement policies

Chosen at compile time with `-DPLACEMENT_POLICY=<n>`:

| n | Policy | Search |
|---|---|---|
| 0 | explicit first-fit | one LIFO free list, first block that fits |
| 1 | explicit best-fit | one LIFO free list, smallest block that fits |
| 2 | segregated-fit | a list per size class, first fit from the request's class up |
| 3 | implicit first-fit | baseline: walks every block in the heap |

Segregated-fit has one class per 16-byte step up to 512 bytes, then one per
power of two.

### Large requests

Requests of 128 KB or more get their own `mmap()` region. The block's own header
carries an mmap flag, so `mm_free()` knows to call `munmap()`.

### Sharing the program break

If other code moves the program break, the next `sbrk()` is no longer adjacent
to this heap. `extend_heap()` detects that and starts a new heap segment.

## Benchmarks

The traces in `traces/` were recorded with `tools/trace_record.c` (an
`LD_PRELOAD` library) from `gcc` (cc1) compiling `mm.c`, `git log -p`, a `jq`
query, a Perl word index and a Python JSON script. They hold only block ids and
sizes.

**Peak fragmentation**: the share of the heap not in allocated blocks at the
busiest moment (lower is better).

| Trace | Operations | implicit first-fit | explicit first-fit | explicit best-fit | segregated-fit |
|---|---:|---:|---:|---:|---:|
| gcc-cc1 | 129,064 | 5.41% | 25.41% | 3.97% | 2.93% |
| git | 2,038 | 4.59% | 40.15% | 4.58% | 4.57% |
| jq | 96,255 | 0.30% | 0.30% | 0.29% | 0.30% |
| perl | 37,654 | 3.87% | 10.91% | 3.62% | 2.95% |
| python | 206,421 | 0.95% | 5.38% | 0.88% | 0.90% |
| **mean** | | **3.02%** | **16.43%** | **2.67%** | **2.33%** |

**Throughput** in million operations per second (higher is better), median of
three runs:

| Trace | Operations | implicit first-fit | explicit first-fit | explicit best-fit | segregated-fit |
|---|---:|---:|---:|---:|---:|
| gcc-cc1 | 129,064 | 0.18 | 51.47 | 17.35 | 34.62 |
| git | 2,038 | 3.07 | 13.73 | 19.08 | 15.80 |
| jq | 96,255 | 0.01 | 28.52 | 25.37 | 19.70 |
| perl | 37,654 | 0.05 | 21.75 | 26.40 | 16.62 |
| python | 206,421 | 0.01 | 8.98 | 1.55 | 23.70 |

Measured on an Intel Xeon at 2.10 GHz (cloud VM), GCC 13.3, `-O2`. Fragmentation
is the same on every run. Throughput depends on the machine. Reproduce with
`make bench`; raw numbers are in `bench/results.csv`.

What the numbers show:

- Segregated-fit had the lowest mean fragmentation. Against explicit first-fit
  it fell from 16.43% to 2.33%.
- The gain over the *implicit* first-fit baseline is much smaller (3.02% to
  2.33%). That baseline searches in address order, which packs well. A LIFO list
  hands out whichever block was freed last, and splits large blocks for small
  requests.
- Implicit first-fit pays for its packing in speed, because every allocation
  walks the heap.
- Best-fit packs almost as well as segregated-fit but scans its whole list, which
  shows on the Python trace.

## Testing

`tests/test_stress.cpp` runs 200,000 random operations per policy. It checks
every payload for corruption, checks alignment, moves the program break to force
new segments, and calls `mm_checkheap()` throughout. It also covers two bugs
fixed in this version:

- **Large blocks were never unmapped.** The stored size was overwritten with 0
  right after being written, so `mm_free()` did not recognise the block.
- **Some small blocks leaked.** `mm_free()` detected mmapped blocks by reading the
  word before the header, which is the previous block's footer. After a free
  block of 128 KB or more, a normal block was passed to `munmap()`.

Neither Valgrind nor AddressSanitizer reports these, since they do not track
blocks inside a custom `sbrk()` heap. The heap checker and explicit tests do.

## Build

```bash
make test            # all policies
make asan-test       # AddressSanitizer + UBSan
make valgrind-test   # Valgrind
make bench           # replay every trace under every policy
make demo            # printed walk-through of splitting and coalescing
```

Needs Linux on x86-64, GCC, Python 3, and Valgrind for `make valgrind-test`.

To record a new trace:

```bash
make build/trace_record.so
TRACE_OUT=raw.txt LD_PRELOAD=$PWD/build/trace_record.so some-program args
python3 tools/normalize_trace.py raw.txt traces/some-program.rep.gz
```

## Limitations

- Not thread-safe.
- Memory taken with `sbrk()` is reused but never returned to the OS.
- The trace recorder supports single-threaded glibc programs.

## What I Learned

Building this from CS:APP §9.9 made the theory concrete in a way reading
alone doesn't. The hardest bug was a silent placement failure: `mm_malloc`
compiled and ran, but a working `find_fit` result was being discarded
because the `#if PLACEMENT_POLICY`/`#else`/`#endif` block's braces didn't
actually wrap the intended code — the `if` body was accidentally empty,
so every allocation fell through to `extend_heap` regardless of whether a
valid free block existed. Tracking it down meant verifying each layer
independently (NULL checks, `find_fit` in isolation, `place`'s arithmetic)
with gdb and targeted debug prints before finding the real cause — a good
reminder that "it compiles and mostly works" isn't the same as correct.

## Reference

Based on the allocator design in *Computer Systems: A Programmer's
Perspective* (Bryant & O'Hallaron), §9.9.
