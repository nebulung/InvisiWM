#!/usr/bin/env python3
"""Hi-Fi theme art for VisiWM. Needs Pillow and numpy.

The front of a 1970s amplifier: brushed gunmetal, strips of brushed aluminium
held by slotted screws, a dial scale and a pilot lamp. Nothing is
photographed. The emblem and the paint come from ../steelparts.py. All art is
2x (ImageScale = "2"). Sizes here are logical pixels and must match
theme.conf.

  frame-*.png     A dark titlebar, an aluminium strip with a screw at each
                  end, a dial scale, and an aluminium foot. The lamp at the
                  scale's left is lit in the focused window; attention makes
                  it amber.
  max-*.png       Square: the titlebar and the strip, without the scale.
  drop-*.png      Sides and foot only, for drop-down apps.
  title-*.png     Laid over the titlebar for each tab: tabs behind are darker.
  menu.png        A sunk panel in gunmetal, with an aluminium foot.
  popup.png       The same without the foot.
  menu-title.png  The emblem, engraved in a plate. It covers the top of the
                  menu's panel.
  start-title.png The same as a plate inside the start menu's panel.
  bar*.png        The systembar, with the strip along its top.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageChops, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from steelparts import *  # noqa: E402,F403
from steelparts import _glyph  # noqa: E402

TW, TH = 360, 60                       # what tiles in a frame
FACE, STRIP, DIAL = 26, 15, 13         # the titlebar and what is under it
SIDE, TOP, FOOT = 10, 58, 25           # the borders
LEFT, RIGHT, HEAD, BASE = 40, 78, 66, 33      # frame slices
ROUND = 7
BAR, BARTOP = 60, 17
BARLEFT, BARRIGHT = 40, 250

ALU = (182, 183, 182)
GUN = (53, 54, 56)
FACEGREY = (38, 39, 41)
PANEL = (27, 30, 32)
DARK = (17, 19, 21)
LINE = (78, 80, 83)
LIGHT = (232, 232, 226)
CYAN = (38, 177, 206)
AMBER = (240, 165, 60)
RED = (200, 66, 52)
BONE = (232, 226, 208)
INK = (10, 22, 27)


class Brushed(Steel):
    """Metal brushed from side to side. Tiles."""

    def __init__(self, tone, depth, seed=5):
        rng = np.random.default_rng(seed)
        fy = np.fft.fftfreq(TH * S)[:, None]
        fx = np.fft.fftfreq(TW * S)[None]

        def streaks(length):
            n = np.fft.fft2(rng.normal(size=(TH * S, TW * S)))
            n = np.fft.ifft2(n * np.exp(-(fx * length) ** 2
                                        - (fy / .38) ** 2)).real
            return n / n.std()
        # Mostly whole lines, so a tile cut short leaves no seam.
        lines = np.repeat(rng.normal(size=(TH * S, 1)), TW * S, 1)
        n = lines * .75 + streaks(60) * .28 + streaks(20) * .22
        self.a = np.array(tone, float) * (1 + n * depth)[..., None]


METAL = Brushed(ALU, .045)
GUNMETAL = Brushed(GUN, .05, 6)


def save(im, name):
    im.save(os.path.join(HERE, name + ".png"), optimize=True)


def dot(im, x, y, r):
    return mask(im, lambda d, k: d.ellipse(
        [(x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k], fill=255))


def ring(m, n=1):
    """The outermost n raw pixels of a mask."""
    a = np.pad(np.asarray(m), n)
    inner = Image.fromarray(a).filter(ImageFilter.MinFilter(2 * n + 1))
    return ImageChops.subtract(m, inner.crop((n, n, n + m.width, n + m.height)))


def screw(im, x, y, turn, r=4):
    """A slotted screw in the aluminium."""
    paint(im, dot(im, x, y + .3, r + .7), (0, 0, 0), .5)
    paint(im, dot(im, x, y, r), (112, 113, 113))
    paint(im, dot(im, x - .3, y - .4, r - .8), (168, 169, 168))
    paint(im, dot(im, x + .2, y + .3, r - 1.3), (146, 147, 146))
    t = math.radians(turn)
    a, b = math.cos(t) * (r - .5), math.sin(t) * (r - .5)
    paint(im, mask(im, lambda d, k: d.line(
        [((x - a) * k, (y - b) * k), ((x + a) * k, (y + b) * k)], fill=255,
        width=round(1.2 * k))), (34, 35, 36))


def hole(im, x, y, r=2.9):
    paint(im, dot(im, x, y + .6, r + .3), LIGHT, .22)
    paint(im, dot(im, x, y, r), (13, 14, 15))


def lamp(im, x, y, lit):
    hole(im, x, y, 3.2)
    if lit:
        paint(im, dot(im, x, y, 4.5).filter(ImageFilter.GaussianBlur(5)), lit, .8)
        paint(im, dot(im, x, y, 2.5), lit)
        paint(im, dot(im, x - .5, y - .7, 1), (255, 255, 255), .7)


def strip(im, y0, y1, x_at):
    """Aluminium from side to side, lit from above."""
    h = y1 - y0
    p = METAL.plate(im.width / S, h, x0=-x_at, y0=7, slope=.3)
    im.paste(p, (0, round(y0 * S)))
    w = im.width / S
    paint(im, box(im, 0, y0, w, y0 + .5), (255, 255, 255), .55)
    paint(im, box(im, 0, y1 - 1, w, y1), (0, 0, 0), .35)
    paint(im, box(im, 0, y1, w, y1 + 3).filter(ImageFilter.GaussianBlur(2)),
          (0, 0, 0), .45)
    paint(im, box(im, 0, y0 - .5, w, y0), (0, 0, 0), .7)


def scale(im, x0, x1, y, origin):
    """The dial's ticks, 5 px apart, hanging from y."""
    def ticks(d, k):
        x = origin - math.floor((origin - x0) / 5) * 5
        while x < x1:
            n = round((x - origin) / 5) % 6
            d.rectangle([x * k, y * k, (x + 1) * k - 1,
                         (y + (6.5 if n == 0 else 4)) * k - 1], fill=255)
            x += 5
    t = mask(im, ticks)
    paint(im, shift(t, 1, 1), LIGHT, .22)
    paint(im, t, (14, 15, 16), .9)


def sunken(im, x0, y0, x1, y1, r, colour):
    """A dark panel let into the metal, drawn within its own edges."""
    m = box(im, x0, y0, x1, y1, r)
    paint(im, m, colour)
    paint(im, ring(m, 2), (12, 13, 14))
    paint(im, ImageChops.subtract(m, shift(m, 0, -1)), LIGHT, .3)
    soft = shift(m, 0, 5).filter(ImageFilter.GaussianBlur(3))
    paint(im, ImageChops.multiply(ImageChops.invert(soft), m), (0, 0, 0), .4)
    return m


def edge(im, m):
    """A thin dark outline with light just inside its top."""
    paint(im, ring(m, 1), (8, 9, 10), .9)
    top = ImageChops.subtract(shift(m, 0, 1), shift(m, 0, 2))
    paint(im, ImageChops.multiply(top, m), LIGHT, .28)


# ---- Frames ---------------------------------------------------------------

STATES = {"focused": CYAN, "unfocused": None, "attention": AMBER}


def face(im, w, h):
    """The titlebar's dark face."""
    a = np.full((h * S, w * S, 4), 255.0)
    a[..., :3] = np.array(FACEGREY, float) * (
        1.14 - .28 * np.linspace(0, 1, h * S))[:, None, None]
    im.paste(to_image(a), (0, 0))


def frame(state):
    w, h = LEFT + TW + RIGHT, HEAD + TH + BASE
    lit = STATES[state]
    im = GUNMETAL.plate(w, h, x0=-LEFT, y0=-HEAD, slope=0)
    face(im, w, FACE)
    y = FACE + STRIP
    paint(im, box(im, 0, y, w, y + DIAL), (0, 0, 0), .14)
    paint(im, box(im, 0, y + DIAL - .5, w, y + DIAL), (0, 0, 0), .55)
    paint(im, box(im, 0, y + DIAL, w, y + DIAL + .5), LIGHT, .16)
    strip(im, FACE, y, LEFT)
    strip(im, h - 17, h, LEFT)
    for x, turns in ((10, (-38, 28)), (w - 10, (52, -30))):
        screw(im, x, FACE + STRIP / 2, turns[0])
        screw(im, x, h - 8.5, turns[1])
    lamp(im, 23, y + DIAL / 2, lit)
    scale(im, 32, w - RIGHT, y + 3.5, LEFT)
    for i in range(4):
        hole(im, w - 21 - i * 12, y + DIAL / 2)
        if state == "attention":
            lamp(im, w - 21 - i * 12, y + DIAL / 2, lit)
    app = box(im, SIDE, TOP, w - SIDE, h - FOOT)
    paint(im, ImageChops.subtract(app.filter(ImageFilter.MaxFilter(5)), app),
          (12, 13, 14))
    wide = box(im, SIDE - 1, TOP - 1, w - SIDE + 1, h - FOOT + 1.5)
    paint(im, ImageChops.subtract(wide, box(im, 0, 0, w, h - FOOT + 1)),
          LIGHT, .25)
    if state == "unfocused":
        shade(im, .68)
    out = box(im, 0, 0, w, h, ROUND)
    edge(im, out)
    cut(im, out)
    a = np.asarray(im).copy()
    a[TOP * S:(h - FOOT) * S, SIDE * S:(w - SIDE) * S] = 0
    return Image.fromarray(a, "RGBA")


def drop(state):
    """The frame from below its top corners."""
    im = frame(state)
    return im.crop((0, HEAD * S, im.width, im.height))


def maximised(state):
    w, h = LEFT + TW + RIGHT, FACE + STRIP
    im = Image.new("RGBA", (w * S, (h + 4) * S))
    face(im, w, FACE)
    strip(im, FACE, h, LEFT)
    screw(im, 10, FACE + STRIP / 2, -38)
    screw(im, w - 10, FACE + STRIP / 2, 52)
    lit = STATES[state]
    paint(im, box(im, 0, 0, w, 1), lit or LIGHT, 1 if state == "attention"
          else .16)
    if state == "unfocused":
        shade(im, .68)
    a = np.asarray(im).copy()
    a[h * S:] = 0
    return Image.fromarray(a, "RGBA")


def title(state):
    """One tab's part of the titlebar: clear in front, darker behind."""
    im = Image.new("RGBA", (24 * S, 22 * S))
    if state == "unfocused":
        paint(im, box(im, 2, 0, 22, 22, 4), (0, 0, 0), .13)
    return im


def key(kind, state):
    """The glyph alone; the pointer gives it a face."""
    size = 20
    im = Image.new("RGBA", (size * S, size * S))
    hot = RED if kind == "close" else CYAN
    ink = {"normal": BONE, "unfocused": (134, 136, 138)}.get(
        state, (255, 246, 238) if kind == "close" else INK)
    if state in ("hover", "pressed"):
        m = box(im, 0, 0, size, size, 4)
        paint(im, m, hot if state == "hover" else [round(v * .72) for v in hot])
        paint(im, ImageChops.subtract(m, shift(m, 0, 1)), LIGHT, .4)
    paint(im, mask(im, lambda d, k: _glyph(d, k, size / 2, kind, 1.4)), ink)
    return im


# ---- Panels ---------------------------------------------------------------

def menu():
    w, h = 24 + TW + 24, 20 + TH + 36
    im = GUNMETAL.plate(w, h, x0=-24, y0=-20, slope=0)
    sunken(im, 8, 8, w - 8, h - 25, 6, PANEL)
    strip(im, h - 17, h, 24)
    screw(im, 10, h - 8.5, -30)
    screw(im, w - 10, h - 8.5, 35)
    out = box(im, 0, 0, w, h, ROUND)
    edge(im, out)
    cut(im, out)
    return im


def popup():
    w, h = 16 + TW + 16, 16 + TH + 16
    im = GUNMETAL.plate(w, h, x0=-16, y0=-16, slope=0)
    sunken(im, 6, 6, w - 6, h - 6, 5, PANEL)
    out = box(im, 0, 0, w, h, ROUND)
    edge(im, out)
    cut(im, out)
    return im


def engrave(im, x, y, size):
    m = emblem(im, x, y, size)
    paint(im, shift(m, 0, 2), LIGHT, .3)
    paint(im, m, (17, 18, 20))
    paint(im, ImageChops.subtract(m, shift(m, 0, 2)), (0, 0, 0), .8)


def heading():
    """The plate over the top of a menu's panel, and the panel's new top."""
    w, h = 58 + TW + 16, 58
    im = GUNMETAL.plate(w, h + 20, x0=-42, y0=48, slope=0)
    sunken(im, 0, 53, w, h + 20, 6, PANEL)
    im = im.crop((0, 0, w * S, h * S))
    paint(im, box(im, 0, 0, w, 46, 4), (0, 0, 0), .16)
    engrave(im, 30, 23, 38)
    return im


def nameplate():
    """The start menu's header: a raised plate inside the panel."""
    w, h = 54 + TW + 16, 46
    im = GUNMETAL.plate(w, h, x0=-54, slope=.2, light=1.1)
    engrave(im, 28, 23.5, 34)
    m = box(im, 0, 0, w, h, 5)
    edge(im, m)
    cut(im, m)
    return im


def tile(w, h, r, colour, line=None, wide=.5, slope=0.0, light=0.0, gap=(0, 0)):
    """A flat box that stretches: chosen rows, cells, entries, buttons. gap:
    clear space at its sides, and above and below."""
    im = Image.new("RGBA", (w * S, h * S))
    m = box(im, gap[0], gap[1], w - gap[0], h - gap[1], r)
    a = np.full((h * S, w * S, 4), 255.0)
    a[..., :3] = np.array(colour, float) * (
        1 + slope * (0.5 - np.linspace(0, 1, h * S)))[:, None, None]
    cover(im, m, to_image(a))
    if line:
        paint(im, ring(m, round(wide * S)), line)
    if light:
        paint(im, ImageChops.subtract(m, shift(m, 0, 1)), LIGHT, light)
    return im


# ---- The systembar --------------------------------------------------------

def bar():
    w = BARLEFT + TW + BARRIGHT
    im = GUNMETAL.plate(w, BAR, x0=-BARLEFT, slope=.1)
    paint(im, box(im, 0, 0, w, 2), (22, 23, 25))
    paint(im, box(im, 0, 0, w, .5), LIGHT, .25)
    strip(im, 2, BARTOP, BARLEFT)
    y = (2 + BARTOP) / 2
    screw(im, 10, y, -38)
    screw(im, w - 10, y, 40)
    hole(im, w - 232, y, 3.2)
    scale(im, w - 222, w - 20, 5.5, w - 220)
    return im


def start(hover):
    h = 32
    im = tile(38 + 20 + 12, h, 5, (47, 50, 53) if hover else (31, 33, 35),
              CYAN if hover else LINE, 1 if hover else .5, .16)
    paint(im, emblem(im, 21, h / 2 + .5, 20), (255, 252, 240) if hover else BONE)
    return im


def wallpaper():
    """Near black, a little lighter in the middle."""
    y, x = np.mgrid[-1:1:1080j, -1:1:1920j]
    fall = np.exp(-(x * x * 1.1 + (y + .1) ** 2 * 1.5))[..., None]
    a = np.full((1080, 1920, 4), 255.0)
    noise = np.random.default_rng(3).normal(size=(1080, 1920, 1))
    a[..., :3] = np.array((8, 9, 10)) + np.array((10, 11, 13)) * fall + noise * .6
    to_image(a).convert("RGB").save(os.path.join(HERE, "wallpaper.jpg"),
                                    quality=93, optimize=True)


def main():
    for state in STATES:
        save(frame(state), "frame-" + state)
        save(drop(state), "drop-" + state)
        save(maximised(state), "max-" + state)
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
    save(nameplate(), "start-title")
    save(tile(24, 24, 4, CYAN, slope=.1, light=.4), "selected")
    save(tile(32, 28, 4, CYAN, slope=.1, light=.4, gap=(5, 3)), "menu-selected")
    save(tile(24, 24, 4, DARK, LINE), "input")
    save(tile(24, 18, 3, (45, 47, 50), LINE), "cell")
    save(tile(24, 18, 3, (24, 48, 55), CYAN, 1), "cell-current")
    save(bar(), "bar")
    for hover in (False, True):
        save(start(hover), "bar-start" + ("-hover" if hover else ""))
    for name, colour, line, wide in (
            ("tile", (31, 33, 35), LINE, .5),
            ("tile-hover", (47, 50, 53), (128, 131, 134), .5),
            ("space", (36, 38, 40), (20, 21, 22), .5),
            ("space-current", (27, 42, 48), CYAN, 1),
            ("space-current-hover", (32, 60, 69), (112, 214, 235), 1)):
        save(tile(24, 24, 5, colour, line, wide, .16), "bar-" + name)
    save(tile(24, 24, 5, CYAN, slope=.1, light=.4), "bar-task-focused")
    save(tile(24, 24, 5, (80, 203, 228), slope=.1, light=.4),
         "bar-task-focused-hover")
    wallpaper()


if __name__ == "__main__":
    main()
