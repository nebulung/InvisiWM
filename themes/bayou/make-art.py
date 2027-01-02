#!/usr/bin/env python3
"""Bayou theme art for VisiWM. Needs Pillow and numpy; the lettering needs
Bahnschrift, which comes with Windows.

Olive armor plate round near-black screens: riveted, with braced lower
corners, faint stenciled lettering, a sign in cream and blue, and lime for
whatever is chosen. The seams and emblem come from ../steelparts.py.
All art is 2x (ImageScale = "2"). Sizes here are logical pixels and must match
theme.conf.

  frame-*.png     The title plate, the plate with the buttons, thin sides.
  dialog-*.png    The same without lettering and with room for one button.
  max-*.png       Square: the two plates only.
  drop-*.png      Sides and foot only, for drop-down apps.
  title-*.png     The tab behind the title: lime, clear or amber.
  menu.png        A dark screen in a braced rim. popup.png: without braces.
  menu-title.png  The plate at a menu's top. start-title.png: one of its own.
  bar*.png        The systembar. The start button, the workspaces and the
                  clock are plates that stand 4 higher than the rest.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from steelparts import *  # noqa: E402,F403
from steelparts import _glyph  # noqa: E402

TOP, SIDE, FOOT = 40, 5, 12            # the borders
RAIL = 5                               # the foot's plate; above it, dark
LEFT, MID, TALL = 40, 256, 64          # left slice; what tiles across and down
KEYS = 86                              # the plate with the buttons
RIGHT = KEYS + 100                     # right slice: that and the lettering
LOW_SLICE = 20
CUT = 6                                # the cut corners
BRACE = 19                             # the braces in the lower corners
BAR, STEP = 56, 4

LIGHT = (176, 181, 152)
HIGH = (67, 74, 57)                    # the plates, top and bottom
LOW = (54, 60, 45)
STRIP = (43, 46, 37)                   # behind the tabs
SCREEN = (18, 23, 17)
TILE = (69, 76, 58)
LINE = (98, 105, 82)
LETTER = (138, 143, 119)
LIME = (138, 198, 46)
AMBER = (226, 168, 62)
RED = (211, 78, 61)
CREAM = (229, 221, 200)
BLUE = (92, 146, 174)
INK = (22, 29, 13)
DARK = (10, 13, 9)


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
    paint(im, dot(1.7), (92, 98, 80))
    paint(im, dot(.8), (38, 42, 31))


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


def letters(im, x, y, t, color=LETTER, anchor="lm", size=6.5):
    layer = Image.new("RGBA", im.size, tuple(color) + (0,))
    ImageDraw.Draw(layer).text((x * S, y * S), t, fill=tuple(color) + (255,),
                               font=ImageFont.truetype("bahnschrift.ttf", round(size * S)),
                               anchor=anchor)
    im.alpha_composite(layer)


def sign(im, x, y, size, colors=(BLUE, CREAM, BLUE)):
    """The emblem, its three strands in colors of their own."""
    u = size / 973
    paint(im, shift(emblem(im, x, y, size), 0, 2), (0, 0, 0), .4)
    for strand, color in zip(EMBLEM, colors):
        paint(im, mask(im, lambda d, k: d.polygon(
            [((x + (a - 511.5) * u) * k, (y + (b - 512) * u) * k)
             for a, b in strand], fill=255)), color)


def brace(w, h, size, right):
    """The points of a brace in a lower corner."""
    p = ((0, h - size), (7, h - size), (size + 1, h - RAIL), (size + 1, h), (0, h))
    return [(w - x, y) if right else (x, y) for x, y in p]


def braces(im, w, h, size=BRACE, top=0):
    """Both, on a frame w by h. top: how much of the picture is above it."""
    for right in (False, True):
        m = mask(im, lambda d, k: d.polygon(
            [(x * k, (y + top) * k) for x, y in brace(w, h, size, right)], fill=255))
        paint(im, m.filter(ImageFilter.GaussianBlur(3)), (0, 0, 0), .5)
        cover(im, m, plate(im.width / S, im.height / S,
                           ((0, HIGH), (im.height / S, HIGH)), 0))
        paint(im, ring(m, 1), LIGHT, .36)
        x = w - 8 if right else 8
        bolt(im, x, h + top - 7.5)


# ---- Frames ---------------------------------------------------------------

DIM = {"focused": 1, "unfocused": .94, "attention": 1}


def plates(im, w, keys, words, state):
    """What is on the titlebar: the strip for the tabs, seams, rivets and
    lettering."""
    x = w - keys
    if state != "unfocused":
        # Dark behind the tab, as tall as it is.
        m = box(im, LEFT, 4, x, TOP)
        cover(im, m, plate(w, im.height / S, ((0, STRIP), (TOP, STRIP),
                                              (TOP + 1, STRIP)), MID, TALL, 3))
        paint(im, ImageChops.subtract(m, shift(m, 0, 1)), DARK, .6)
        paint(im, box(im, LEFT - .5, 4, LEFT, TOP), DARK, .6)
    sign(im, 24, TOP / 2 + 1, 20)
    if words:
        letters(im, x - 5, 8, "SPEC-020", anchor="rm")
        letters(im, x - 5, TOP - 5.5, "VISIWM ARMOR // TAC-SPEC-01", anchor="rm")
    seam(im, x, 1, TOP)
    for y in (7.5, TOP - 7.5):
        bolt(im, 8, y)
        bolt(im, w - 8, y)
        if words:
            bolt(im, x + 6, y)


def frame(state, words=True, square=False):
    keys = KEYS if words else 42
    w = LEFT + MID + (RIGHT if words else keys)
    h = TOP + TALL + LOW_SLICE
    im = plate(w, h, ((0, HIGH), (TOP, LOW), (h, HIGH)))
    plates(im, w, keys, words, state)
    m = box(im, 0, 0, w, h) if square else shape(im, w, h, CUT, CUT)
    app = box(im, SIDE, TOP, w - SIDE, h - RAIL)
    wide = box(im, SIDE - .5, TOP - 1, w - SIDE + .5, h - RAIL + .5)
    paint(im, ImageChops.subtract(wide, app), DARK, .9)
    paint(im, app, SCREEN)
    if square:
        paint(im, box(im, 0, TOP - 1, w, TOP), DARK, .9)
    else:
        braces(im, w, h)
    rim(im, m)
    wear(im, m, much=.7, wide=3)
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
    """The tab behind the title, from 4 below the window's top to its app."""
    w, h = 64, TOP - 4
    im = Image.new("RGBA", (w * S, h * S))
    if state == "unfocused":
        paint(im, box(im, w - 1, 7, w - .5, h - 7), LIGHT, .16)
        return im
    c = LIME if state == "focused" else AMBER
    m = box(im, .5, .5, w - .5, h + 8, 3)
    paint(im, box(im, 0, 0, w, h + 8, 3.5), DARK, .8)
    cover(im, m, plate(w, h, ((0, [v * 1.03 for v in c]), (h, [v * .97 for v in c])), 0))
    paint(im, ImageChops.subtract(m, shift(m, 0, 1)), (255, 255, 255), .3)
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
    face = (118, 125, 106)
    if state == "hover":
        face = RED if kind == "close" else LIME
    if state == "pressed":
        face = [v * .72 for v in (RED if kind == "close" else LIME)]
    if state == "unfocused":
        face = (108, 115, 97)
    paint(im, disc(9, .6), LIGHT, .25)
    paint(im, disc(9), DARK, .8)
    paint(im, disc(8.1), [min(255, round(v)) for v in face])
    paint(im, ImageChops.subtract(disc(8.1), disc(8.1, .5)), (255, 255, 240), .28)
    if kind == "min":                       # it sits low, as in the mock-up
        g = box(im, c - 3.5, c + 1, c + 3.5, c + 2.5)
    elif kind == "max":
        g = ImageChops.subtract(box(im, c - 3.8, c - 3.8, c + 3.8, c + 3.8, .5),
                                box(im, c - 2.4, c - 2.4, c + 2.4, c + 2.4))
    else:
        g = mask(im, lambda d, k: _glyph(d, k, c, kind, 1.4))
    paint(im, g, INK)
    return im


# ---- Panels ---------------------------------------------------------------

def panel(w, h, braced):
    """Near the size it is mostly shown at, so that its grain hardly stretches."""
    n = RAIL if braced else 3
    im = plate(w, h, ((0, HIGH), (h, LOW)), w, h, 11)
    m = shape(im, w, h, CUT if braced else 4, CUT if braced else 4)
    t = n + 3 if braced else n             # a menu's title joins the top
    app = box(im, n, t, w - n, h - n)
    paint(im, box(im, n - .5, t - .5, w - n + .5, h - n + .5), DARK, .9)
    cover(im, app, plate(w, h, ((0, SCREEN), (h, SCREEN)), w, h, 13))
    if braced:
        braces(im, w, h)
    rim(im, m, alpha=.36)
    wear(im, m, w, h, 21, .8, 3)
    cut(im, m)
    return im


def heading():
    """The plate at the top of a menu, under the panel's own top edge, and 6
    clear, above the first line. The logo is in the middle of the top edge:
    Fill "Center" draws it once, and its ends fill the rest."""
    w, h = 14 + 100 + 14, 34
    im = even(plate(w, h, ((0, HIGH), (h, (58, 64, 49))), w, h, 31))
    im = im.crop((0, 0, im.width, (h + 6) * S))
    paint(im, box(im, 0, h - 1, w, h), DARK, .9)
    side = ImageChops.lighter(box(im, 0, 0, 1, h), box(im, w - 1, 0, w, h))
    paint(im, side, LIGHT, .36)
    for x in (8, w - 8):
        bolt(im, x, 2.5)
    cut(im, box(im, 0, 0, w, h))
    logo(im, 15, color=CREAM, strands=(BLUE, CREAM, BLUE))
    return im


def dial(im, x, y, r):
    def disc(q, dy=0):
        return mask(im, lambda d, k: d.ellipse(
            [(x - q) * k, (y - q + dy) * k, (x + q) * k, (y + q + dy) * k], fill=255))
    paint(im, disc(r, .7), LIGHT, .3)
    paint(im, disc(r), (30, 34, 25))
    paint(im, disc(r * .55), (112, 118, 98))
    paint(im, disc(r * .36), (52, 57, 43))


def nameplate():
    w, h = 14 + 100 + 14, 34
    im = even(plate(w, h, ((0, HIGH), (h, LOW)), w, h, 31))
    m = shape(im, w, h, 4, 4)
    rim(im, m)
    worn = im.copy()
    wear(worn, m, w, h, 23, .8, 3)
    ends(im, worn, 14)
    for x in (7.5, w - 7.5):
        for y in (7.5, h - 7.5):
            bolt(im, x, y)
    cut(im, m)
    logo(im, h / 2, color=CREAM, strands=(BLUE, CREAM, BLUE))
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

def face(w, top, seed, light=1.0, px=None):
    """A piece of the bar, its plate starting at top."""
    im = plate(w, BAR, ((0, HIGH), (top, HIGH), (BAR, LOW)), px or w, BAR, seed)
    paint(im, box(im, 0, top, w, top + .5), DARK, .9)
    paint(im, box(im, 0, top + .5, w, top + 1.5), LIGHT, .36)
    if light != 1:
        shade(im, light)
    return im


def bar(w=16 + 512 + 16):
    im = face(w, STEP, 41, px=512)
    # The long panel the windows' buttons are on.
    for y, c, a in ((STEP + 6, DARK, .6), (STEP + 7, LIGHT, .14),
                    (BAR - 5, DARK, .5), (BAR - 4, LIGHT, .2)):
        paint(im, box(im, 0, y, w, y + 1), c, a)
    wear(im, box(im, 0, STEP + .5, w, BAR + 9), 512, BAR, 43, .7, 3, off=True)
    cut(im, box(im, 0, STEP, w, BAR))
    return im


def start(hover):
    w = 58 + 60 + 24
    im = face(w, 0, 51, 1.16 if hover else 1)
    wear(im, box(im, 0, .5, w, BAR + 9), w, BAR, 53, .7, 3, off=True)
    seam(im, w - 1.5, 1, BAR)
    for y in (8, BAR - 8):
        bolt(im, 8, y)
        bolt(im, w - 10, y)
    sign(im, 32, BAR / 2 + 1, 30)
    return im


def space(state):
    """A workspace: a screen in a raised plate. Side by side, the plates
    join up, so nothing on them may change from left to right."""
    w = 30
    im = plate(w, BAR, ((0, HIGH), (BAR, LOW)), 0)
    paint(im, box(im, 0, 0, w, .5), DARK, .9)
    paint(im, box(im, 0, .5, w, 1.5), LIGHT, .36)
    now = state.startswith("current")
    color = (56, 62, 46) if now else (35, 39, 30)
    if state.endswith("hover"):
        color = [v + 14 for v in color]
    m = box(im, 3, 10, w - 3, BAR - 9, 3)
    paint(im, ImageChops.subtract(shift(m, 0, 2), m), LIGHT, .25)
    paint(im, box(im, 2.5, 9.5, w - 2.5, BAR - 8.5, 3.5), DARK, .8)
    paint(im, m, color)
    if now:
        paint(im, m.filter(ImageFilter.GaussianBlur(3)), LIME, .18)
        paint(im, m, color)
        paint(im, ring(m, 3), LIME)
    else:
        paint(im, ImageChops.subtract(m, shift(m, 0, 2)), (0, 0, 0), .35)
    return im


def tray(hover):
    """An icon's piece of the long dark window; the pieces join up."""
    w = 24
    im = Image.new("RGBA", (w * S, BAR * S))
    y0, y1 = STEP + 11, BAR - 10
    paint(im, box(im, 0, y1, w, y1 + 1), LIGHT, .25)
    paint(im, box(im, 0, y0 - .5, w, y1), DARK, 1)
    paint(im, box(im, 0, y0, w, y1), (45, 51, 36) if hover else (27, 31, 23))
    paint(im, box(im, 0, y0, w, y0 + 1.5), (0, 0, 0), .35)
    return im


def clock(hover):
    """Its plate starts with the step up from the bar's own height."""
    w = 26 + 60 + 20
    im = face(w, 0, 61, 1.16 if hover else 1)
    wear(im, box(im, 0, .5, w, BAR + 9), w, BAR, 63, .7, 3, off=True)
    low = mask(im, lambda d, k: d.polygon([(x * k, y * k) for x, y in (
        (0, STEP), (6, STEP), (6 + STEP + 1, 0), (w, 0), (w, BAR), (0, BAR))], fill=255))
    edge = ImageChops.subtract(low, shift(low, 0, 3))
    left = box(im, 0, 0, 12, BAR)
    paint(im, ImageChops.multiply(edge, left), LIGHT, .36)
    cut(im, low)
    seam(im, 1, STEP + 1, BAR)
    for y in (8, BAR - 8):
        bolt(im, 15 if y == 8 else 9, y)
        bolt(im, w - 8, y)
    return im


def wallpaper():
    """Near black with a little green, lighter in the middle."""
    y, x = np.mgrid[-1:1:1080j, -1:1:1920j]
    fall = np.exp(-(x * x * 1.1 + (y + .1) ** 2 * 1.5))[..., None]
    a = np.full((1080, 1920, 4), 255.0)
    n = np.random.default_rng(3).normal(size=(1080, 1920, 1))
    a[..., :3] = np.array((10, 14, 9)) + np.array((6, 7, 5)) * fall + n * .6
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
    save(panel(180, 300, True), "menu")
    save(panel(190, 120, False), "popup")
    save(heading(), "menu-title")
    save(nameplate(), "start-title")
    save(tile(24, 24, 3, LIME, edge=False), "selected")
    save(tile(40, 28, 3, LIME, gap=(7, 0), edge=False), "menu-selected")
    save(tile(24, 24, 3, (12, 15, 11), LINE), "input")
    save(tile(24, 18, 3, (35, 39, 30), LINE), "cell")
    save(tile(24, 18, 3, (56, 62, 46), LIME, 1.5), "cell-current")
    save(bar(), "bar")
    for hover in (False, True):
        end = "-hover" if hover else ""
        save(start(hover), "bar-start" + end)
        save(clock(hover), "bar-clock" + end)
        save(tray(hover), "bar-tray" + end)
        save(space("normal" + end), "bar-space" + end)
        save(space("current" + end), "bar-space-current" + end)
    for name, color, line in (
            ("task", TILE, LINE),
            ("task-hover", (84, 92, 71), (126, 134, 106)),
            ("task-focused", LIME, None),
            ("task-focused-hover", (156, 217, 62), None)):
        im = Image.new("RGBA", (30 * S, BAR * S))      # 3 clear at each side
        im.paste(tile(30, BAR - STEP, 4, color, line, .5, (3, 11)), (0, STEP * S))
        save(im, "bar-" + name)
    wallpaper()


if __name__ == "__main__":
    main()
