#!/usr/bin/env python3
"""Bulkhead theme art for VisiWM. Needs Pillow and numpy; the lettering needs
Bahnschrift, which comes with Windows.

Plates of dark painted steel, riveted at the corners and rubbed bright along
the edges, with small stenciled lettering, bone-white signs, and flat red for
whatever is chosen. The rivets, seams and emblem come from ../steelparts.py.
All art is 2x (ImageScale = "2"). Sizes here are logical pixels and must match
theme.conf.

  frame-*.png     The title plate, the plate with the buttons, thin sides.
  dialog-*.png    The same without lettering and with room for one button.
  max-*.png       Square: the two plates only.
  drop-*.png      Sides and foot only, for drop-down apps.
  title-*.png     The tab behind the title: red, clear or amber.
  menu.png        A panel with a lighter top. popup.png: without it.
  menu-title.png  The logo on a lighter plate. start-title.png: the same,
                  with its own edge.
  bar*.png        The systembar. The start button and the clock are plates.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from steelparts import *  # noqa: E402,F403
from steelparts import _glyph  # noqa: E402

TOP, SIDE, FOOT = 38, 4, 6             # the borders
LEFT, MID, TALL = 40, 256, 64          # left slice; what tiles across and down
KEYS = 90                              # the plate with the buttons
RIGHT = KEYS + 92                      # right slice: that and the lettering
CUT, LOWCUT = 8, 6                     # the cut corners
BAR = 50

LIGHT = (176, 186, 192)
HIGH = (61, 66, 73)                    # the plates, top and bottom
LOW = (51, 56, 61)
PANEL = (40, 45, 49)
TILE = (57, 63, 70)
LINE = (82, 89, 96)
LETTER = (142, 147, 149)
RED = (212, 58, 42)
AMBER = (226, 160, 56)
BONE = (228, 221, 206)
DARK = (13, 16, 19)


def save(im, name):
    im.save(os.path.join(HERE, name + ".png"), optimize=True)


def noise(im, px, py, blur, seed):
    """Smooth noise as big as im, repeating every px by py logical pixels,
    with an average of 0 and a spread of 1."""
    n = np.random.default_rng(seed).normal(size=(py * S, px * S))
    fy, fx = np.fft.fftfreq(n.shape[0])[:, None], np.fft.fftfreq(n.shape[1])[None]
    n = np.fft.ifft2(np.fft.fft2(n) * np.exp(
        -2 * (math.pi * blur) ** 2 * (fx * fx + fy * fy))).real
    n = (n - n.mean()) / n.std()
    return n[np.arange(im.height) % n.shape[0]][:, np.arange(im.width) % n.shape[1]]


def grain(im, px=MID, py=TALL, seed=1):
    a = np.asarray(im).astype(float)
    k = 1 + .012 * noise(im, px, py, .6, seed) + .014 * noise(im, px, py, 9, seed + 1)
    a[..., :3] *= k[..., None]
    im.paste(to_image(a))


def plate(w, h, stops, px=MID, py=TALL, seed=1):
    """Painted steel. stops: (y, color) from top to bottom."""
    y = (np.arange(round(h * S)) + .5) / S
    a = np.full((round(h * S), round(w * S), 4), 255.0)
    for c in range(3):
        a[..., c] = np.interp(y, [s[0] for s in stops],
                              [s[1][c] for s in stops])[:, None]
    im = to_image(a)
    if px:
        grain(im, px, py, seed)
    return im


def ring(m, n=1, off=False):
    """The outermost n raw pixels of a mask."""
    # Where the shape runs off the picture there is no edge.
    a = np.pad(np.asarray(m), n)
    if off:
        a = np.pad(np.asarray(m), n, mode="edge")
    inner = Image.fromarray(a).filter(ImageFilter.MinFilter(2 * n + 1))
    return ImageChops.subtract(m, inner.crop((n, n, n + m.width, n + m.height)))


def wear(im, m, px=MID, py=TALL, seed=5, much=1.0, wide=5, off=False):
    """Paint rubbed off along the mask's edges, here and there."""
    n = noise(im, px, py, 7, seed) + .55 * noise(im, px, py, 1.1, seed + 1)
    for size in range(1, wide + 1):         # the deeper, the seldomer
        k = np.clip((n - .35 - .32 * size) * .8, 0, 1) * .2 * much
        k = k * np.asarray(ring(m, size, off))
        paint(im, Image.fromarray(k.astype(np.uint8)), LIGHT)


def rim(im, m, color=LIGHT, alpha=.3):
    paint(im, ring(m, 2), color, alpha)
    paint(im, ImageChops.subtract(m, shift(m, 0, 1)), color, alpha * .7)


def shape(im, w, h, top, low):
    """The mask of a box with cut corners, of two sizes."""
    return mask(im, lambda d, k: d.polygon([(x * k, y * k) for x, y in (
        (top, 0), (w - top, 0), (w, top), (w, h - low), (w - low, h),
        (low, h), (0, h - low), (0, top))], fill=255))


def bolt(im, x, y):
    """A small dark rivet, flush with the plate."""
    def dot(r, dy=0):
        return mask(im, lambda d, k: d.ellipse(
            [(x - r) * k, (y + dy - r) * k, (x + r) * k, (y + dy + r) * k], fill=255))
    paint(im, dot(2.5, .5), LIGHT, .2)
    paint(im, dot(2.5), DARK, .8)
    paint(im, dot(1.7), (74, 80, 86))
    paint(im, dot(.8), (34, 38, 42))


def scratch(im, x, y, seed, n=7, size=26):
    """A few fine scratches, near enough parallel, round x, y."""
    r = np.random.default_rng(seed)
    for _ in range(n):
        a, b = x + r.normal() * size * .3, y + r.normal() * size * .3
        t, l = math.radians(-62 + r.normal() * 14), size * r.uniform(.2, .5)
        m = mask(im, lambda d, k: d.line(
            [((a - math.cos(t) * l) * k, (b - math.sin(t) * l) * k),
             ((a + math.cos(t) * l) * k, (b + math.sin(t) * l) * k)],
            fill=255, width=max(1, round(.35 * k))))
        paint(im, m, LIGHT if r.random() < .6 else DARK, r.uniform(.1, .28))


def letters(im, x, y, t, color=LETTER, anchor="lm", size=8):
    layer = Image.new("RGBA", im.size, tuple(color) + (0,))
    ImageDraw.Draw(layer).text((x * S, y * S), t, fill=tuple(color) + (255,),
                               font=ImageFont.truetype("bahnschrift.ttf", size * S),
                               anchor=anchor)
    im.alpha_composite(layer)


def sign(im, x, y, size, color=BONE):
    m = emblem(im, x, y, size)
    paint(im, shift(m, 0, 2), (0, 0, 0), .5)
    paint(im, m, color)


# ---- Frames ---------------------------------------------------------------

DIM = {"focused": 1, "unfocused": .8, "attention": 1}


def plates(im, w, keys, words):
    """What is on the titlebar: seams, rivets, the emblem and the lettering."""
    x = w - keys
    if words:
        letters(im, x - 5, 7.5, "VWM-SPEC // 64-TAC", anchor="rm")
        tab = mask(im, lambda d, k: d.polygon([(a * k, b * k) for a, b in (
            (x - 52, TOP), (x - 41, TOP - 12), (x, TOP - 12), (x, TOP))], fill=255))
        paint(im, shift(tab, 0, -1), DARK, .75)
        paint(im, tab, (54, 59, 65))
        paint(im, ImageChops.subtract(tab, shift(tab, 0, 1)), LIGHT, .22)
        letters(im, x - 5, TOP - 5.5, "SYS-TAC", anchor="rm")
    seam(im, x, 0, TOP)
    for y in (7.5, TOP - 7):
        bolt(im, 8.5, y)
        bolt(im, x + 7, y)
        bolt(im, w - 8.5, y)
    sign(im, 24, TOP / 2 + .5, 19)


def frame(state, words=True, square=False):
    keys = KEYS if words else 40
    w = LEFT + MID + (RIGHT if words else keys)
    h = TOP + TALL + 12
    im = plate(w, h, ((0, HIGH), (TOP, LOW), (h, (56, 62, 67))))
    plates(im, w, keys, words)
    m = box(im, 0, 0, w, h) if square else shape(im, w, h, CUT, LOWCUT)
    app = box(im, SIDE, TOP, w - SIDE, h - FOOT)
    wide = box(im, SIDE - .5, TOP - 1, w - SIDE + .5, h - FOOT + .5)
    paint(im, ImageChops.subtract(wide, app), DARK, .9)
    if square:
        paint(im, box(im, 0, TOP - 1, w, TOP), DARK, .9)
    rim(im, m)
    wear(im, m)
    if state == "attention":
        paint(im, ring(m, 3), AMBER)
    cut(im, m)
    if DIM[state] != 1:
        shade(im, DIM[state])
    a = np.asarray(im).copy()
    if square:
        a[TOP * S:] = 0
        return Image.fromarray(a[:(TOP + 4) * S], "RGBA")
    a[TOP * S:(h - FOOT) * S, SIDE * S:(w - SIDE) * S] = 0
    return Image.fromarray(a, "RGBA")


def drop(state):
    im = frame(state, False)
    return im.crop((0, TOP * S, im.width, im.height))


def title(state):
    """The tab behind the title, from 5 below the window's top to its app."""
    w, h = 64, TOP - 5
    im = Image.new("RGBA", (w * S, h * S))
    if state == "unfocused":
        paint(im, box(im, w - 1, 7, w - .5, h - 7), LIGHT, .22)
        return im
    c = RED if state == "focused" else AMBER
    m = box(im, 0, 0, w, h + 8, 5)
    paint(im, m, DARK, .8)
    m = box(im, .5, .5, w - .5, h + 8, 4.5)
    cover(im, m, plate(w, h, ((0, [v * 1.03 for v in c]), (h, [v * .96 for v in c])), 0))
    paint(im, ImageChops.subtract(m, shift(m, 0, 1)), (255, 255, 255), .22)
    paint(im, box(im, 0, h - 1, w, h), DARK, .9)
    return im


def key(kind, state):
    """A flat round button let into the plate."""
    n = 20
    im = Image.new("RGBA", (n * S, n * S))
    c = n / 2

    def disc(r, dy=0):
        return mask(im, lambda d, k: d.ellipse(
            [(c - r) * k, (c - r + dy) * k, (c + r) * k, (c + r + dy) * k], fill=255))
    gray = (82, 90, 98)
    red = kind == "close" and state != "unfocused"
    face = np.array(RED if red else gray, float) * {
        "normal": 1, "hover": 1.22, "pressed": .74, "unfocused": .8}[state]
    paint(im, disc(8.8, .6), LIGHT, .22)
    paint(im, disc(8.8), DARK, .9)
    paint(im, disc(7.9), [min(255, round(v)) for v in face])
    paint(im, ImageChops.subtract(disc(7.9), disc(7.9, .5)), (255, 255, 255), .2)
    ink = (250, 240, 232) if red else {"unfocused": (142, 149, 155),
                                       "hover": (255, 255, 255)}.get(state, (205, 210, 213))
    if kind == "min":                       # it sits low, as in the mock-up
        g = box(im, c - 3.5, c + 1.5, c + 3.5, c + 3)
    elif kind == "max":
        g = ImageChops.subtract(box(im, c - 3.5, c - 3.5, c + 3.5, c + 3.5, .5),
                                box(im, c - 2, c - 2, c + 2, c + 2))
    else:
        g = mask(im, lambda d, k: _glyph(d, k, c, kind, 1.3))
    paint(im, g, ink)
    return im


# ---- Panels ---------------------------------------------------------------

def panel(w, h, head):
    """Near the size it is mostly shown at, so that its grain hardly stretches."""
    stops = ((0, HIGH), (6, HIGH), (15, PANEL), (h, PANEL)) if head else (
        (0, (46, 51, 56)), (h, PANEL))
    im = plate(w, h, stops, w, h, 11)
    if head:
        scratch(im, w - 22, h - 26, 4, 12)
    m = shape(im, w, h, 5, 5)
    rim(im, m)
    wear(im, m, w, h, 21, 1.2, 5)
    cut(im, m)
    return im


def heading():
    """The lighter plate at the top of a menu, down to its dark line, with the
    logo in the middle of the top edge: Fill "Center" draws it once, and its
    ends fill the rest."""
    w, h = 10 + 100 + 10, 38                # and 4 clear, above the first line
    im = even(plate(w, h, ((0, HIGH), (h, (54, 59, 66))), w, h, 31))
    paint(im, box(im, 0, h - 1, w, h), DARK, .9)
    paint(im, box(im, 0, 0, .5, h), LIGHT, .14)
    paint(im, box(im, w - .5, 0, w, h), LIGHT, .14)
    logo(im, 18.5, color=BONE)
    return im.crop((0, 0, im.width, (h + 4) * S))


def nameplate():
    w, h = 14 + 100 + 14, 34
    im = even(plate(w, h, ((0, HIGH), (h, LOW)), w, h, 31))
    m = shape(im, w, h, 5, 5)
    rim(im, m)
    worn = im.copy()
    wear(worn, m, w, h, 23)
    ends(im, worn, 14)
    for x in (7.5, w - 7.5):
        for y in (7.5, h - 7.5):
            bolt(im, x, y)
    cut(im, m)
    logo(im, h / 2, color=BONE)
    return im


def tile(w, h, r, color, line=None, wide=.5, gap=(0, 0), edge=True):
    """A flat box that stretches: chosen rows, cells, entries, buttons. gap:
    clear space at its sides, and above and below. edge: a dark line round it."""
    im = Image.new("RGBA", (w * S, h * S))
    x, y = gap
    if edge:
        paint(im, box(im, x, y, w - x, h - y, r + .5), DARK, .7)
        x, y = x + 1, y + 1
    m = box(im, x, y, w - x, h - y, r)
    cover(im, m, plate(w, h, ((0, [v * 1.04 for v in color]),
                              (h, [v * .96 for v in color])), 0))
    if line:
        paint(im, ring(m, round(wide * S)), line)
    elif edge:
        paint(im, ImageChops.subtract(m, shift(m, 0, 1)), (255, 255, 255), .16)
    return im


# ---- The systembar --------------------------------------------------------

def bar(w=16 + 512 + 16):
    im = plate(w, BAR, ((0, (52, 57, 62)), (BAR, (42, 47, 51))), 512, BAR, 41)
    paint(im, box(im, 0, 0, w, .5), DARK, .9)
    paint(im, box(im, 0, .5, w, 1.5), LIGHT, .3)
    paint(im, box(im, 0, 5, w, 6), DARK, .6)
    paint(im, box(im, 0, 6, w, 6.5), LIGHT, .16)
    wear(im, box(im, 0, .5, w, BAR), 512, BAR, 43, off=True)
    return im


def bar_plate(w, light=1.0, seed=51):
    im = plate(w, BAR, ((0, (56, 61, 67)), (BAR, (44, 49, 54))), w, BAR, seed)
    paint(im, box(im, 0, 0, w, .5), DARK, .9)
    paint(im, box(im, 0, .5, w, 1.5), LIGHT, .34)
    wear(im, box(im, 0, .5, w, BAR), w, BAR, seed + 2, off=True)
    if light != 1:
        shade(im, light)
    return im


def start(hover):
    w = 54 + 60 + 22
    im = bar_plate(w, 1.18 if hover else 1)
    seam(im, w - 1.5, 0, BAR)
    for y in (9, BAR - 8):
        bolt(im, 8, y)
        bolt(im, w - 9, y)
    sign(im, 32, BAR / 2 + .5, 28, (255, 252, 244) if hover else BONE)
    return im


def clock(hover):
    w = 20 + 60 + 104
    im = bar_plate(w, 1.18 if hover else 1, 61)
    scratch(im, 40, 34, 6, 8)
    seam(im, 1, 0, BAR)
    for y in (9, BAR - 8):
        bolt(im, 9, y)
        bolt(im, w - 8, y)
    letters(im, w - 14, 9.5, "VWM-SPEC // 64-TAC", anchor="rm")
    return im


def wallpaper():
    """Near black with a little teal, lighter in the middle."""
    y, x = np.mgrid[-1:1:1080j, -1:1:1920j]
    fall = np.exp(-(x * x * 1.1 + (y + .1) ** 2 * 1.5))[..., None]
    a = np.full((1080, 1920, 4), 255.0)
    n = np.random.default_rng(3).normal(size=(1080, 1920, 1))
    a[..., :3] = np.array((7, 10, 12)) + np.array((6, 9, 10)) * fall + n * .6
    to_image(a).convert("RGB").save(os.path.join(HERE, "wallpaper.jpg"),
                                    quality=93, optimize=True)


def main():
    for state in DIM:
        save(frame(state), "frame-" + state)
        save(frame(state, False), "dialog-" + state)
        save(drop(state), "drop-" + state)
        save(frame(state, square=True), "max-" + state)
        save(title(state), "title-" + state)
    for kind in ("min", "max", "restore", "close"):
        for state in ("normal", "hover", "pressed", "unfocused"):
            if (kind, state) == ("restore", "unfocused"):
                continue              # the format has no key for it
            save(key(kind, state),
                 f"{kind if kind != 'max' else 'maximize'}-{state}")
    save(panel(190, 320, True), "menu")
    save(panel(190, 120, False), "popup")
    save(heading(), "menu-title")
    save(nameplate(), "start-title")
    save(tile(24, 24, 4, RED, edge=False), "selected")
    save(tile(40, 28, 4, RED, gap=(6, 1), edge=False), "menu-selected")
    save(tile(24, 24, 4, (17, 21, 25), LINE), "input")
    save(tile(24, 18, 3, TILE, LINE), "cell")
    save(tile(24, 18, 3, (64, 71, 79), (150, 161, 172), 1), "cell-current")
    save(bar(), "bar")
    for hover in (False, True):
        end = "-hover" if hover else ""
        save(start(hover), "bar-start" + end)
        save(clock(hover), "bar-clock" + end)
    for name, color, line, wide, gap in (
            ("space", TILE, None, 0, 9),
            ("space-hover", (72, 79, 87), LINE, .5, 9),
            ("space-current", (62, 69, 76), (136, 147, 158), 1.5, 7),
            ("space-current-hover", (76, 84, 92), (176, 187, 198), 1.5, 7),
            ("task", TILE, None, 0, 10),
            ("task-hover", (72, 79, 87), LINE, .5, 10),
            ("task-focused", RED, None, 0, 10),
            ("task-focused-hover", (232, 78, 60), None, 0, 10)):
        save(tile(24, BAR, 5, color, line, wide, (0, gap)), "bar-" + name)
    wallpaper()


if __name__ == "__main__":
    main()
