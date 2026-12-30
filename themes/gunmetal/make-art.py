#!/usr/bin/env python3
"""Gunmetal theme art for InvisiWM. Needs Pillow and numpy.

Smooth blue-grey panels with thin machined edges, hatched recesses and one
blue accent. Nothing is photographed: the metal's faint grain is made here.
The parts come from ../steelparts.py. All art is 2x (ImageScale = "2"). Sizes
here are logical pixels and must match theme.conf.

  frame-*.png     A rim round a flat titlebar with the knot on its left. The
                  hatching along the top and bottom tiles; where it starts and
                  ends is inside the corners. Attention lights it amber.
  dialog-*.png    The same with room for only a close button.
  max-*.png       Square, and only a titlebar.
  drop-*.png      Sides and bottom only, for drop-down apps.
  title*.png      Laid over the titlebar for each tab: a line at its end.
                  Tabs behind are darker.
  menu.png        The same rim round a flat panel; popup.png is a thinner one.
  menu-title.png  A plate with the knot; also the start menu's.
  bar*.png        The systembar: the start button and the clock are plates
                  with a slanted end.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageChops, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from steelparts import *  # noqa: E402,F403
from steelparts import _glyph  # noqa: E402

TOP, SIDE, BOTTOM = 40, 5, 8
RIM = 5                                # the rim above the titlebar
LEFT, FOOT, HEAD = 46, 26, 64          # frame slice left, bottom and top
KEYS, KEY = 98, 42                     # room for three buttons, for one
TW, TH = 256, 64                       # what tiles in a frame
PITCH = 3.2                            # hatching; must divide TW and TW / 2
BAR = 48
CUT = 4                                # the cut corners

EDGE = (168, 184, 194)
PANEL = (33, 39, 43)
DARK = (22, 26, 29)
LINE = (66, 75, 81)
AMBER = (240, 165, 60)
BLUE = (46, 92, 150)
BRIGHT = (78, 140, 220)
KNOT = (196, 203, 206)


class Smooth(Steel):
    """Plain metal with a faint grain, instead of a photographed plate."""

    def __init__(self, w, h, tone, grain=0.012):
        n = np.random.default_rng(7).normal(size=(h * S, w * S))
        fy = np.fft.fftfreq(h * S)[:, None]
        fx = np.fft.fftfreq(w * S)[None]
        # Longer across than down; the transform makes it tile.
        keep = np.exp(-(fx / .06) ** 2 - (fy / .22) ** 2)
        n = np.fft.ifft2(np.fft.fft2(n) * keep).real
        n = 1 + n / n.std() * grain
        self.a = np.array(tone, float) * n[..., None]


RIMS = Smooth(TW, TH, (57, 65, 70))
FACE = Smooth(TW, TH, (41, 48, 53))
SMALL = Smooth(TW // 2, TH, (57, 65, 70))
SMALLFACE = Smooth(TW // 2, TH, (41, 48, 53))


def save(im, name):
    im.save(os.path.join(HERE, name + ".png"), optimize=True)


def poly(im, *points):
    return mask(im, lambda d, k: d.polygon([(x * k, y * k) for x, y in points],
                                           fill=255))


def recess(im, m, lit=None):
    """A hatched recess in the rim."""
    paint(im, ImageChops.subtract(m.filter(ImageFilter.MaxFilter(3)), m),
          EDGE, 0.3)
    paint(im, m, (19, 23, 26))
    w, h = im.width / S, im.height / S

    def lines(d, k):
        # Counted from the left end of the tile, so the pattern meets itself.
        x = -PITCH * int(h / PITCH + 1)
        while x < w + h:
            d.line([(x * k, h * k), ((x + h) * k, 0)], fill=255,
                   width=round(1.1 * k))
            x += PITCH
    paint(im, ImageChops.multiply(mask(im, lines), m),
          lit or (86, 97, 104), 0.95 if lit else 0.8)


def rim(im, w, h, wide, start, sides=(), top=True, bottom=None, lit=None):
    """Recesses along the rim: top and bottom from start to w - start, and
    down the sides between each pair in sides."""
    a, b, s = 1.3, wide - 1.1, wide - 2.4
    if top:
        recess(im, poly(im, (start, a), (w - start, a), (w - start - s, b),
                        (start + s, b)), lit)
    if bottom:
        lo, hi = h - 1.3, h - bottom + 1.1
        s = lo - hi
        recess(im, poly(im, (start, lo), (w - start, lo), (w - start - s, hi),
                        (start + s, hi)), lit)
    s = b - a
    for y0, y1 in sides:
        recess(im, poly(im, (a, y0), (b, y0 + s), (b, y1 - s), (a, y1)), lit)
        recess(im, poly(im, (w - a, y0), (w - b, y0 + s), (w - b, y1 - s),
                        (w - a, y1)), lit)


def edge(im, m, light=0.5, top=True):
    """A fine machined edge: a light line all round, brighter above. top:
    False when the shape runs on past the top of the picture."""
    inner = m.filter(ImageFilter.MinFilter(3))
    # MinFilter does not see past the picture, so its border is added.
    a = np.asarray(inner).copy()
    a[-1:] = 0
    if top:
        a[:1] = 0
    a[:, :1] = a[:, -1:] = 0
    line = ImageChops.subtract(m, Image.fromarray(a))
    paint(im, line, EDGE, light * .7)
    if top:
        paint(im, ImageChops.subtract(m, shift(m, 0, 2)), EDGE, light * .5)


# ---- Frames ---------------------------------------------------------------

STATES = {"focused": 1.0, "unfocused": 0.72, "attention": 1.0}


def frame(state, kind="frame"):
    right = {"frame": KEYS, "max": KEYS, "dialog": KEY, "drop": FOOT}[kind]
    head = {"max": TOP, "drop": 0}.get(kind, HEAD)
    w = (FOOT if kind == "drop" else LEFT) + TW + right
    h = head + (4 if kind == "max" else TH + FOOT)
    top = 0 if kind == "drop" else TOP
    lit = AMBER if state == "attention" else None
    left = FOOT if kind == "drop" else LEFT
    im = RIMS.plate(w, h, x0=-left, y0=-head, slope=0)

    if top:
        x = 0 if kind == "max" else SIDE
        y = 0 if kind == "max" else RIM
        face = FACE.plate(w, TOP, x0=-left, slope=0.34)
        m = box(im, x, y, w - x, TOP - 1, 0 if kind == "max" else 2)
        full = Image.new("RGBA", im.size)
        full.paste(face, (0, 0))
        paint(im, m.filter(ImageFilter.MaxFilter(3)), (0, 0, 0), 0.55)
        cover(im, m, full)
        paint(im, ImageChops.subtract(m, shift(m, 0, 1)), EDGE, 0.32)
        paint(im, box(im, 0, TOP - 1, w, TOP), (8, 10, 11), 0.85)
        knot(im, 25, 21 if kind != "max" else 20, 25, AMBER if lit else KNOT)

    if kind == "max":
        paint(im, box(im, 0, 0, w, 1), AMBER if lit else EDGE, .8 if lit else .3)
        keep = box(im, 0, 0, w, TOP)
        cut(im, keep)
    else:
        hole = box(im, SIDE, top - 1 if top else -8, w - SIDE, h - BOTTOM, 0)
        paint(im, ImageChops.subtract(hole.filter(ImageFilter.MaxFilter(3)), hole),
              (6, 8, 9), 0.8)
        sides = [(h - FOOT + 3, h - BOTTOM - 1)]
        if top:
            sides.append((TOP + 3, HEAD - 3))
        rim(im, w, h, RIM, 17, sides, top=bool(top), bottom=BOTTOM, lit=lit)
        if kind == "drop":
            m = cut_box(im, 0, -20, w, h, CUT)
        else:
            m = cut_box(im, 0, 0, w, h, CUT)
        edge(im, m, top=bool(top))
        cut(im, m)
        a = np.asarray(im).copy()
        a[top * S:round((h - BOTTOM) * S), SIDE * S:(w - SIDE) * S] = 0
        im = Image.fromarray(a, "RGBA")
    shade(im, STATES[state])
    return im


def title(state):
    """One tab's part of the titlebar, clear but for its end."""
    im = Image.new("RGBA", (48 * S, TOP * S))
    if state == "unfocused":
        paint(im, box(im, 0, RIM + .5, 48, TOP - 1), (0, 0, 0), 0.2)
        a = np.asarray(im).astype(float)          # fades in, beside the knot
        a[..., 3] *= np.clip(np.arange(48 * S) / (14 * S), 0, 1)
        im = to_image(a)
    paint(im, box(im, 46.5, 12, 47, 33), (0, 0, 0), 0.6)
    paint(im, box(im, 47, 12, 47.5, 33), EDGE, 0.3)
    return im


def key(kind, state):
    """A small flat disc with a dark mark, in a 22 px picture."""
    size = 22
    im = Image.new("RGBA", (size * S, size * S))
    c = size / 2

    def disc(r):
        return mask(im, lambda d, k: d.ellipse(
            [(c - r) * k, (c - r) * k, (c + r) * k, (c + r) * k], fill=255))
    face = {"normal": (139, 149, 156), "unfocused": (82, 90, 95),
            "hover": (206, 84, 70) if kind == "close" else (92, 152, 226),
            "pressed": (150, 56, 46) if kind == "close" else (50, 98, 158)}[state]
    paint(im, disc(9.4), (0, 0, 0), 0.4)
    paint(im, disc(8.6), face)
    paint(im, ImageChops.subtract(disc(8.6), shift(disc(8.6), 0, 1)),
          (255, 255, 255), 0.25)
    g = mask(im, lambda d, k: _glyph(d, k, c, kind, 1.5))
    paint(im, g, (250, 250, 250) if state in ("hover", "pressed") else (24, 29, 32))
    return im


# ---- Panels ---------------------------------------------------------------

def panel(w, h, wide, corner, foot):
    """A rim round a flat panel; its recesses start inside the corners."""
    im = SMALL.plate(w, h, x0=-corner, y0=-corner, slope=0)
    m = box(im, wide, wide, w - wide, h - wide, 3)
    paint(im, m.filter(ImageFilter.MaxFilter(3)), (6, 8, 9), 0.8)
    paint(im, m, PANEL)
    paint(im, ImageChops.subtract(m, m.filter(ImageFilter.MinFilter(3))), EDGE, .14)
    if foot:
        rim(im, w, h, wide - 1, corner - 12, [(h - foot + 4, h - 12)],
            bottom=wide - 1)
    out = cut_box(im, 0, 0, w, h, CUT)
    edge(im, out, 0.45)
    cut(im, out)
    return im


def heading():
    w, h = 46 + 128 + 46, TOP
    im = SMALLFACE.plate(w, h, x0=-46, slope=0.3, light=1.12)
    knot(im, 24, 19.5, 28, KNOT)
    # A small ring with a diamond in it.
    x, y = w - 23, 19.5

    def ring(r):
        return mask(im, lambda d, k: d.ellipse(
            [(x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k], fill=255))
    paint(im, ring(11), LINE)
    paint(im, ring(10), (27, 32, 36))

    def diamond(r):
        return poly(im, (x, y - r), (x + r, y), (x, y + r), (x - r, y))
    paint(im, ImageChops.subtract(diamond(6), diamond(4.4)), KNOT, 0.85)
    paint(im, diamond(2), KNOT, 0.85)
    paint(im, box(im, 0, h - 1.5, w, h - .5), (8, 10, 11), 0.8)
    paint(im, box(im, 0, h - .5, w, h), EDGE, 0.2)
    cut(im, box(im, 0, 0, w, h + 4, 2))
    return im


def tile(w, h, r, colour, line=None, wide=1.0, slope=0.0, y0=0, y1=None, x0=0):
    """A flat panel that stretches: rows picked out, cells, entries, slots."""
    im = Image.new("RGBA", (w * S, h * S))
    y1 = h if y1 is None else y1
    m = box(im, x0, y0, w - x0, y1, r)
    ys = np.clip((np.arange(h * S) / S - y0) / (y1 - y0), 0, 1)[:, None, None]
    a = np.full((h * S, w * S, 4), 255.0)
    a[..., :3] = np.array(colour, float) * (1 + slope * (0.5 - ys))
    if line:
        paint(im, m, line)
        m = box(im, x0 + wide, y0 + wide, w - x0 - wide, y1 - wide,
                max(r - wide, 0))
    cover(im, m, to_image(a))
    return im


# ---- The systembar --------------------------------------------------------

def bar():
    w = 24 + TW + 24
    im = FACE.plate(w, BAR, x0=-24, slope=0.25, light=.8)
    paint(im, box(im, 0, 0, w, 1), (6, 8, 9), 0.9)
    paint(im, box(im, 0, 1, w, 1.5), EDGE, 0.45)
    # A thin inner step above and below, as if let into the plates.
    paint(im, box(im, 0, 4, w, 4.5), (0, 0, 0), 0.5)
    paint(im, box(im, 0, 4.5, w, 5), EDGE, 0.12)
    paint(im, box(im, 0, BAR - 4, w, BAR - 3.5), (0, 0, 0), 0.5)
    paint(im, box(im, 0, BAR - 3.5, w, BAR - 3), EDGE, 0.12)
    return im


def plate(im, m, hover):
    w, h = im.width / S, im.height / S
    paint(im, m.filter(ImageFilter.GaussianBlur(3)), (0, 0, 0), .5)
    cover(im, m, SMALLFACE.plate(w, h, slope=.35, light=1.5 if hover else 1.22))
    edge(im, m, 0.55)


def screw(im, x, y):
    def dot(r):
        return mask(im, lambda d, k: d.ellipse(
            [(x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k], fill=255))
    paint(im, dot(2.1), (12, 15, 17))
    paint(im, dot(1.5), (112, 123, 130))
    paint(im, poly(im, (x - 1.2, y + .7), (x + .7, y - 1.2), (x + 1.2, y - .7),
                   (x - .7, y + 1.2)), (20, 24, 27))


def start(hover):
    """The start button, with its right end cut on a slant."""
    w = 50 + 128 + 28
    im = Image.new("RGBA", (w * S, BAR * S))
    plate(im, poly(im, (0, 1), (w - 16, 1), (w - 3, 14), (w - 3, BAR),
                   (0, BAR)), hover)
    knot(im, 27, 23.5, 32, (228, 233, 236) if hover else KNOT)
    screw(im, w - 8.5, BAR - 6.5)
    screw(im, w - 18, 6.5)
    return im


def clock(hover):
    """The start button's other half, at the right end of the bar."""
    w = 28 + 24 + 12
    im = Image.new("RGBA", (w * S, BAR * S))
    plate(im, poly(im, (16, 1), (w, 1), (w, BAR), (3, BAR), (3, 14)), hover)
    screw(im, 8.5, BAR - 6.5)
    screw(im, 18, 6.5)
    return im


def wallpaper():
    """Big dark panels with faint seams, 1920 x 1080."""
    W, H = 1920 // S, 1080 // S
    y, x = np.mgrid[-1:1:1080j, -1:1:1920j]
    fall = np.clip(1.1 - .35 * (x * x + y * y), .4, 1.1)[..., None]
    a = np.full((1080, 1920, 4), 255.0)
    rng = np.random.default_rng(3)
    a[..., :3] = np.array((21, 25, 28)) * fall + rng.normal(size=(1080, 1920, 1)) * .7
    im = to_image(a)

    def panels(points, tone):
        m = poly(im, *points)
        paint(im, m, (0, 0, 0) if tone < 0 else (150, 170, 185), abs(tone))
        ring = ImageChops.subtract(m, m.filter(ImageFilter.MinFilter(5)))
        paint(im, ring, (0, 0, 0), 0.6)
        paint(im, shift(ring, 1, 2), EDGE, 0.05)
    panels([(-9, -9), (330, -9), (330, 60), (300, 90), (96, 90), (70, 116),
            (70, 210), (-9, 210)], .012)
    panels([(710, -9), (710, 56), (732, 78), (W + 9, 78), (W + 9, -9)], .02)
    panels([(732, 84), (732, 236), (752, 256), (W + 9, 256), (W + 9, 84)], -.12)
    panels([(-9, 380), (88, 380), (112, 404), (178, 404), (178, H + 9),
            (-9, H + 9)], .014)
    panels([(184, 398), (420, 398), (446, 424), (446, H + 9), (184, H + 9)], -.1)
    panels([(620, H + 9), (620, 440), (646, 414), (W + 9, 414), (W + 9, H + 9)],
           .014)
    for x0, y0 in ((900, 226), (30, 186)):          # little vents
        for j in range(4):
            v = box(im, x0, y0 + j * 5, x0 + 24, y0 + j * 5 + 1.6, .8)
            paint(im, v, (0, 0, 0), 0.65)
            paint(im, shift(v, 0, 2), EDGE, 0.04)
    for cx, cy in ((722, 66), (944, 94), (20, 394), (166, 416), (434, 430),
                   (634, 440), (316, 10), (944, 426)):
        dot = box(im, cx - 1.5, cy - 1.5, cx + 1.5, cy + 1.5, 1.5)
        paint(im, dot, (0, 0, 0), 0.7)
    im.convert("RGB").save(os.path.join(HERE, "wallpaper.jpg"), quality=92,
                           optimize=True)


def main():
    for state in STATES:
        for kind in ("frame", "max", "dialog", "drop"):
            save(frame(state, kind), f"{kind}-{state}")
    for state in ("focused", "unfocused"):
        save(title(state), f"title-{state}")
    for kind in ("min", "max", "restore", "close"):
        for state in ("normal", "hover", "pressed", "unfocused"):
            if (kind, state) == ("restore", "unfocused"):
                continue              # the format has no key for it
            save(key(kind, state),
                 f"{kind if kind != 'max' else 'maximize'}-{state}")
    save(panel(28 + 128 + 28, 28 + TH + 46, 8, 28, 46), "menu")
    save(panel(12 + 128 + 12, 12 + TH + 12, 4, 12, 0), "popup")
    save(heading(), "menu-title")
    save(tile(24, 24, 3, BLUE, (66, 116, 180), slope=.22), "selected")
    save(tile(24, 24, 3, DARK, LINE), "input")
    save(tile(24, 18, 3, DARK, LINE), "cell")
    save(tile(24, 18, 3, (36, 58, 84), BRIGHT, 1.5), "cell-current")
    save(bar(), "bar")
    for hover in (False, True):
        end = "-hover" if hover else ""
        save(start(hover), "bar-start" + end)
        save(clock(hover), "bar-clock" + end)
    at = dict(y0=8, y1=BAR - 8, x0=1)
    for name, colour, line, wide in (
            ("slot-plain", DARK, LINE, 1), ("slot-hover", (42, 50, 56), (104, 117, 125), 1),
            ("slot-lit", (31, 46, 64), BRIGHT, 1.5),
            ("slot-lit-hover", (40, 62, 88), (120, 174, 240), 1.5)):
        save(tile(36, BAR, 4, colour, line, wide, **at), "bar-" + name)
    for name, colour, line in (
            ("plain", (39, 46, 51), (72, 82, 88)), ("hover", (62, 72, 79), (120, 134, 142)),
            ("focused", (66, 76, 83), (138, 152, 160))):
        save(tile(36, BAR, 5, colour, line, slope=.24, **at), "bar-task-" + name)
    wallpaper()


if __name__ == "__main__":
    main()
