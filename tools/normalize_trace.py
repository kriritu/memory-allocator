#!/usr/bin/env python3
"""Turn a raw pointer trace into a replayable one: "a id size", "r id size", "f id".

Usage: normalize_trace.py raw.txt out.rep.gz
Blocks the program never freed simply stay allocated in the replay.
"""
import gzip
import sys

ids, count, ops = {}, 0, []
for line in open(sys.argv[1]):
    op, *args = line.split()
    n = [int(x) for x in args]
    if op == "f":
        if n[0] in ids:  # skip blocks allocated before recording began
            ops.append(f"f {ids.pop(n[0])}")
        continue
    old, new, size = n if op == "r" else (0, *n)
    if old in ids:
        block = ids.pop(old)
        ops.append(f"r {block} {size}")
    else:
        block, count = count, count + 1
        ops.append(f"a {block} {size}")
    ids[new] = block

with gzip.GzipFile(sys.argv[2], "wb", mtime=0) as out:
    out.write((f"{count} {len(ops)}\n" + "\n".join(ops) + "\n").encode())
print(f"{sys.argv[2]}: {len(ops)} operations, {count} blocks")
