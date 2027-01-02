#!/usr/bin/env python3
"""Orbital theme art for VisiWM. Needs Pillow and numpy; the lettering needs
Bahnschrift, which comes with Windows.

The console of a corporate space station: smooth blue-gray slate with a thin
light rim, a bright beveled notch in the middle of the top edge, a sunk strip
of small lettering, and emerald for whatever is chosen. The emblem and the
paint come from ../steelparts.py. All art is 2x (ImageScale = "2"). Sizes here
are logical pixels and must match theme.conf.

  frame-*.png     The titlebar's slate, the lettered strip and the rim.
  dialog-*.png    The same without lettering, so a dialog can be small.
  max-*.png       Square: the titlebar and the strip.
  drop-*.png      Sides and foot only, for drop-down apps.
  title-*.png     The notch, on clear. Fill "Grow" makes it longer in a wide
                  window; its ends keep their shape. Tabs behind are darker.
  menu.png        A sunk panel in slate, with a notch that grows too.
  popup.png       The same without the notch.
  menu-title.png  The emblem and a lettered strip, over the panel's top.
  start-title.png The emblem on a plate, inside the start menu's panel.
  bar*.png        The systembar.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from steelparts import *  # noqa: E402,F403
from steelparts import _glyph  # noqa: E402

FACE, TOP = 29, 50                     # the titlebar; with the strip under it
SIDE, FOOT = 6, 13                     # the other borders
RIM = 7                                # the foot's slate; the panel ends above it
LEFT, RIGHT, MID = 200, 64, 64         # frame slices, and what tiles between
ROUND, LOWROUND = 10, 7
LOW = 16                               # the frame's bottom slice
BAR = 36
NOTCH, SMALL = 100, 56                 # at their shortest: windows, panels

LIGHT = (214, 224, 234)
STRIP = (35, 42, 50)
PANEL = (35, 40, 47)
VIEW = (16, 19, 26)                    # the terminal's Background
WINDOW = (34, 40, 47)                  # the GTK theme's or_window
LETTER = (142, 151, 160)
LINE = (70, 78, 87)
TILE = (45, 52, 60)
GREEN = (5, 164, 108)
AMBER = (236, 164, 58)
RED = (207, 72, 76)
BONE = (222, 227, 232)
DARK = (12, 16, 21)


def save(im, name):
    im.save(os.path.join(HERE, name + ".png"), optimize=True)


def slate(w, h, stops, ribs=False):
    """Smooth slate. stops: (y, color) from top to bottom. ribs: the faint
    upright lines in the titlebar, 4 px apart."""
    y = (np.arange(round(h * S)) + .5) / S
    a = np.full((round(h * S), round(w * S), 4), 255.0)
    for c in range(3):
        a[..., c] = np.interp(y, [s[0] for s in stops],
                              [s[1][c] for s in stops])[:, None]
    if ribs:
        x = np.arange(round(w * S))
        a[..., :3] *= (1 + .014 * np.cos(x * math.pi / 4))[None, :, None]
    return to_image(a)


def ring(m, n=1):
    """The outermost n raw pixels of a mask."""
    a = np.pad(np.asarray(m), n)
    inner = Image.fromarray(a).filter(ImageFilter.MinFilter(2 * n + 1))
    return ImageChops.subtract(m, inner.crop((n, n, n + m.width, n + m.height)))


def outline(im, w, h):
    """The window's shape: rounder at the top than at the foot."""
    m = box(im, 0, 0, w, h, ROUND)
    m.paste(box(im, 0, 0, w, h, LOWROUND).crop((0, im.height // 2, *im.size)),
            (0, im.height // 2))
    return m


def rim(im, m, color=LIGHT):
    """The light line round the outside, strongest along the top."""
    paint(im, ring(m, 2), color, .16)
    paint(im, ImageChops.subtract(m, shift(m, 0, 1)), color, .34)
    cut(im, m)


def letters(im, x, y, t, color=LETTER, anchor="lm", size=10):
    layer = Image.new("RGBA", im.size, tuple(color) + (0,))
    ImageDraw.Draw(layer).text((x * S, y * S), t, fill=tuple(color) + (255,),
                               font=ImageFont.truetype("bahnschrift.ttf", size * S),
                               anchor=anchor)
    im.alpha_composite(layer)


def sunken(im, x0, y0, x1, y1, r, color):
    """A panel let into the slate: a dark line round it, light below that."""
    wide = box(im, x0 - 1, y0 - 1, x1 + 1, y1 + 1, r + 1)
    paint(im, ImageChops.subtract(shift(wide, 0, 1), wide), LIGHT, .2)
    paint(im, wide, DARK, .85)
    paint(im, box(im, x0, y0, x1, y1, r), color)


def notch(im, x0, x1, tint=LIGHT, bright=1.0, high=5.5, lean=6):
    """The beveled bar in the top edge. It is even in the middle, where Fill
    "Grow" makes it longer, and dims towards its ends."""
    def shape(grow):
        return mask(im, lambda d, k: d.polygon(
            [(x * k, y * k) for x, y in (
                (x0 - grow * 1.4, -1), (x1 + grow * 1.4, -1), (x1 + grow * 1.4, 0),
                (x1 - lean + grow * .5, high + grow), (x0 + lean - grow * .5, high + grow),
                (x0 - grow * 1.4, 0))], fill=255))
    paint(im, shift(shape(1), 0, 1), LIGHT, .16)
    paint(im, shape(1), DARK, .9)
    x = np.arange(im.width) / S
    end = np.clip(np.minimum(x - x0, x1 - x) / ((x1 - x0) / 2 - 2), 0, 1)
    glow = .52 + .24 * np.sin(end * math.pi / 2)
    y = np.clip(np.arange(im.height) / S / high, 0, 1)
    a = np.full((im.height, im.width, 4), 255.0)
    a[..., :3] = (np.array(tint, float) * bright
                  * (glow[None, :] * (1.06 - .3 * y[:, None]))[..., None])
    m = shape(0)
    cover(im, m, to_image(a))
    paint(im, ImageChops.multiply(m, box(im, 0, 0, im.width / S, .5)),
          (255, 255, 255), .22 * bright)


# ---- Frames ---------------------------------------------------------------

DIM = {"focused": 1, "unfocused": .74, "attention": 1}


def body(w, h):
    """Slate from the titlebar down, with the strip."""
    im = slate(w, h, ((0, (57, 64, 72)), (FACE, (66, 73, 82)),
                      (TOP, (52, 60, 67)), (h, (39, 46, 52))))
    im.paste(slate(w, FACE, ((0, (57, 64, 72)), (FACE, (66, 73, 82))), True), (0, 0))
    return im


def strip(im, x0, x1, y1, r, words):
    sunken(im, x0, FACE + 1, x1, y1, r, STRIP)
    paint(im, box(im, x0, TOP - 1.5, x1, TOP - 1), LIGHT, .1)
    paint(im, box(im, x0, TOP - 1, x1, TOP), DARK, .8)
    if words:
        letters(im, 17, 40, "ORBITAL CORPORATE // VWM-ORB-01")
        letters(im, im.width / S - 17, 40, "SYS-ORB", anchor="rm")


def frame(state, words=True, foot=VIEW):
    w = LEFT + MID + RIGHT if words else 16 + MID + 16
    h = TOP + 40 + LOW
    im = body(w, h)
    # The panel goes on under the app and shows below it, so that its lower
    # corners are as round as its upper ones. Down there it has the app's own
    # color, so that the two look like one: no line, no lighter stripe.
    strip(im, SIDE, w - SIDE, h - RIM, 5, words)
    m = outline(im, w, h)
    rim(im, m, AMBER if state == "attention" else LIGHT)
    if state == "attention":
        paint(im, ring(m, 2), AMBER, .8)
    if DIM[state] != 1:
        shade(im, DIM[state])
    # After the shading: the app stays the same when its window is behind.
    paint(im, ImageChops.multiply(box(im, SIDE, FACE + 1, w - SIDE, h - RIM, 5),
                                  box(im, 0, h - FOOT, w, h)), foot)
    a = np.asarray(im).copy()
    a[TOP * S:(h - FOOT) * S, SIDE * S:(w - SIDE) * S] = 0
    return Image.fromarray(a, "RGBA")


def drop(state):
    im = frame(state, False)
    return im.crop((0, (TOP + 4) * S, im.width, im.height))


def maximized(state):
    w = LEFT + MID + RIGHT
    im = body(w, TOP + 4)
    strip(im, -4, w + 4, TOP + 12, 0, True)
    paint(im, box(im, 0, 0, w, .5 if state != "attention" else 1),
          AMBER if state == "attention" else LIGHT, .4 if state != "attention" else 1)
    if DIM[state] != 1:
        shade(im, DIM[state])
    a = np.asarray(im).copy()
    a[TOP * S:] = 0
    return Image.fromarray(a, "RGBA")


def title(state):
    """The notch, with clear ends to stretch."""
    im = Image.new("RGBA", ((NOTCH + 16) * S, FACE * S))
    notch(im, 8, 8 + NOTCH, AMBER if state == "attention" else LIGHT,
          {"focused": 1, "unfocused": .55, "attention": 1.25}[state])
    return im


def key(kind, state):
    """The glyph alone; the pointer gives it a face."""
    n = 18
    im = Image.new("RGBA", (n * S, n * S))
    hot = RED if kind == "close" else GREEN
    if state in ("hover", "pressed"):
        m = box(im, 0, 0, n, n, 4)
        paint(im, m, hot if state == "hover" else [round(v * .72) for v in hot])
        paint(im, ImageChops.subtract(m, shift(m, 0, 1)), LIGHT, .3)
    ink = {"normal": (205, 211, 217), "unfocused": (126, 134, 142)}.get(
        state, (255, 255, 255))
    c = n / 2
    if kind == "min":                       # it sits low, as in the mock-up
        g = box(im, c - 4, c + 2.5, c + 4, c + 3.5)
    elif kind == "max":
        g = ImageChops.subtract(box(im, c - 4, c - 4, c + 4, c + 4, 1),
                                box(im, c - 3, c - 3, c + 3, c + 3))
    else:
        g = mask(im, lambda d, k: _glyph(d, k, c, kind, 1.1))
    paint(im, g, ink)
    return im


# ---- Panels ---------------------------------------------------------------

def panel(w, h, notched):
    im = slate(w, h, ((0, (57, 64, 72)), (16, (54, 62, 70)), (h, (43, 50, 57))))
    sunken(im, 7, 8, w - 7, h - 7, 5, PANEL)
    rim(im, box(im, 0, 0, w, h, ROUND))
    if notched:
        notch(im, (w - SMALL) / 2, (w + SMALL) / 2, high=5)
    return im


def etch(im, x, y, size, color=(176, 185, 194)):
    m = emblem(im, x, y, size)
    paint(im, shift(m, 0, 2), (0, 0, 0), .5)
    paint(im, m, color)


def logo(im, x, y, wide):
    """The VisiWM logo, worn lettering and all, in the cool gray of the slate."""
    a = Image.open(os.path.join(HERE, "source", "visiwm-logo.png")).convert("RGBA")
    a = a.crop(a.getchannel("A").getbbox()).convert("RGBa")
    a = a.resize((wide * S, round(wide * S * a.height / a.width)), Image.LANCZOS)
    a = a.convert("RGBA")
    gray = a.convert("L")
    a = Image.merge("RGBA", [gray.point(lambda v, k=k: min(255, round(v * k)))
                             for k in (.95, .98, 1.01)] + [a.getchannel("A")])
    top = Image.new("RGBA", im.size)
    top.paste(a, (round(x * S), round(y * S - a.height / 2)))
    im.alpha_composite(top)


def heading():
    """The slate over the top of a menu's panel, with the logo on it, then its
    lettered strip. All in the middle: Fill "Center" draws it once, and its
    ends fill the rest."""
    w, h = 10 + 100 + 10, 58
    im = slate(w, h, ((0, (56, 64, 72)), (h, (54, 62, 70))))
    sunken(im, 1, 32, w - 1, h + 20, 5, PANEL)
    m = ImageChops.multiply(box(im, 1, 32, w - 1, h + 20, 5), box(im, 0, 0, w, 51))
    paint(im, m, STRIP)
    paint(im, box(im, 1, 51, w - 1, 52), DARK, .8)
    paint(im, box(im, 1, 52, w - 1, 52.5), LIGHT, .1)
    letters(im, w / 2, 42, "ORBITAL CORPORATE", anchor="mm")
    logo(im, (w - 88) / 2, 15, 88)
    return im


def nameplate():
    w, h = 54 + 40 + 16, 46
    im = slate(w, h, ((0, (66, 73, 82)), (h, (52, 59, 67))))
    etch(im, 28, 23.5, 32)
    m = box(im, 0, 0, w, h, 5)
    rim(im, m)
    return im


def tile(w, h, r, color, line=None, wide=.5, slope=0.0, gap=(0, 0)):
    """A flat box that stretches: chosen rows, cells, entries, buttons. gap:
    clear space at its sides, and above and below."""
    im = Image.new("RGBA", (w * S, h * S))
    m = box(im, gap[0], gap[1], w - gap[0], h - gap[1], r)
    cover(im, m, slate(w, h, ((0, [v * (1 + slope) for v in color]),
                              (h, [v * (1 - slope) for v in color]))))
    if line:
        paint(im, ring(m, round(wide * S)), line)
    return im


# ---- The systembar --------------------------------------------------------

def bar():
    im = slate(64, BAR, ((0, (37, 42, 48)), (BAR, (29, 34, 40))))
    paint(im, box(im, 0, 0, 64, 1), LIGHT, .16)
    paint(im, box(im, 0, 1, 64, 1.5), LIGHT, .07)
    return im


def start(hover):
    h = 24
    im = tile(28 + 20 + 10, h, 4, (58, 66, 75) if hover else TILE,
              (112, 122, 132) if hover else LINE, slope=.05)
    paint(im, emblem(im, 16, h / 2 + .5, 15), (255, 255, 255) if hover else BONE)
    return im


def wallpaper():
    """Near black with a little blue, lighter in the middle."""
    y, x = np.mgrid[-1:1:1080j, -1:1:1920j]
    fall = np.exp(-(x * x * 1.1 + (y + .1) ** 2 * 1.5))[..., None]
    a = np.full((1080, 1920, 4), 255.0)
    noise = np.random.default_rng(3).normal(size=(1080, 1920, 1))
    a[..., :3] = np.array((6, 8, 11)) + np.array((6, 7, 8)) * fall + noise * .5
    to_image(a).convert("RGB").save(os.path.join(HERE, "wallpaper.jpg"),
                                    quality=93, optimize=True)


def main():
    for state in DIM:
        save(frame(state), "frame-" + state)
        save(frame(state, False, WINDOW), "dialog-" + state)
        save(drop(state), "drop-" + state)
        save(maximized(state), "max-" + state)
        save(title(state), "title-" + state)
    for kind in ("min", "max", "restore", "close"):
        for state in ("normal", "hover", "pressed", "unfocused"):
            if (kind, state) == ("restore", "unfocused"):
                continue              # the format has no key for it
            save(key(kind, state),
                 f"{kind if kind != 'max' else 'maximize'}-{state}")
    save(panel(32 + SMALL + 16, 80, True), "menu")
    save(panel(64, 64, False), "popup")
    save(heading(), "menu-title")
    save(nameplate(), "start-title")
    save(tile(24, 24, 4, GREEN, slope=.03), "selected")
    save(tile(40, 28, 4, GREEN, slope=.03, gap=(8, 1)), "menu-selected")
    save(tile(24, 24, 4, (16, 19, 26), LINE), "input")
    save(tile(24, 18, 3, TILE, LINE), "cell")
    save(tile(24, 18, 3, (53, 61, 70), (178, 186, 194), 1), "cell-current")
    save(bar(), "bar")
    for hover in (False, True):
        save(start(hover), "bar-start" + ("-hover" if hover else ""))
    for name, color, line, wide in (
            ("tile", TILE, LINE, .5),
            ("tile-hover", (58, 66, 75), (112, 122, 132), .5),
            ("space-current", (53, 61, 70), (160, 169, 178), 1),
            ("space-current-hover", (66, 75, 85), (205, 212, 219), 1),
            ("task-focused", GREEN, None, 0),
            ("task-focused-hover", (12, 184, 123), None, 0)):
        save(tile(24, 24, 4, color, line, wide, .04), "bar-" + name)
    wallpaper()


if __name__ == "__main__":
    main()
