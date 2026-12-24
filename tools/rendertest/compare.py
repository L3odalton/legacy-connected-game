"""Compares pictures of the game, for renderer work that nobody watches.

  compare.py pair <a.png> <b.png> [--diff out.png]      numbers for two pictures
  compare.py check <picture or folder> ...              looks for broken pictures (green or black blocks)
  compare.py set <reference folder> <new folder> [--noise <second reference folder>] [--out report.json]
                                                        every picture of the reference against its namesake

A picture of another size is scaled to the reference first (a higher internal resolution is compared
with the one it was taken at). "set" passes when no picture is broken and each one is at least as
close to the reference as the noise allows: the noise is the difference between two runs of the same
build (--noise), since the game does not draw the same picture twice.
"""
import json
import os
import sys

import numpy as np
from PIL import Image


def load(path, size=None):
    im = Image.open(path).convert("RGB")
    if size and im.size != size:
        im = im.resize(size, Image.LANCZOS)
    return np.asarray(im, dtype=np.float32)


def blur(a, r=3):
    """Box blur by a summed-area table, per channel."""
    pad = np.pad(a, ((r + 1, r), (r + 1, r), (0, 0)), mode="edge")
    s = pad.cumsum(0).cumsum(1)
    n = 2 * r + 1
    return (s[n:, n:] - s[:-n, n:] - s[n:, :-n] + s[:-n, :-n]) / (n * n)


def ssim(a, b):
    """Mean structural similarity over luma, with 7 x 7 windows."""
    la = (a @ np.array([0.299, 0.587, 0.114], dtype=np.float32))[..., None]
    lb = (b @ np.array([0.299, 0.587, 0.114], dtype=np.float32))[..., None]
    ma, mb = blur(la), blur(lb)
    va, vb, cov = blur(la * la) - ma * ma, blur(lb * lb) - mb * mb, blur(la * lb) - ma * mb
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    return float((((2 * ma * mb + c1) * (2 * cov + c2)) / ((ma * ma + mb * mb + c1) * (va + vb + c2))).mean())


def pair(a, b):
    d = np.abs(a - b)
    mse = float((d * d).mean())
    return {
        "psnr": round(99.0 if mse == 0 else 10 * np.log10(255 * 255 / mse), 2),
        "ssim": round(ssim(a, b), 4),
        "mean": round(float(d.mean()), 3),
        "changed": round(float((d.max(2) > 24).mean()) * 100, 3),          # per cent of pixels clearly different
    }


def broken(a):
    """What is wrong with a picture by itself: the share of it in 16 x 16 blocks that are pure green (a video
    decoded from nothing), the share that is black, and whether it is one flat colour."""
    h, w = a.shape[0] // 16 * 16, a.shape[1] // 16 * 16
    t = a[:h, :w].reshape(h // 16, 16, w // 16, 16, 3).mean((1, 3))
    r, g, b = t[..., 0], t[..., 1], t[..., 2]
    green = float(((g > 90) & (g > 1.6 * r + 20) & (g > 1.6 * b + 20)).mean()) * 100
    black = float((t.max(2) < 6).mean()) * 100
    return {"green": round(green, 2), "black": round(black, 2), "flat": bool(a.std() < 2.0)}


def heat(a, b, path):
    d = np.abs(a - b).max(2)
    out = np.clip(np.stack([d * 4, 255 - np.abs(d * 4 - 255), 255 - d * 4], 2), 0, 255) * (d[..., None] > 8)
    Image.fromarray((0.35 * a + 0.65 * out).astype(np.uint8)).save(path)


def pictures(folder):
    return sorted(f for f in os.listdir(folder) if f.lower().endswith(".png"))


def main(argv):
    if len(argv) >= 3 and argv[0] == "pair":
        a = load(argv[1])
        b = load(argv[2], (a.shape[1], a.shape[0]))
        print(json.dumps(pair(a, b)))
        if "--diff" in argv:
            heat(a, b, argv[argv.index("--diff") + 1])
        return 0
    if len(argv) >= 2 and argv[0] == "check":
        bad = 0
        for target in argv[1:]:
            files = [os.path.join(target, f) for f in pictures(target)] if os.path.isdir(target) else [target]
            for f in files:
                r = broken(load(f))
                wrong = r["green"] > 1.0 or r["flat"]
                bad += wrong
                if wrong or len(files) == 1:
                    print(("BROKEN " if wrong else "ok     ") + f, json.dumps(r))
        print("broken pictures: %d" % bad)
        return 1 if bad else 0
    if len(argv) >= 3 and argv[0] == "set":
        ref, new = argv[1], argv[2]
        noise = argv[argv.index("--noise") + 1] if "--noise" in argv else None
        out = argv[argv.index("--out") + 1] if "--out" in argv else None
        rows, fail = [], 0
        for f in pictures(ref):
            row = {"picture": f}
            if not os.path.exists(os.path.join(new, f)):
                row["verdict"] = "MISSING"
                fail += 1
                rows.append(row)
                continue
            a = load(os.path.join(ref, f))
            size = (a.shape[1], a.shape[0])
            b = load(os.path.join(new, f), size)
            row.update(pair(a, b))
            row.update(broken(load(os.path.join(new, f))))
            floor = None
            if noise and os.path.exists(os.path.join(noise, f)):
                floor = pair(a, load(os.path.join(noise, f), size))
                row["noise_ssim"], row["noise_mean"] = floor["ssim"], floor["mean"]
            was = broken(a)
            wrong = (row["green"] > max(1.0, was["green"] + 1.0)) or (row["flat"] and not was["flat"])
            # as close as two runs of one build are, with some room: 0.05 of SSIM, 1.5 times the mean difference
            if floor:
                wrong = wrong or row["ssim"] < floor["ssim"] - 0.05 or row["mean"] > floor["mean"] * 1.5 + 2.0
            row["verdict"] = "FAIL" if wrong else "pass"
            fail += wrong
            rows.append(row)
            if wrong and out:
                heat(a, b, os.path.join(os.path.dirname(out) or ".", "diff_" + f))
        for row in rows:
            print(" ".join("%s=%s" % kv for kv in row.items()))
        print("RESULT: %s (%d of %d)" % ("FAIL" if fail else "PASS", fail, len(rows)))
        if out:
            with open(out, "w") as fh:
                json.dump({"result": "FAIL" if fail else "PASS", "pictures": rows}, fh, indent=1)
        return 1 if fail else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
