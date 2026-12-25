"""Is there sound in a test run? Reads what SDL's disk driver wrote (bench_playnow.sh --audio), without speakers.

  audio_level.py <audio.raw> [--wav out.wav] [--channels 6] [--rate 48000]
                 [--from s] [--to s] [--min-dbfs -60]

The raw file is 32 bit float in the device's format; the game asks for six channels (FL FR FC LFE BL BR)
at 48 kHz. Prints a level per second and fails (exit 1) on silence, on values that are no numbers, on
clipping of more than one sample in a thousand and on holes: a stretch of exact zeroes of 20 ms and more
with sound on both sides within 100 ms, which is how an underrun sounds.
"""
import argparse
import sys
import wave

import numpy as np

NAMES = ["FL", "FR", "FC", "LFE", "BL", "BR"]


def db(x):
    return 20 * np.log10(max(float(x), 1e-7))


def holes(loud, rate):
    """(start, end) in samples of the silent stretches with sound close on both sides."""
    edge = np.flatnonzero(np.diff(np.concatenate(([1], loud.astype(np.int8), [1]))))
    near = rate // 10
    out = []
    for a, b in zip(edge[::2], edge[1::2]):     # silent from a to b
        if b - a >= rate // 50 and a > 0 and b < len(loud) and loud[max(0, a - near):a].mean() > .5 and loud[b:b + near].mean() > .5:
            out.append((a, b))
    return out


def main():
    p = argparse.ArgumentParser()
    p.add_argument("raw")
    p.add_argument("--wav")
    p.add_argument("--channels", type=int, default=6)
    p.add_argument("--rate", type=int, default=48000)
    p.add_argument("--from", dest="start", type=float, default=0)
    p.add_argument("--to", type=float, default=0)
    p.add_argument("--min-dbfs", type=float, default=-60)
    a = p.parse_args()
    x = np.fromfile(a.raw, dtype="<f4")
    x = x[:len(x) // a.channels * a.channels].reshape(-1, a.channels)
    x = x[int(a.start * a.rate):int(a.to * a.rate) if a.to else None]
    if not len(x):
        print("FAIL no sound was written")
        return 1
    bad = []
    if n := int((~np.isfinite(x)).sum()):
        bad.append(f"{n} values are no numbers")
        x = np.nan_to_num(x, nan=0, posinf=0, neginf=0)
    if a.wav:
        with wave.open(a.wav, "wb") as w:
            w.setnchannels(a.channels)
            w.setsampwidth(2)
            w.setframerate(a.rate)
            w.writeframes((np.clip(x, -1, 1) * 32767).astype("<i2").tobytes())
    for s in range(0, len(x), a.rate):
        part = x[s:s + a.rate].astype(np.float64)
        level = db(np.sqrt((part ** 2).mean()))
        print(f"{a.start + s / a.rate:7.1f} s  {level:7.1f} dBFS  peak {db(np.abs(part).max()):6.1f}  {'#' * max(0, int((level + 80) / 2))}")
    whole = x.astype(np.float64)
    rms = np.sqrt((whole ** 2).mean(0))
    names = NAMES if a.channels == 6 else ["L", "R"] if a.channels == 2 else [str(i) for i in range(a.channels)]
    print("channels: " + "  ".join(f"{n} {db(r):.1f}" for n, r in zip(names, rms)))
    level = db(np.sqrt((whole ** 2).mean()))
    if level < a.min_dbfs:
        bad.append(f"silent: {level:.1f} dBFS")
    if (clipped := float((np.abs(x) >= .9999).mean())) > .001:
        bad.append(f"{clipped:.2%} of the samples clip")
    if gaps := holes(np.abs(x).max(1) > 0, a.rate):
        bad.append(f"{len(gaps)} holes, the first at {a.start + gaps[0][0] / a.rate:.2f} s ({(gaps[0][1] - gaps[0][0]) * 1000 // a.rate} ms)")
    for b in bad:
        print("FAIL " + b)
    print(f"{'FAIL' if bad else 'OK'}  {len(x) / a.rate:.1f} s, {level:.1f} dBFS")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
