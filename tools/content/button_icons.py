"""The menus' button icons, redrawn sharp, for Xbox and PlayStation pads (shared/input/ps_buttons.cpp).

    py tools/content/button_icons.py [--game <game> --compare sheet.png]

Writes shared/assets/branding/buttons.png (embedded by branding.rc.in) and
shared/input/button_icons.inc (where each icon lies in it). The game's own pictures are 32 to 64
texels large; these are drawn from shapes, SCALE times larger, each part where the game's own has
it, so an icon keeps its place and size on the screen. No game art is used.

--compare draws each beside the game's own, enlarged. Needs Pillow and numpy.
"""
import argparse
import math
import pathlib
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "content"))
import ps_button_art

BRANDING = ROOT / "shared" / "assets" / "branding"
FONT = BRANDING / "fonts" / "Archivo-ExtraBold.ttf"
SCALE = 3          # texels here per texel of the game's own picture (kIconScale)
SUPER = 5          # drawn this much larger again, then averaged
K = SCALE * SUPER  # pixels per texel of the game's own picture
DARK = (24, 27, 36)
LIGHT = (232, 236, 244)


class Icon:
    """Coordinates are texels of the game's own picture."""

    def __init__(self, w, h):
        self.w, self.h = w, h
        self.size = (w * K, h * K)
        self.shapes = []  # (mask, painter)
        self.marks = []   # (mask, colour)

    def mask(self, paint, soften=0.0):
        m = Image.new("L", self.size, 0)
        paint(ImageDraw.Draw(m))
        return rounded(m, soften) if soften else m

    def light(self, mask):
        """A light, flat shape: shoulder buttons, sticks, arrows."""
        self.shapes.append((mask, None))

    def coloured(self, mask, colour):
        self.shapes.append((mask, colour))

    def mark(self, mask, colour=DARK):
        self.marks.append((mask, colour))

    def text(self, text, cx, cy, height, colour=DARK, narrow=1.0):
        """Capitals `height` texels tall, centred."""
        font = ImageFont.truetype(str(FONT), 400)
        a, b, c, d = font.getbbox(text)
        top, bottom = font.getbbox("H")[1::2]
        m = Image.new("L", (c - a, d - b), 0)
        ImageDraw.Draw(m).text((-a, -b), text, font=font, fill=255)
        by = height * K / (bottom - top)
        m = m.resize((max(1, round(m.width * by * narrow)), max(1, round(m.height * by))), Image.LANCZOS)
        full = Image.new("L", self.size, 0)
        full.paste(m, (round(cx * K - m.width / 2), round(cy * K - m.height / 2)))
        if colour == LIGHT:
            self.light(full)
        else:
            self.mark(full, colour)

    def picture(self):
        """Straight alpha, SCALE times the game's size."""
        rgb = np.zeros((self.size[1], self.size[0], 3), np.float32) + 8
        body = np.zeros((self.size[1], self.size[0]), np.float32)
        for mask, colour in self.shapes:
            m = np.asarray(mask, np.float32) / 255
            fill = np.array(colour or LIGHT, np.float32)
            rgb = rgb * (1 - m[..., None]) + fill * m[..., None]
            body = np.maximum(body, m)
        # The dark rim around every shape, about a texel wide.
        soft = Image.fromarray((body * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(.62 * K))
        rim = np.clip(np.asarray(soft, np.float32) / 255 * 2.2, 0, 1) * .82
        alpha = body + (1 - body) * rim
        for mask, colour in self.marks:
            m = (np.asarray(mask, np.float32) / 255 * body)[..., None]
            rgb = rgb * (1 - m) + np.array(colour, np.float32) * m
        out = np.dstack([rgb * alpha[..., None], alpha * 255])
        h, w = self.h * SCALE, self.w * SCALE
        out = out.reshape(h, SUPER, w, SUPER, 4).mean((1, 3))
        a = np.maximum(out[..., 3:], 1e-3) / 255
        out[..., :3] = np.where(out[..., 3:] > .5, out[..., :3] / a, 0)
        return Image.fromarray(np.clip(np.rint(out), 0, 255).astype(np.uint8), "RGBA")


def rounded(mask, r):
    """Corners rounded by about r texels, inside and outside."""
    m = np.asarray(mask.filter(ImageFilter.GaussianBlur(r * K)), np.float32)
    return Image.fromarray(np.clip((m - 127.5) * 6 * r + 127.5, 0, 255).astype(np.uint8))


def k(points):
    return [(x * K, y * K) for x, y in points]


def circle(d, cx, cy, r, fill=255):
    d.ellipse(((cx - r) * K, (cy - r) * K, (cx + r) * K, (cy + r) * K), fill=fill)


def box(d, x0, y0, x1, y1, r=0.0, fill=255):
    d.rounded_rectangle((x0 * K, y0 * K, x1 * K - 1, y1 * K - 1), r * K, fill=fill)


def curve(*p):
    """A quadratic or cubic Bezier curve as points."""
    n = len(p) - 1
    out = []
    for i in range(49):
        t = i / 48
        out.append(tuple(sum(math.comb(n, j) * (1 - t) ** (n - j) * t ** j * q[c] for j, q in enumerate(p))
                         for c in (0, 1)))
    return out


# ---------------------------------------------------------------- the parts

def turned(side, x, y):
    """From a shape that points down."""
    for _ in range({"d": 0, "l": 1, "u": 2, "r": 3}[side]):
        x, y = -y, x
    return x, y


def pointers(icon, cx, cy, sides, near, far, half):
    """Small triangles that point away from the middle."""
    for side in sides:
        points = [turned(side, *p) for p in ((0, far), (half, near), (-half, near))]
        icon.light(icon.mask(lambda d: d.polygon(k([(cx + x, cy + y) for x, y in points]), fill=255), .3))


def stick(label, w, h, cx, cy, sides, sony):
    icon = Icon(w, h)
    if sony:  # a cap inside a ring, which opens where it points
        ring = icon.mask(lambda d: [circle(d, cx, cy, 13.7), circle(d, cx, cy, 12.3, 0)] +
                         [d.polygon(k([(cx, cy)] + [(cx + x, cy + y) for x, y in
                                                    (turned(s, 9, 22), turned(s, -9, 22))]), fill=0) for s in sides])
        icon.light(ring)
        icon.light(icon.mask(lambda d: circle(d, cx, cy, 10.4)))
        pointers(icon, cx, cy, sides, 14.6, 20.8, 5)
        icon.text(label, cx, cy, 10.4)
    else:
        icon.light(icon.mask(lambda d: circle(d, cx, cy, 13.2)))
        pointers(icon, cx, cy, sides, 16.6, 22.6, 6.4)
        icon.text(label, cx, cy, 13)
    return icon


def dpad(w, h, cx, cy, sides, sony):
    icon = Icon(w, h)
    for side in "dlur":
        if sony:  # four leaves that point to the middle
            leaf = [(-4.3, 13.4), (4.3, 13.4), (4.3, 5.8), (0, 1.5), (-4.3, 5.8)]
            points = [turned(side, *p) for p in leaf]
            icon.light(icon.mask(lambda d: d.polygon(k([(cx + x, cy + y) for x, y in points]), fill=255), .45))
    if not sony:
        icon.light(icon.mask(lambda d: (box(d, cx - 13.2, cy - 4.6, cx + 13.2, cy + 4.6, 1.6),
                                        box(d, cx - 4.6, cy - 13.2, cx + 4.6, cy + 13.2, 1.6))))
    pointers(icon, cx, cy, sides, 16.4, 22.4, 5)
    return icon


def flip(points, width, right):
    return [(width - x, y) for x, y in points] if right else points


def shoulder(label, right, sony):
    icon = Icon(64, 32)
    if sony:  # a dome
        shape = [(4, 20), (4, 13)] + curve((4, 13), (4, 5.5), (9.5, 2), (16.5, 2)) + \
            curve((16.5, 2), (23.5, 2), (29, 5.5), (29, 13)) + [(29, 20)]
        icon.light(icon.mask(lambda d: d.polygon(k(shape), fill=255), .6))
        icon.text(label, 16.5, 12.6, 9.6)
    else:
        shape = [(2, 19.6)] + curve((2, 19.6), (2.4, 11), (6, 3), (19, 2.2)) + [(27.4, 2.2), (31, 7), (29.8, 19.6)]
        icon.light(icon.mask(lambda d: d.polygon(k(flip(shape, 33, right)), fill=255), .6))
        icon.text(label, 14.6 if right else 18.4, 11.9, 9.2)
    return icon


def trigger(label, right, sony):
    icon = Icon(32, 32)
    if sony:
        shape = [(6.6, 2), (28, 2), (28, 17)] + curve((28, 17), (28, 23), (25, 26), (19, 26)) + [(2, 26)] + \
            curve((2, 26), (5.4, 22.6), (6.6, 19), (6.6, 14))
        icon.light(icon.mask(lambda d: d.polygon(k(flip(shape, 30, right)), fill=255), .6))
        icon.text(label, 12.8 if right else 17.2, 13.4, 10.2)
    else:
        shape = [(6, 2), (27.4, 2), (27.4, 10)] + curve((27.4, 10), (27, 20), (20, 26), (9, 26)) + [(2.6, 25)] + \
            curve((2.6, 25), (6.8, 19), (7.4, 11), (6, 2))
        icon.light(icon.mask(lambda d: d.polygon(k(flip(shape, 30, right)), fill=255), .6))
        icon.text(label, 12.8 if right else 17.2, 11.4, 9, narrow=.94)
    return icon


def stick_side(label, sony):
    """The whole stick: move it."""
    icon = Icon(64, 32)
    if sony:
        icon.light(icon.mask(lambda d: (circle(d, 20.5, 14, 12.4), circle(d, 20.5, 14, 11.1, 0))))
        icon.light(icon.mask(lambda d: circle(d, 20.5, 14, 9.4)))
        icon.text(label, 20.5, 14, 9.6)
    else:
        icon.light(icon.mask(lambda d: (box(d, 3, 2, 38, 18.4, 8.2), box(d, 12.5, 15, 28.5, 26, 1.4)), .5))
        icon.text(label, 20.5, 10.4, 11)
    return icon


def stick_press(label, sony):
    icon = Icon(64, 32)
    if sony:  # the cap from the side, pressed down
        cap = curve((2.6, 14), (3, 10.6), (9, 8.6), (20.5, 8.6)) + curve((20.5, 8.6), (32, 8.6), (38, 10.6), (38.4, 14))
        icon.light(icon.mask(lambda d: (d.polygon(k(cap), fill=255), box(d, 10.5, 9.5, 30.5, 26, 1)), .4))
        icon.light(icon.mask(lambda d: d.polygon(k([(15.2, 1.4), (25.8, 1.4), (20.5, 6.8)]), fill=255), .3))
        icon.text(label, 20.5, 18, 9.4)
    else:
        icon.light(icon.mask(lambda d: (box(d, 3, 7.8, 38, 23, 7.6), box(d, 12.5, 18, 28.5, 26, 1.2)), .5))
        icon.light(icon.mask(lambda d: d.polygon(k([(15.8, 1.4), (25.2, 1.4), (20.5, 6)]), fill=255), .3))
        icon.text(label, 20.5, 15.6, 10.4)
    return icon


def disc(cx, cy, r, w=32):
    icon = Icon(w, 32)
    icon.light(icon.mask(lambda d: circle(d, cx, cy, r)))
    return icon


def menu():
    icon = disc(13, 11, 9.6)
    icon.mark(icon.mask(lambda d: [box(d, 8, y - .85, 18, y + .85, .5) for y in (7.3, 11, 14.7)]))
    return icon


def view():
    icon = disc(13, 11, 9.6)
    icon.mark(icon.mask(lambda d: (box(d, 7.2, 6.2, 15.4, 12.6, 1.4), box(d, 8.7, 7.7, 13.9, 11.1, .4, 0),
                                   box(d, 9.9, 8.7, 19.5, 16.5, 1.6, 0),
                                   box(d, 10.7, 9.5, 18.8, 15.8, 1.4), box(d, 12.2, 11, 17.3, 14.3, .4, 0))))
    return icon


def bar(text):
    """Options and Create: the small upright button under its name."""
    icon = Icon(32, 32)
    icon.text(text, 13, 4, 4.6, LIGHT, narrow=.8 if len(text) > 6 else .86)
    icon.light(icon.mask(lambda d: box(d, 10.1, 8.6, 15.9, 20.6, 2.9)))
    return icon


def guide():
    icon = disc(14.5, 14.5, 12.7)

    def paint(d):
        for s in (1, -1):
            upper = curve((14.5 + s * 9, 3.6), (14.5 + s * 5, 3.9), (14.5 + s * 1.2, 6.2), (14.5 - s * 1.6, 9.4))
            lower = curve((14.5 - s * 1.6, 9.4), (14.5 - s * 5.6, 13.6), (14.5 - s * 8.8, 19), (14.5 - s * 8.6, 24.5))
            line = upper + lower
            for i, (x, y) in enumerate(line):
                circle(d, x, y, .75 + .55 * math.sin(math.pi * i / (len(line) - 1)))
    icon.mark(icon.mask(paint))
    return icon


PS_MARK = ("M8.984 2.596v17.547l3.915 1.261V6.688c0-.69.304-1.151.794-.991.636.18.76.814.76 1.505v5.875c2.441 1.193 "
           "4.362-.002 4.362-3.152 0-3.237-1.126-4.675-4.438-5.827-1.307-.448-3.728-1.186-5.39-1.502z"
           "M13.65 18.837l6.296-2.275c.715-.258.826-.625.246-.818-.586-.192-1.637-.139-2.357.123l-4.205 1.5V14.98l.24-.085"
           "s1.201-.42 2.913-.615c1.696-.18 3.785.03 5.437.661 1.848.601 2.04 1.472 1.576 2.072-.465.6-1.622 1.036-1.622 1.036"
           "l-8.544 3.107z"
           "M1.807 18.6c-1.9-.545-2.214-1.668-1.352-2.32.801-.586 2.16-1.052 2.16-1.052l5.615-2.013v2.313L4.205 17"
           "c-.705.271-.825.632-.239.826.586.195 1.637.15 2.343-.12L8.247 17v2.074c-.12.03-.256.044-.39.073"
           "-1.939.331-3.996.196-6.038-.479z")


def outlines(path):
    """An SVG path's closed outlines as points (M, L, H, V, C, S, Z)."""
    import re
    parts = re.findall(r"[a-zA-Z]|-?(?:\d+\.\d+|\.\d+|\d+)", path)
    out, i, x, y, command, handle = [], 0, 0.0, 0.0, "", None
    while i < len(parts):
        if parts[i].isalpha():
            command = parts[i]
            i += 1
            if command in "zZ":
                x, y = out[-1][0]
                continue
        count = {"m": 2, "l": 2, "h": 1, "v": 1, "c": 6, "s": 4}[command.lower()]
        n = [float(v) for v in parts[i:i + count]]
        i += count
        ox, oy = (x, y) if command.islower() else (0.0, 0.0)
        kind = command.lower()
        if kind in "cs":
            q = [(ox + n[j], oy + n[j + 1]) for j in range(0, count, 2)]
            if kind == "s":
                q.insert(0, (2 * x - handle[0], 2 * y - handle[1]) if handle else (x, y))
            out[-1] += curve((x, y), *q)
            handle, (x, y) = q[1], q[2]
            continue
        handle = None
        x, y = (ox + n[0], y) if kind == "h" else (x, oy + n[0]) if kind == "v" else (ox + n[0], oy + n[1])
        if kind == "m":
            out.append([(x, y)])
            command = "l" if command == "m" else "L"
        else:
            out[-1].append((x, y))
    return out


def home():
    icon = disc(14.5, 14.5, 12.7)
    icon.mark(icon.mask(lambda d: [d.polygon(k([(14.5 + (x - 12) * .78, 14.2 + (y - 12) * .78) for x, y in line]), fill=255)
                                   for line in outlines(PS_MARK)]))
    return icon


def letter(text, colour):
    icon = Icon(32, 32)
    icon.coloured(icon.mask(lambda d: circle(d, 11, 11, 10.2)), colour)
    icon.text(text, 11, 11, 10.6, (20, 22, 28))
    return icon


class Symbol:
    """A PlayStation face button: the coloured symbol on a dark cap with a light ring."""

    def __init__(self, name):
        self.name, self.w, self.h = name, 32, 32

    def picture(self):
        art = ps_button_art.face(self.name)
        art = art.crop(art.getbbox()).resize((round(20.4 * SCALE),) * 2, Image.LANCZOS)
        out = Image.new("RGBA", (self.w * SCALE, self.h * SCALE), (0, 0, 0, 0))
        at = round((11 - 10.2) * SCALE)
        out.paste(art, (at, at))
        return out


def icons():
    """name -> (Xbox, PlayStation), each a list: one picture for each texture of the archive."""
    out = {
        "a": ([letter("A", (92, 172, 48))], [Symbol("cross")]),
        "b": ([letter("B", (222, 44, 58))], [Symbol("circle")]),
        "x": ([letter("X", (24, 152, 212))], [Symbol("square")]),
        "y": ([letter("Y", (248, 210, 28))], [Symbol("triangle")]),
        "start": ([menu()], [bar("OPTIONS")]),
        "select": ([view()], [bar("CREATE")]),
        "hud": ([guide()], [home()]),
        "lb": ([shoulder("LB", False, False)], [shoulder("L1", False, True)]),
        "rb": ([shoulder("RB", True, False)], [shoulder("R1", True, True)]),
        "lt": ([trigger("LT", False, False)], [trigger("L2", False, True)]),
        "rt": ([trigger("RT", True, False)], [trigger("R2", True, True)]),
        "l3": ([stick_press("L", False)], [stick_press("L3", True)]),
        "r3": ([stick_press("R", False)], [stick_press("R3", True)]),
        "las": ([stick_side("L", False)], [stick_side("L", True)]),
        "ras": ([stick_side("R", False)], [stick_side("R", True)]),
    }
    for both, left, right in (("lbrb", "lb", "rb"), ("ltrt", "lt", "rt")):
        out[both] = tuple(out[left][i] + out[right][i] for i in (0, 1))
    for side, label in (("las", "L"), ("ras", "R")):
        for name, w, h, cx, cy, to in (
                ("all", 64, 64, 25.5, 26, "udlr"), ("d", 32, 64, 16.5, 16.5, "d"), ("l", 64, 32, 25.5, 15.5, "l"),
                ("lr", 64, 32, 25.5, 16.3, "lr"), ("none", 32, 32, 16.5, 16.3, ""), ("r", 64, 32, 15.5, 16, "r"),
                ("u", 32, 64, 16.5, 25.6, "u"), ("ud", 32, 64, 15.6, 25.6, "ud")):
            out[f"{side}_{name}"] = tuple([stick(label, w, h, cx, cy, to, sony)] for sony in (False, True))
    for name, w, h, cx, cy, to in (
            ("dpad", 32, 32, 15.7, 15.7, ""), ("dpad_all", 64, 64, 25, 25, "udlr"), ("dpad_d", 32, 64, 16, 16, "d"),
            ("dpad_l", 64, 32, 24.7, 15.6, "l"), ("dpad_lr", 64, 32, 25, 15.7, "lr"),
            ("dpad_lrd", 64, 64, 25, 16, "lrd"), ("dpad_r", 64, 32, 15.6, 15.7, "r"),
            ("dpad_u", 32, 64, 16, 25, "u"), ("dpad_ud", 32, 64, 16, 25, "ud")):
        out[name] = tuple([dpad(w, h, cx, cy, to, sony)] for sony in (False, True))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--game", help="the game folder (its _compiled has the originals)")
    ap.add_argument("--compare", help="with --game: the sheet to write")
    args = ap.parse_args()
    places, pictures, seen = [], [], {}
    for name, kinds in icons().items():
        for sony, arts in enumerate(kinds):
            for i, art in enumerate(arts):
                if id(art) not in seen:
                    seen[id(art)] = len(pictures)
                    pictures.append(art.picture())
                places.append((name, sony, i, seen[id(art)]))
    # Rows of equal height. A mark in the first and last corner keeps the loader (it trims to the
    # opaque part) from moving anything.
    order = sorted(range(len(pictures)), key=lambda i: (-pictures[i].height, -pictures[i].width, i))
    wide, at, x, y, row = 1536, {}, 1, 1, 0
    for i in order:
        im = pictures[i]
        if x + im.width + 1 > wide or im.height != row and row:
            x, y = 1, y + row
        row = im.height
        at[i] = (x, y)
        x += im.width
    sheet = Image.new("RGBA", (wide, y + row + 1), (0, 0, 0, 0))
    for i, im in enumerate(pictures):
        sheet.paste(im, at[i])
    sheet.putpixel((0, 0), (0, 0, 0, 255))
    sheet.putpixel((sheet.width - 1, sheet.height - 1), (0, 0, 0, 255))
    sheet.save(BRANDING / "buttons.png", optimize=True)
    lines = ["// Written by tools/content/button_icons.py: where each icon lies in buttons.png.",
             f"constexpr unsigned kIconScale = {SCALE}, kIconsWide = {sheet.width}, kIconsHigh = {sheet.height};",
             "struct IconPlace {", "  const char *stem;", "  bool sony;",
             "  unsigned texture;  // of the archive's, in its order", "  unsigned x, y, w, h;", "};",
             "constexpr IconPlace kIconPlaces[] = {"]
    for name, sony, i, p in places:
        im = pictures[p]
        lines.append(f'    {{"{name}", {"true" if sony else "false"}, {i}, {at[p][0]}, {at[p][1]}, {im.width}, {im.height}}},')
    (ROOT / "shared" / "input" / "button_icons.inc").write_text("\n".join(lines + ["};", ""]), encoding="utf-8", newline="\n")
    print(f"{len(pictures)} pictures, {sheet.width} x {sheet.height}, {(BRANDING / 'buttons.png').stat().st_size} bytes")
    if not args.compare:
        return
    import art_x360
    folder = pathlib.Path(args.game) / "_compiled/fe/ion/external/ion_sports07/platform/proxy/art"
    names, cell, cols = list(icons()), 306, 6
    out = Image.new("RGB", (cols * cell, 110 * ((len(names) + cols - 1) // cols) + 90), (20, 50, 90))
    for n, name in enumerate(names):
        x, y = n % cols * cell + 4, n // cols * 110 + 4
        own = art_x360.pixels((folder / f"{name}.big").read_bytes()).convert("RGBA")
        mine = [pictures[p] for m, s, i, p in places if m == name and i == 0]
        for c, im in enumerate((own, *mine)):
            im = im.resize((own.width * 2, own.height * 2), Image.NEAREST if c == 0 else Image.LANCZOS).crop((0, 0, 100, 106))
            out.paste(im, (x + c * 100, y), im)
    out.save(args.compare)


if __name__ == "__main__":
    main()
