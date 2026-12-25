"""Frame times of a run, from the file NHL_FRAME_CSV writes (frame,t_ms,frame_ms,draws,tick,live).

  frames.py <run.csv> [--skip <seconds>] [--json]
  frames.py <a.csv> --against <b.csv> [--skip <seconds>]

The numbers are per frame, not per second: the 1 % low is the frame rate of the slowest hundredth of
the frames. --skip leaves the start out (loading). "hitches" are frames of 50 ms and more, "jank" the
frames longer than one and a half times the median.
"""
import csv
import json
import sys

import numpy as np


def read(path, skip):
    t, ms, draws = [], [], []
    with open(path, newline="") as fh:
        for row in csv.reader(fh):
            try:
                t.append(float(row[1]))
                ms.append(float(row[2]))
                draws.append(float(row[3]))
            except (ValueError, IndexError):
                continue
    t, ms, draws = np.array(t), np.array(ms), np.array(draws)
    if not len(t):
        raise SystemExit("no frames in " + path)
    keep = (t >= t[0] + skip * 1000.0) & (ms > 0)
    return ms[keep], draws[keep]


def numbers(ms, draws):
    s = np.sort(ms)
    n = len(s)
    low = lambda share: 1000.0 / s[-max(1, int(n * share)):].mean()
    med = float(np.median(s))
    return {
        "frames": n,
        "fps_avg": round(1000.0 / s.mean(), 1),
        "p50_ms": round(med, 2),
        "p95_ms": round(float(np.percentile(s, 95)), 2),
        "p99_ms": round(float(np.percentile(s, 99)), 2),
        "max_ms": round(float(s[-1]), 1),
        "low5_fps": round(low(0.05), 1),
        "low1_fps": round(low(0.01), 1),
        "jank_pct": round(float((ms > 1.5 * med).mean()) * 100, 2),
        "hitches": int((ms >= 50).sum()),
        "draws": int(np.median(draws)) if len(draws) else 0,
    }


def main(argv):
    if not argv:
        print(__doc__)
        return 2
    skip = float(argv[argv.index("--skip") + 1]) if "--skip" in argv else 0.0
    a = numbers(*read(argv[0], skip))
    if "--against" in argv:
        b = numbers(*read(argv[argv.index("--against") + 1], skip))
        for key in a:
            print("%-10s %10s %10s" % (key, a[key], b[key]))
        return 0
    print(json.dumps(a) if "--json" in argv else "  ".join("%s=%s" % kv for kv in a.items()))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
