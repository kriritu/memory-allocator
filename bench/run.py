#!/usr/bin/env python3
"""Replay every trace under every policy; print a Markdown table and save CSV.

Fragmentation is deterministic. Throughput is the median of three runs."""
import statistics
import subprocess
from pathlib import Path

ORDER = [3, 0, 1, 2]  # baseline first
RUNS = 3

rows, averages = [], {}
print("| Trace | Policy | Heap (KB) | Peak fragmentation | Mops/s |")
print("|---|---|---:|---:|---:|")
for trace in sorted(Path("build").glob("*.rep")):
    for policy in ORDER:
        runs = [subprocess.run([f"build/replay_{policy}", "--csv", str(trace)], check=True,
                               capture_output=True, text=True).stdout.strip().split(",")
                for _ in range(RUNS)]
        _, name, ops, peak, heap, frag, _ = runs[0]
        mops = statistics.median(float(r[6]) for r in runs)
        rows.append([trace.stem, name, ops, peak, heap, frag, f"{mops:.2f}"])
        averages.setdefault(name, []).append(float(frag))
        print(f"| {trace.stem} | {name} | {int(heap) / 1024:.0f} | {frag}% | {mops:.2f} |", flush=True)

print("\nMean peak fragmentation over all traces:")
for name, values in averages.items():
    print(f"  {name:<20} {statistics.mean(values):.2f}%")

Path("bench/results.csv").write_text(
    "trace,policy,operations,peak_block_bytes,heap_bytes,peak_fragmentation_pct,mops_per_s\n"
    + "\n".join(",".join(r) for r in rows) + "\n")
