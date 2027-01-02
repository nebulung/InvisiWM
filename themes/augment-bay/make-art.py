#!/usr/bin/env python3
"""Augment Bay theme art for VisiWM. Needs Pillow and numpy.

A pale steel rim, stepped back between its corners, round dark woven panels,
with one cyan accent. Nothing is photographed. The knot and the paint come
from ../steelparts.py. All art is 2x (ImageScale = "2"). Sizes here are
logical pixels and must match theme.conf.

  frame-*.png     The rim, a woven titlebar with a screw in each corner, and
                  an engraved scale under it. The focused window has a cyan
                  line inside its rim; attention makes it amber.
  dialog-*.png    The same with shorter corners, for one button.
  max-*.png       Square, and only a titlebar.
  drop-*.png      Sides and bottom only, for drop-down apps.
  title-*.png     Laid over the titlebar for each tab: tabs behind are darker.
  menu.png        A smaller rim round a flat panel; popup.png is smaller yet.
  menu-title.png  The logo on a plate; also the start menu's.
  bar*.png        The systembar. Its rim stands 4 px higher at both ends.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageChops, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from steelparts import *  # noqa: E402,F403
from steelparts import _glyph  # noqa: E402

TW, TH = 120, 60                       # what tiles in a frame
STEP = 3                               # how far the rim steps back
RIM, SIDE, TOP = 8, 14, 50             # to the rim's inside, and the borders
CORNER, INNER = 14, 6                  # the cuts outside and inside the rim
LEFT, RIGHT, HEAD, FOOT = 102, 118, 88, 46    # frame slices
SMALL = 66                             # a dialog's left and right slice
MAXTOP = 40
BAR, RISE = 52, 4
BAREND = 230

STEEL = (96, 108, 118)
LIGHT = (190, 206, 218)
WEAVE = (35, 41, 47)
PANEL = (27, 32, 38)
DARK = (16, 20, 24)
LINE = (62, 72, 81)
CYAN = (55, 190, 214)
AMBER = (240, 165, 60)
RED = (200, 66, 52)
BONE = (232, 226, 208)
INK = (12, 24, 30)
KNOT = (150, 162, 172)


class Smooth(Steel):
    """Plain metal with a faint grain. Tiles."""

    def __init__(self, tone, grain=0.014):
        n = np.random.default_rng(5).normal(size=(TH * S, TW * S))
        fy = np.fft.fftfreq(TH * S)[:, None]
        fx = np.fft.fftfreq(TW * S)[None]
        n = np.fft.ifft2(np.fft.fft2(n) * np.exp(
            -(fx / .08) ** 2 - (fy / .2) ** 2)).real
        self.a = np.array(tone, float) * (1 + n / n.std() * grain)[..., None]


class Weave(Smooth):
    """The same with a fine diagonal weave, 3 px from thread to thread."""

    def __init__(self, tone, depth=0.13):
        super().__init__(tone, 0.02)
        y, x = np.mgrid[:TH * S, :TW * S]
        self.a = self.a * (1 + depth * np.cos((x + y) * np.pi / 3))[..., None]


METAL = Smooth(STEEL)
CLOTH = Weave(WEAVE)


def save(im, name):
    im.save(os.path.join(HERE, name + ".png"), optimize=True)


def poly(im, *points):
    return mask(im, lambda d, k: d.polygon([(x * k, y * k) for x, y in points],
                                           fill=255))


def dot(im, x, y, r):
    return mask(im, lambda d, k: d.ellipse(
        [(x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k], fill=255))


def ring(m, n=1):
    """The outermost n raw pixels of a mask."""
    a = np.pad(np.asarray(m), n)
    inner = Image.fromarray(a).filter(ImageFilter.MinFilter(2 * n + 1))
    return ImageChops.subtract(m, inner.crop((n, n, n + m.width, n + m.height)))


def outline(im, w, h, x, y0, y1, c, d):
    """The rim's outside: cut corners, full width for x along the top and
    bottom and for y0 and y1 down the sides, and d less between them."""
    q = [(c, 0), (x, 0), (x + d, d), (w - x - d, d), (w - x, 0), (w - c, 0),
         (w, c), (w, y0), (w - d, y0 + d), (w - d, h - y1 - d), (w, h - y1),
         (w, h - c), (w - c, h), (w - x, h), (w - x - d, h - d), (x + d, h - d),
         (x, h), (c, h), (0, h - c), (0, h - y1), (d, h - y1 - d), (d, y0 + d),
         (0, y0), (0, c)]
    return poly(im, *q)


def screw(im, x, y):
    paint(im, dot(im, x, y + .4, 4.2), (0, 0, 0), .55)
    paint(im, dot(im, x, y, 3.5), (92, 104, 113))
    paint(im, dot(im, x, y + .4, 2.8), (52, 60, 67))
    paint(im, box(im, x - 2, y - .5, x + 2, y + .5), (18, 22, 26))


def scale(im, x0, x1, y0, y1, origin, ends=0, lit=None):
    """The engraved strip: a dark groove with fine ticks. ends: how long the
    raised tab at each end is."""
    if ends:
        s = y1 - y0
        m = poly(im, (x0 + ends, y0), (x1 - ends, y0), (x1 - ends - s, y1),
                 (x0 + ends + s, y1))
    else:
        m = box(im, x0, y0, x1, y1)
    paint(im, shift(m, 0, 1), LIGHT, .16)
    paint(im, m, (15, 18, 22))

    def ticks(d, k):
        x = origin - math.ceil((origin - x0) / 5) * 5
        while x < x1:
            long = round((x - origin) / 5) % 4 == 0
            d.rectangle([x * k, (y0 + (1.4 if long else 2.8)) * k,
                         (x + .5) * k - 1, (y1 - 1.4) * k - 1], fill=255)
            x += 5
    t = ImageChops.multiply(mask(im, ticks), m)
    paint(im, t, lit or LIGHT, .5 if lit else .3)
    if ends:
        for side in (x0 + 7, x1 - 17):
            for i in range(3):
                paint(im, box(im, side + i * 4, (y0 + y1) / 2 - .75,
                              side + i * 4 + 2, (y0 + y1) / 2 + .75, .5),
                      LIGHT, .4)


def rimmed(w, h, x, y0, y1, corner, inner, rim, step, lit, x_at=0, y_at=0):
    """A steel rim round woven cloth."""
    im = CLOTH.plate(w, h, x0=-x_at, y0=-y_at, slope=0)
    out = outline(im, w, h, x, y0, y1, corner, step)
    hole = cut_box(im, rim, rim, w - rim, h - rim, inner)
    # A soft shadow of the rim on the cloth.
    soft = ImageChops.subtract(out, hole).filter(ImageFilter.GaussianBlur(4))
    paint(im, soft, (0, 0, 0), .55)
    m = ImageChops.subtract(out, hole)
    cover(im, m, METAL.plate(w, h, x0=-x_at, y0=-y_at, slope=0))
    # Lit from above: the top of the rim is lighter, its foot darker.
    a = np.zeros((h * S, w * S), np.uint8)
    a[:round((rim + inner) * S)] = 255
    paint(im, ImageChops.multiply(m, Image.fromarray(a).filter(
        ImageFilter.GaussianBlur(6))), LIGHT, .16)
    a[:] = 0
    a[-round((rim + 2) * S):] = 255
    paint(im, ImageChops.multiply(m, Image.fromarray(a).filter(
        ImageFilter.GaussianBlur(6))), (0, 0, 0), .25)
    paint(im, ring(out), LIGHT, .5)
    paint(im, ImageChops.subtract(out, shift(out, 0, 2)), LIGHT, .35)
    near = ImageChops.subtract(hole.filter(ImageFilter.MaxFilter(5)), hole)
    paint(im, near, (12, 15, 18), .75)
    if lit:
        line = ring(hole, 2)
        paint(im, ImageChops.multiply(line.filter(ImageFilter.GaussianBlur(5)),
                                      hole), lit, .6)
        paint(im, line, lit)
    else:
        paint(im, ring(hole), LIGHT, .14)
    return im, out


# ---- Frames ---------------------------------------------------------------

STATES = {"focused": CYAN, "unfocused": None, "attention": AMBER}


def frame(state, dialog=False):
    left, right = (SMALL, SMALL) if dialog else (LEFT, RIGHT)
    w, h = left + TW + right, HEAD + TH + FOOT
    lit = STATES[state]
    im, out = rimmed(w, h, 48 if dialog else 88, HEAD - 8, FOOT - 8, CORNER,
                     INNER, RIM, STEP, lit, left, HEAD)
    scale(im, SIDE, w - SIDE, 42, 48, left, 26 if dialog else 52, lit)
    for x in (22, w - 22):
        screw(im, x, 21.5)
    app = box(im, SIDE, TOP, w - SIDE, h - SIDE)
    paint(im, ImageChops.subtract(app.filter(ImageFilter.MaxFilter(3)), app), LINE)
    if state == "unfocused":
        shade(im, .66)
    cut(im, out)
    a = np.asarray(im).copy()
    a[TOP * S:(h - SIDE) * S, SIDE * S:(w - SIDE) * S] = 0
    return Image.fromarray(a, "RGBA")


def drop(state):
    """The frame from below its top corners."""
    im = frame(state)
    return im.crop((0, HEAD * S, im.width, im.height))


def maximized(state):
    w, lit = LEFT + TW + RIGHT, STATES[state]
    im = CLOTH.plate(w, MAXTOP + 4, x0=-LEFT, slope=0)
    paint(im, box(im, 0, 0, w, 1), lit or LIGHT, 1 if lit else .3)
    scale(im, 0, w, 33, 39, LEFT, 52, lit)
    paint(im, box(im, 0, MAXTOP - .5, w, MAXTOP), LINE)
    if state == "unfocused":
        shade(im, .66)
    a = np.asarray(im).copy()
    a[MAXTOP * S:] = 0
    return Image.fromarray(a, "RGBA")


def title(state):
    """One tab's part of the titlebar: clear in front, darker behind."""
    im = Image.new("RGBA", (24 * S, 26 * S))
    if state == "unfocused":
        paint(im, box(im, 2, 0, 22, 26, 4), (0, 0, 0), .22)
    return im


def key(kind, state):
    size = 22
    im = Image.new("RGBA", (size * S, size * S))
    m = box(im, 1, 1, size - 1, size - 1, 4)
    hot = RED if kind == "close" else CYAN
    face = {"normal": (24, 29, 34), "unfocused": (24, 28, 32), "hover": hot,
            "pressed": [round(v * .72) for v in hot]}[state]
    paint(im, m, face)
    paint(im, ring(m), LIGHT, {"normal": .3, "unfocused": .14}.get(state, .45))
    ink = {"normal": BONE, "unfocused": (112, 121, 128)}.get(
        state, (255, 246, 238) if kind == "close" else INK)
    paint(im, mask(im, lambda d, k: _glyph(d, k, size / 2, kind, 1.5)), ink)
    return im


# ---- Panels ---------------------------------------------------------------

def menu():
    n = 34
    w, h = n + 60 + n, n + 60 + n
    im, out = rimmed(w, h, n - 6, n - 8, n - 8, 12, 9, 7, 3, None, n, n)
    m = box(im, 12, 12, w - 12, h - 12, 5)
    paint(im, m, PANEL)
    paint(im, ring(m, 2), LINE)
    cut(im, out)
    return im


def popup():
    w = 20 + 60 + 20
    im, out = rimmed(w, w, 1000, 1000, 1000, 9, 7, 5, 0, None, 20, 20)
    hole = cut_box(im, 5, 5, w - 5, w - 5, 7)
    paint(im, hole, PANEL)
    paint(im, ring(hole), LIGHT, .16)
    cut(im, out)
    return im


def heading():
    """The logo on a plate, in the middle of the top edge: Fill "Center" draws
    it once, and its ends fill the rest."""
    w, h = 10 + 100 + 10, 38
    im = even(CLOTH.plate(w, h, slope=.2, light=1.12))
    scale(im, 0, w, 30, 36, 10)
    cut(im, box(im, 0, 0, w, h - 2, 3))
    logo(im, 15, color=(206, 216, 224))
    return im


def tile(w, h, r, color, line=None, wide=.5, slope=0.0, light=0.0):
    """A flat box that stretches: chosen rows, cells, entries, buttons."""
    im = Image.new("RGBA", (w * S, h * S))
    m = box(im, 0, 0, w, h, r)
    a = np.full((h * S, w * S, 4), 255.0)
    a[..., :3] = np.array(color, float) * (
        1 + slope * (0.5 - np.linspace(0, 1, h * S)))[:, None, None]
    cover(im, m, to_image(a))
    if line:
        paint(im, ring(m, round(wide * S)), line)
    if light:
        paint(im, ImageChops.subtract(m, shift(m, 0, 1)), LIGHT, light)
    return im


# ---- The systembar --------------------------------------------------------

def bar():
    w = BAREND + TW + BAREND
    im = CLOTH.plate(w, BAR, x0=-BAREND, slope=0)
    e = BAREND - 8

    def under(y):
        return poly(im, (0, y), (e, y), (e + RISE, y + RISE),
                    (w - e - RISE, y + RISE), (w - e, y), (w, y), (w, BAR + 9),
                    (0, BAR + 9))
    out = under(0)
    body = box(im, 0, RISE + 3.5, w, BAR + 9)
    paint(im, box(im, 0, 0, w, RISE + 6).filter(ImageFilter.GaussianBlur(5)),
          (0, 0, 0), .5)
    rim = ImageChops.subtract(out, body)
    cover(im, rim, METAL.plate(w, BAR, x0=-BAREND, slope=0))
    paint(im, ImageChops.subtract(out, shift(out, 0, 1)), LIGHT, .75)
    paint(im, box(im, 0, RISE + 3.5, w, RISE + 4.5), (10, 13, 16), .8)
    cut(im, out)
    return im


def start(hover):
    h = BAR - 18
    im = tile(42 + 20 + 12, h, 5, (44, 53, 61) if hover else (28, 34, 40),
              CYAN if hover else LINE, 1 if hover else .5, .16)
    knot(im, 23, h / 2 - 1, 24, BONE if hover else (206, 204, 192))
    return im


def wallpaper():
    """Near black, with a cool glow."""
    y, x = np.mgrid[-1:1:1080j, -1:1:1920j]
    fall = np.exp(-(x * x * 1.1 + (y + .1) ** 2 * 1.5))[..., None]
    a = np.full((1080, 1920, 4), 255.0)
    noise = np.random.default_rng(3).normal(size=(1080, 1920, 1))
    a[..., :3] = np.array((5, 7, 9)) + np.array((9, 14, 18)) * fall + noise * .6
    to_image(a).convert("RGB").save(os.path.join(HERE, "wallpaper.jpg"), quality=93,
                           optimize=True)


def main():
    for state in STATES:
        save(frame(state), "frame-" + state)
        save(frame(state, True), "dialog-" + state)
        save(drop(state), "drop-" + state)
        save(maximized(state), "max-" + state)
    for state in ("focused", "unfocused"):
        save(title(state), "title-" + state)
    for kind in ("min", "max", "restore", "close"):
        for state in ("normal", "hover", "pressed", "unfocused"):
            if (kind, state) == ("restore", "unfocused"):
                continue              # the format has no key for it
            save(key(kind, state),
                 f"{kind if kind != 'max' else 'maximize'}-{state}")
    save(menu(), "menu")
    save(popup(), "popup")
    save(heading(), "menu-title")
    save(tile(24, 24, 4, CYAN, slope=.12, light=.5), "selected")
    save(tile(24, 24, 4, DARK, LINE), "input")
    save(tile(24, 18, 3, (38, 46, 54), LINE), "cell")
    save(tile(24, 18, 3, (24, 52, 60), CYAN, 1), "cell-current")
    save(bar(), "bar")
    for hover in (False, True):
        save(start(hover), "bar-start" + ("-hover" if hover else ""))
    for name, color, line, wide in (
            ("tile", (28, 34, 40), LINE, .5),
            ("tile-hover", (44, 53, 61), (112, 128, 140), .5),
            ("space", (38, 46, 54), (50, 59, 67), .5),
            ("space-current", (24, 46, 54), CYAN, 1),
            ("space-current-hover", (30, 66, 76), (120, 222, 240), 1)):
        save(tile(24, 24, 5, color, line, wide, .16), "bar-" + name)
    save(tile(24, 24, 5, CYAN, slope=.12, light=.5), "bar-task-focused")
    save(tile(24, 24, 5, (92, 212, 232), slope=.12, light=.5),
         "bar-task-focused-hover")
    wallpaper()


if __name__ == "__main__":
    main()
