#!/usr/bin/env python3
"""Summarise bench_out.txt: core ms/frame (from NooDS's own accumFrameUs) per window.
usage: analyze.py bench_out.txt [from to]..."""
import re, sys
rows = {}
for l in open(sys.argv[1]):
    m = re.match(r"DS (\d+) VI (\d+) us=(\d+)", l)
    if m: rows[int(m[1])] = (int(m[2]), int(m[3]))
def at(f):
    k = min(rows, key=lambda x: abs(x - f)); return k, rows[k]
wins = [(int(sys.argv[i]), int(sys.argv[i+1])) for i in range(2, len(sys.argv)-1, 2)] or [(300,800),(800,1400),(1400,2000),(2000,3200)]
for a, b in wins:
    fa, (va, ua) = at(a); fb, (vb, ub) = at(b)
    if fb <= fa: continue
    ms = (ub - ua) / 1000.0 / (fb - fa)
    print("f%d-%d: core %.3f ms/f (%.1f fps) | wall(VI) %.2f ms/f" % (fa, fb, ms, 1000/ms, (vb-va)*16.667/(fb-fa)))
