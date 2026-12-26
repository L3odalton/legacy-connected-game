"""Merges the shader lists of test runs into the shader seed (data/shader_seed): py merge_seed.py <cache folder>...
Each folder holds 454109EC.xsh and 454109EC.fbo.vk.xpso (<cache>\\shaders\\shareable). A pipeline is only taken when both
its shaders are there. Holds shader code of the game: never into git."""
import struct, sys
from pathlib import Path

SEED = Path(__file__).resolve().parents[4] / "data" / "shader_seed"
XSH, XPSO, REC = "454109EC.xsh", "454109EC.fbo.vk.xpso", 68


def shaders(p):
    b = p.read_bytes()
    out, at = {}, 8
    while at + 12 <= len(b):
        h, n = struct.unpack_from("<QI", b, at)
        end = at + 12 + (n & 0x7FFFFFFF) * 4
        if end > len(b):
            break
        out[(h, n >> 31)] = b[at:end]
        at = end
    return b[:8], out, at == len(b)


def pipelines(p):
    b = p.read_bytes()
    return b[:12], [b[i:i + REC] for i in range(12, len(b) - REC + 1, REC)]


if __name__ == "__main__":
    head_s, sh, whole = shaders(SEED / XSH)
    head_p, pl = pipelines(SEED / XPSO)
    assert whole, "seed shaders unreadable"
    print("seed", len(sh), "shaders", len(pl), "pipelines")
    have = set(pl)
    for d in map(Path, sys.argv[1:]):
        h, s, whole = shaders(d / XSH)
        k, r = pipelines(d / XPSO)
        if h != head_s or k != head_p or not whole:
            print("skipped, other version or damaged:", d); continue
        new = 0
        for key, v in s.items():
            sh.setdefault(key, v)
        hashes = {x[0] for x in sh}
        for x in r:
            # record: hash of the description, then the description: vertex shader, its modification, pixel shader, ...
            vs, _, ps = struct.unpack_from("<QQQ", x, 8)
            if x not in have and vs in hashes and (not ps or ps in hashes):
                have.add(x); pl.append(x); new += 1
        print(f"+{new:4} of {len(r)}  {d}")
    used = {v for x in pl for v in (struct.unpack_from("<Q", x, 8)[0], struct.unpack_from("<Q", x, 24)[0])}
    keep = [v for (h, _), v in sh.items() if h in used]
    (SEED / XSH).write_bytes(head_s + b"".join(keep))
    (SEED / XPSO).write_bytes(head_p + b"".join(pl))
    print("seed", len(keep), "shaders", len(pl), "pipelines")
