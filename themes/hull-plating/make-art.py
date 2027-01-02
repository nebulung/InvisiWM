#!/usr/bin/env python3
"""Hull Plating theme art for VisiWM. Needs Pillow and numpy.

Worn gray steel, riveted together, with dark panels let into it. The steel is
source/steel.png, the same plate as Nostromo's; the parts come from
../steelparts.py. All art is 2x (ImageScale = "2"). Sizes here are logical
pixels and must match theme.conf.

  frame-*.png     The knot on the left, then steel that tiles, then two plates
                  at the right that never stretch: slanted slots, and the
                  buttons. Attention lights the slots amber.
  dialog-*.png    The same with only a small plate for the close button.
  max-*.png       The same, square, and only a titlebar.
  drop-*.png      Sides and bottom only, for drop-down apps.
  title*.png      Laid over the titlebar for each tab: a seam and rivets at
                  its end. Tabs behind are darker.
  menu.png        A steel rim round a dark panel, vents low in its sides.
  menu-title.png  A plate with the logo; also the start menu's.
  bar*.png        The systembar: steel, with slots and plates in it.
"""
import os
import sys
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from steelparts import *  # noqa: E402,F403

TOP, SIDE, BOTTOM = 40, 6, 9
LEFT, FOOT = 46, 26                    # frame slice left and bottom
VENT, KEYS, KEY = 92, 92, 42           # plates: the slots, buttons, one button
TW, TH = 256, 160                      # what tiles in a frame
BAR = 48
ROUND = 6

PANEL = (22, 26, 30)
AMBER = (240, 160, 52)
TEAL = (58, 142, 160)
GREEN = (34, 74, 47)
RED = (152, 46, 40)
BLUE = (38, 108, 128)
GREY = (92, 93, 89)

STEEL = Steel(os.path.join(HERE, "source", "steel.png"), TW, TH, (73, 74, 71),
              color=0.36, contrast=0.55)
# The same, repeating sooner, for the small parts.
SMALL = Steel(os.path.join(HERE, "source", "steel.png"), TW // 2, TH,
              (73, 74, 71), color=0.36, contrast=0.55)
ENAMEL = Steel(os.path.join(HERE, "source", "steel.png"), TW // 2, TH, GREEN,
               color=0.25, contrast=0.35)


def save(im, name):
    im.save(os.path.join(HERE, name + ".png"), optimize=True)


# ---- Frames ---------------------------------------------------------------

STATES = {"focused": 1.0, "unfocused": 0.7, "attention": 1.0}


def frame(state, kind="frame"):
    right = {"frame": VENT + KEYS, "max": VENT + KEYS, "dialog": KEY,
             "drop": FOOT}[kind]
    top = 0 if kind == "drop" else TOP
    w = (FOOT if kind == "drop" else LEFT) + TW + right
    h = top + (4 if kind == "max" else TH + FOOT)
    im = STEEL.plate(w, h, x0=-LEFT, y0=-top, slope=0)
    lit = AMBER if state == "attention" else None

    if kind != "max":                     # the app's hole
        hole = box(im, SIDE, top - 2 if top else -8, w - SIDE, h - BOTTOM, 1)
        paint(im, hole.filter(ImageFilter.GaussianBlur(2)), (0, 0, 0), 0.5)
        if lit:
            glow = ImageChops.subtract(hole.filter(ImageFilter.MaxFilter(5)), hole)
            paint(im, glow, AMBER, 0.75)
        # Heavier brackets at the feet.
        for x0, x1 in ((0, FOOT), (w - FOOT, w)):
            foot = box(im, x0, h - FOOT, x1, h)
            paint(im, ImageChops.subtract(foot, hole), (150, 150, 140), 0.16)
            # Inside the corner, or it would repeat with the strip.
            edge = x1 - 1 if x0 == 0 else x0 + 1
            seam(im, edge, h - BOTTOM, h)
        for y0, x in ((h - FOOT, 0), (h - FOOT, w - SIDE)):
            paint(im, box(im, x, y0, x + SIDE, y0 + 1), (0, 0, 0), 0.7)

    if top:
        bar = box(im, 0, 0, w, top)
        cover(im, bar, Image.new("RGBA", im.size, (0, 0, 0, 0)))
        fresh = STEEL.plate(w, top, x0=-LEFT, y0=52)
        im.paste(fresh, (0, 0))
        paint(im, box(im, 0, top - 2.5, w, top - 1.5), (232, 232, 220), 0.12)
        paint(im, box(im, 0, top - 1.5, w, top), (0, 0, 0), 0.75)
        x = w - right
        if kind in ("frame", "max"):
            seam(im, x + 1, 1, top - 1.5)
            slots(im, x + 12, 12, x + VENT - 12, 28, lit)
            for a in (6, VENT - 6):
                rivet(im, x + a, 6.5)
                rivet(im, x + a, 32.5)
            x += VENT
        seam(im, x + 1, 1, top - 1.5)
        keys = w - x
        if keys > 60:                     # a little vent over the buttons
            v = box(im, x + 24, 1, w - 24, 6, 2)
            sunk(im, v, (34, 35, 34), depth=2)
            slots(im, x + 26, 2, w - 26, 5, lit, pitch=3, wide=1.4, r=0)
        rivet(im, x + 6, 32.5)
        rivet(im, w - 6.5, 6.5)
        rivet(im, w - 6.5, 32.5)
        rivet(im, 6.5, 6.5)
        rivet(im, 6.5, 32.5)
        knot(im, 25, 19, 25, AMBER if lit else (172, 173, 166))

    if kind != "max":
        for x in (5.4, w - 5.4):
            rivet(im, x, h - 5.2, 1.9)
        if kind == "drop":
            m = box(im, 0, -20, w, h, ROUND)
        else:
            m = box(im, 0, 0, w, h, ROUND)
        raised(im, m)
        cut(im, m)
        a = np.asarray(im).copy()
        a[top * S:(h - BOTTOM) * S, SIDE * S:(w - SIDE) * S] = 0
        im = Image.fromarray(a, "RGBA")
    else:
        paint(im, box(im, 0, 0, w, 1), (232, 232, 220), 0.3)
        a = np.asarray(im).copy()
        a[top * S:] = 0
        im = Image.fromarray(a, "RGBA")
    shade(im, STATES[state])
    return im


def title(state):
    """One tab's part of the titlebar, clear but for its end."""
    im = Image.new("RGBA", (48 * S, TOP * S))
    if state == "unfocused":
        paint(im, box(im, 0, 1, 48, TOP - 1.5), (0, 0, 0), 0.26)
        a = np.asarray(im).astype(float)          # fades in, beside the knot
        a[..., 3] *= np.clip(np.arange(48 * S) / (14 * S), 0, 1)
        im = to_image(a)
    seam(im, 47, 1, TOP - 1.5)
    k = 41
    rivet(im, k, 6.5)
    rivet(im, k, 32.5)
    if state == "unfocused":
        shade(im, 0.7)
    return im


# ---- Panels ---------------------------------------------------------------

def panel(w, h, rim, vents=False):
    """A steel rim round a dark panel."""
    im = SMALL.plate(w, h, slope=0)
    out = box(im, 0, 0, w, h, ROUND)
    sunk(im, box(im, rim, rim, w - rim, h - rim, 4), PANEL, depth=4)
    if vents:
        for x in (1.8, w - rim + 1.4):
            slots(im, x, h - 42, x + rim - 3.2, h - 14, pitch=4, wide=2, r=1)
    raised(im, out)
    for x in (rim / 2 + .6, w - rim / 2 - .6):
        for y in (rim / 2 + .6, h - rim / 2 - .6):
            rivet(im, x, y, 1.6)
    cut(im, out)
    return im


def heading():
    """The logo on a plate, in the middle of the top edge: Fill "Center" draws
    it once, and its ends fill the rest."""
    w, h = 12 + 100 + 12, 36
    im = even(SMALL.plate(w, h, x0=70, y0=20, light=1.12))
    m = box(im, 0, 0, w, h, 2)
    raised(im, m, light=0.22)
    for x, y in ((5, 5), (5, h - 5.5), (w - 5, 5), (w - 5, h - 5.5)):
        rivet(im, x, y, 1.7)
    cut(im, m)
    logo(im, 17.5, color=(222, 223, 214))
    return im


def tile(w, h, r, color, edge=None, glow=0.0, y0=0, y1=None):
    """A flat panel that stretches: rows picked out, cells, entries."""
    im = Image.new("RGBA", (w * S, h * S))
    y1 = h if y1 is None else y1
    m = box(im, 0, y0, w, y1, r)
    if edge:
        paint(im, m, edge)
        inner = box(im, 1, y0 + 1, w - 1, y1 - 1, max(r - 1, 0))
        paint(im, inner, color)
        if glow:
            soft = ImageChops.invert(inner.filter(ImageFilter.GaussianBlur(5)))
            paint(im, ImageChops.multiply(soft, inner), edge, glow)
    else:
        paint(im, m, color)
    return im


# ---- The systembar --------------------------------------------------------

def bar():
    w = 24 + TW + 24
    im = STEEL.plate(w, BAR, x0=-24, y0=90)
    paint(im, box(im, 0, 0, w, 1), (0, 0, 0), 0.8)
    paint(im, box(im, 0, 1, w, 2), (232, 232, 220), 0.34)
    paint(im, box(im, 0, BAR - 1.5, w, BAR), (0, 0, 0), 0.55)
    return im


def start(hover):
    w = LEFT + 4 + TW // 2 + 24
    im = SMALL.plate(w, BAR, x0=30, y0=90, light=1.05)
    paint(im, box(im, 0, 0, w, 1), (0, 0, 0), 0.8)
    paint(im, box(im, 0, 1, w, 2), (232, 232, 220), 0.34)
    paint(im, box(im, 0, BAR - 1.5, w, BAR), (0, 0, 0), 0.55)
    m = cut_box(im, 5, 5, w - 9, BAR - 5, 6)
    sunk(im, m, (0, 0, 0))
    inner = cut_box(im, 6, 6, w - 10, BAR - 6, 5.6)
    cover(im, inner, ENAMEL.plate(w, BAR, light=1.45 if hover else 1.0, slope=.5))
    raised(im, inner, light=0.3, dark=0.45)
    knot(im, 28, 23, 31, (206, 207, 198) if hover else (180, 181, 174))
    seam(im, w - 2, 1, BAR - 1)
    for x in (4.5, w - 7):
        for y in (5.5, BAR - 5.5):
            rivet(im, x, y, 1.9)
    return im


SLOT0, SLOT1 = 8, BAR - 8


def slot(state):
    """A dark slot in the bar, for a workspace, an icon or the clock."""
    im = Image.new("RGBA", (36 * S, BAR * S))
    m = box(im, 1, SLOT0, 35, SLOT1, 4)
    sunk(im, m, {"plain": PANEL, "hover": (40, 47, 53), "lit": (24, 62, 74),
                 "lit-hover": (32, 82, 97)}[state])
    if state.startswith("lit"):
        ring = ImageChops.subtract(m, box(im, 2.2, SLOT0 + 1.2, 33.8, SLOT1 - 1.2, 3))
        soft = ring.filter(ImageFilter.GaussianBlur(5))
        paint(im, ImageChops.multiply(soft, m), TEAL, 0.9)
        paint(im, ring, (88, 178, 196))
    return im


def task(state):
    """A window's button: a small riveted plate. The focused one is lit."""
    w = 12 + 128 + 12
    im = Image.new("RGBA", (w * S, BAR * S))
    m = box(im, 1, SLOT0, w - 1, SLOT1, 3)
    paint(im, shift(m, 0, 2).filter(ImageFilter.GaussianBlur(3)), (0, 0, 0), 0.7)
    light = {"plain": .74, "hover": 1.25, "focused": 1.08}[state]
    cover(im, m, SMALL.plate(w, BAR, x0=100, y0=10, light=light))
    paint(im, ImageChops.subtract(m.filter(ImageFilter.MaxFilter(3)), m), (0, 0, 0), .7)
    raised(im, m, light=0.3 if state != "plain" else 0.2)
    if state == "focused":
        line = box(im, 9, SLOT1 - 4, w - 9, SLOT1 - 2, 1)
        paint(im, line.filter(ImageFilter.GaussianBlur(5)), TEAL, 1)
        paint(im, line, (112, 200, 216))
    for x in (5.5, w - 5.5):
        for y in (SLOT0 + 4.5, SLOT1 - 4.5):
            rivet(im, x, y, 1.4)
    return im


def wallpaper():
    """The same steel, nearly dark."""
    im = Image.open(os.path.join(HERE, "source", "steel.png")).convert("RGB")
    a = np.asarray(im.resize((1920, 1200), Image.LANCZOS).crop(
        (0, 60, 1920, 1140)).filter(ImageFilter.GaussianBlur(.8))).astype(float)
    y, x = np.mgrid[-1:1:1080j, -1:1:1920j]
    fall = np.clip(1.15 - .6 * (x * x + y * y), .25, 1)[..., None]
    gray = a.mean(2, keepdims=True)
    a = (gray * .75 + a * .25) * np.array((.17, .2, .225)) * fall
    im = Image.fromarray(np.clip(a + 3, 0, 255).astype(np.uint8))
    im.save(os.path.join(HERE, "wallpaper.jpg"), quality=88, optimize=True)


def main():
    for state in STATES:
        for kind in ("frame", "max", "dialog", "drop"):
            save(frame(state, kind), f"{kind}-{state}")
    for state in ("focused", "unfocused"):
        save(title(state), f"title-{state}")
    for kind, color in (("min", RED), ("max", GREY), ("restore", GREY),
                         ("close", BLUE)):
        for state in ("normal", "hover", "pressed", "unfocused"):
            if (kind, state) == ("restore", "unfocused"):
                continue              # the format has no key for it
            save(button(22, kind, color, state), f"{kind if kind != 'max' else 'maximize'}-{state}")
    save(panel(16 + 128 + 16, 12 + TH + 46, 8, vents=True), "menu")
    save(panel(12 + 128 + 12, 12 + TH + 12, 6), "popup")
    save(heading(), "menu-title")
    save(tile(24, 24, 3, (28, 58, 68), (62, 132, 148), 0.5), "selected")
    save(tile(24, 24, 3, (14, 17, 20), (70, 73, 72)), "input")
    save(tile(24, 18, 3, (13, 16, 19), (74, 77, 75)), "cell")
    save(tile(24, 18, 3, (28, 74, 88), (88, 178, 196), 0.6), "cell-current")
    save(bar(), "bar")
    save(start(False), "bar-start")
    save(start(True), "bar-start-hover")
    for state in ("plain", "hover", "lit", "lit-hover"):
        save(slot(state), f"bar-slot-{state}")
    for state in ("plain", "hover", "focused"):
        save(task(state), f"bar-task-{state}")
    wallpaper()


if __name__ == "__main__":
    main()
