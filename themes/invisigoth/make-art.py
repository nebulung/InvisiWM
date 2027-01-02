#!/usr/bin/env python3
"""Invisigoth theme art for VisiWM. Needs Pillow and numpy.

Brushed silver titlebars over smoked black glass, with fine ruler marks like a
hi-fi faceplate's and one ice-blue light. The shapes come from
../steelparts.py. All art is 2x (ImageScale = "2"). Sizes here are logical
pixels and must match theme.conf.

  frame-*.png     A round-cornered silver titlebar over thin dark sides. Its
                  right corner holds the light, a ruler and room for buttons.
                  Behind, it is dark metal; attention turns the light amber.
  dialog-*.png    The same with room for only a close button.
  max-*.png       Square, and only a titlebar.
  drop-*.png      Sides and bottom only, for drop-down apps.
  title*.png      Laid over the titlebar for each tab: a line at its end.
                  Tabs behind are dark metal.
  menu.png        Smoked glass with a silver edge and a ruler along its foot;
                  popup.png is the same without the ruler.
  bar*.png        The systembar: black glass under a silver line. The start
                  button's name is painted, as the bar has one font.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from steelparts import *  # noqa: E402,F403
from steelparts import _glyph  # noqa: E402

TOP, SIDE, BOTTOM = 38, 3, 8
ROUND = 8                              # the corners; no more than BOTTOM
LEFT, FOOT, HEAD = 42, 20, 48          # frame slice left, bottom and top
KEYS, KEY = 174, 42                    # room for ruler and buttons, for close
TW, TH = 256, 32                       # what tiles in a frame
PITCH = 4                              # ruler marks; 8 of them must divide TW / 2
BAR = 48

SILVER = (178, 173, 166)
GRAPHITE = (58, 56, 53)
LINE = (168, 162, 153)
GLASS = (22, 21, 20)
CREAM = (232, 222, 200)
INK = (24, 23, 22)
BLUE = (112, 200, 244)
AMBER = (245, 170, 66)


class Brushed(Steel):
    """Metal brushed from side to side: long streaks that tile."""

    def __init__(self, w, h, tone, grain):
        n = np.random.default_rng(11).normal(size=(h * S, w * S))
        fy = np.fft.fftfreq(h * S)[:, None]
        fx = np.fft.fftfreq(w * S)[None]
        keep = np.exp(-(fx / .008) ** 2 - (fy / .4) ** 2)
        n = np.fft.ifft2(np.fft.fft2(n) * keep).real
        n -= n.mean(1, keepdims=True) * .5
        self.a = np.array(tone, float) * (1 + n / n.std() * grain)[..., None]


FACES = {"focused": Brushed(TW, 64, SILVER, 0.019),
         "unfocused": Brushed(TW, 64, GRAPHITE, 0.03)}
FACES["attention"] = FACES["unfocused"]


def save(im, name):
    im.save(os.path.join(HERE, name + ".png"), optimize=True)


def disc(im, x, y, r):
    return mask(im, lambda d, k: d.ellipse(
        [(x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k], fill=255))


def light(im, x, y, color, r=2.4, glow=5, seat=False):
    """A small lamp and its glow. seat: in a dark ring, to show on silver."""
    if glow:
        paint(im, disc(im, x, y, r + 1.6).filter(
            ImageFilter.GaussianBlur(glow)), color, 0.95)
    if seat:
        paint(im, disc(im, x, y, r + 1.1), (30, 44, 52), .8)
    paint(im, disc(im, x, y, r), color)
    paint(im, disc(im, x - r * .15, y - r * .15, r * .5), (235, 250, 255), .8)


def ruler(im, x0, x1, y, color, alpha, tall=(2, 3.4, 5.4), way=0, fade=0):
    """Marks every PITCH, longer at every 4th and 8th. way: 0 centered on y,
    1 hanging down from it, -1 standing on it. fade: over how much of each end
    they grow faint."""
    x, i = x0 + PITCH / 2, 0
    while x < x1 - .1:
        n = tall[2] if i % 8 == 4 else tall[1] if i % 4 == 0 else tall[0]
        a, b = {0: (y - n, y + n), 1: (y, y + 2 * n), -1: (y - 2 * n, y)}[way]
        k = min(1, (x - x0 + 2) / fade, (x1 - x + 2) / fade) if fade else 1
        paint(im, box(im, x - .5, a, x + .5, b), color, alpha * k)
        x, i = x + PITCH, i + 1


def crest(im, cx, cy, h, color, split=(0, 0, 0)):
    """The mark: a slim gothic frame round two lancets, h tall."""
    v = h / 2
    half = [(0, -1), (.045, -.84), (.16, -.72), (.3, -.7), (.44, -.8),
            (.41, -.6), (.33, -.46), (.33, -.2), (.45, 0)]
    half += [(x, -y) for x, y in half[-2::-1]]
    ring = half + [(-x, y) for x, y in half[::-1]]

    def frame(d, k):
        d.line([((cx + x * v) * k, (cy + y * v) * k) for x, y in ring],
               fill=255, width=max(1, round(max(.8, h * .04) * k)), joint="curve")
    paint(im, mask(im, frame), color)

    def lancets(d, k):
        for s in (-1, 1):
            d.polygon([((cx + s * x * v) * k, (cy + y * v) * k) for x, y in (
                (.035, -.58), (.175, -.4), (.175, .4), (.035, .58))], fill=255)
    paint(im, mask(im, lancets), color)
    for s in (-1, 1):                     # a fine line down each
        x = cx + s * v * .115
        paint(im, box(im, x - .2, cy - v * .34, x + .2, cy + v * .34), split, .45)
    for s in (-1, 1):                     # a bead at each point
        paint(im, disc(im, cx, cy + s * v * .97, v * .06), color)


def ring(m, n=3):
    """The line just inside a mask's edge, the picture's own edge included."""
    big = Image.new("L", (m.width + 2 * n, m.height + 2 * n), 0)
    big.paste(m, (n, n))
    inner = big.filter(ImageFilter.MinFilter(n)).crop(
        (n, n, n + m.width, n + m.height))
    return ImageChops.subtract(m, inner)


# ---- Frames ---------------------------------------------------------------

def face(state, w, x0=0):
    return FACES[state].plate(w, TOP, x0=x0, slope=0.2)


def frame(state, kind="frame"):
    left = FOOT if kind == "drop" else LEFT
    right = {"dialog": KEY, "drop": FOOT}.get(kind, KEYS)
    head = {"max": TOP, "drop": 0}.get(kind, HEAD)
    w = left + TW + right
    h = head + (4 if kind == "max" else TH + FOOT)
    bright = state == "focused"
    lamp = {"focused": BLUE, "attention": AMBER}.get(state)
    im = Image.new("RGBA", (w * S, h * S), (27, 26, 25, 255))

    if head:
        im.paste(face(state, w, -left), (0, 0))
        paint(im, box(im, 0, 0, w, 1), (255, 252, 244) if bright else LINE,
              .5 if bright else .35)
        paint(im, box(im, 0, TOP - 1, w, TOP), (10, 10, 9), .8)
        mark = INK if bright else (150, 144, 134)
        # A small worn square stands where an icon would.
        x, y = 15, 12.5
        paint(im, ImageChops.subtract(box(im, x, y, x + 14, y + 14, 3.4),
                                      box(im, x + 2.6, y + 2.6, x + 11.4,
                                          y + 11.4, 1)), mark, .9)
        for a, b in ((4.6, -.4), (8.4, 13.4)):
            paint(im, box(im, x + a, y + b, x + a + 1, y + b + 1),
                  SILVER if bright else GRAPHITE)
            paint(im, box(im, x + b, y + a, x + b + 1, y + a + 1),
                  SILVER if bright else GRAPHITE)
        if kind != "dialog":
            x = w - KEYS
            ruler(im, x + 20, x + 80, 19.5, AMBER if state == "attention" else mark,
                  .62 if bright else .5, fade=14)
            if lamp:
                light(im, x + 9, 19.5, lamp, seat=bright)
            else:
                paint(im, disc(im, x + 9, 19.5, 2.2), (24, 23, 22), .8)
                paint(im, disc(im, x + 9, 19.5, 1.2), (96, 92, 86))

    if kind == "max":
        cut(im, box(im, 0, 0, w, TOP))
        return im
    m = box(im, 0, 0 if head else -20, w, h, ROUND)
    edge = ring(m)
    if not head:
        a = np.asarray(edge).copy()
        a[:12] = a[12]                     # the sides run on past the top
        edge = Image.fromarray(a)
    side = box(im, 0, TOP if head else 0, w, h)
    paint(im, ImageChops.multiply(edge, side), LINE, .9 if bright else .42)
    if head:
        paint(im, ImageChops.subtract(edge, side),
              (236, 231, 221) if bright else LINE, .5)
    if state == "attention":
        paint(im, edge, AMBER, .85)
    cut(im, m)
    a = np.asarray(im).copy()
    a[(TOP if head else 0) * S:(h - BOTTOM) * S, SIDE * S:(w - SIDE) * S] = 0
    return Image.fromarray(a, "RGBA")


def title(state):
    """One tab's part of the titlebar, clear but for its end; behind, a plate
    the same as an unfocused window's, so it doesn't show on one."""
    im = Image.new("RGBA", (48 * S, TOP * S))
    if state == "unfocused":
        a = np.asarray(face(state, TW)).astype(float)
        a[:] = a.mean(1, keepdims=True)
        full = to_image(a).crop((0, 0) + im.size)
        cover(im, box(im, 0, 1, 48, TOP - 1), full)
    paint(im, box(im, 46.5, 10, 47, 29), (0, 0, 0), .55)
    paint(im, box(im, 47, 10, 47.5, 29), (255, 255, 255), .22)
    return im


def key(kind, state):
    """A bare mark; under the pointer it gets a black glass key."""
    im = Image.new("RGBA", (22 * S, 22 * S))
    ink = {"normal": INK, "unfocused": (170, 163, 151), "hover": (240, 248, 252),
           "pressed": BLUE}[state]
    if state in ("hover", "pressed"):
        m = box(im, 0, 0, 22, 22, 5)
        paint(im, m, (30, 29, 28) if state == "hover" else (14, 14, 13))
        paint(im, ring(m), (224, 112, 92) if kind == "close" else BLUE, .75)
        if kind == "close":
            ink = (255, 176, 158) if state == "hover" else (224, 112, 92)
    paint(im, mask(im, lambda d, k: _glyph(d, k, 11, kind, 1.35)), ink)
    return im


# ---- Glass ----------------------------------------------------------------

def glass(im, m, tone, alpha, glow=0.0):
    """Smoked glass where the mask is, lighter near its edges by glow."""
    paint(im, m, tone, alpha)
    if glow:
        wide = Image.new("L", (im.width + 80, im.height + 80), 0)
        wide.paste(m, (40, 40))
        soft = wide.filter(ImageFilter.GaussianBlur(9)).crop(
            (40, 40, 40 + im.width, 40 + im.height))
        paint(im, ImageChops.multiply(ImageChops.invert(soft), m),
              (196, 188, 176), glow)


def panel(corner, foot, marks):
    w, h = corner * 2 + 128, corner + TH + foot
    im = Image.new("RGBA", (w * S, h * S))
    m = box(im, 0, 0, w, h, 9)
    glass(im, m, GLASS, .86, .3)
    if marks:
        ruler(im, corner, w - corner, h - 1.5, LINE, .5, tall=(1, 1.6, 2.6), way=-1)
        light(im, w - 13, h - 5, BLUE, 1.7, 4)
    paint(im, ring(m), LINE, .8)
    paint(im, ImageChops.multiply(ring(m), box(im, 0, 0, w, 6)),
          (250, 246, 238), .4)
    return im


def heading():
    """A silver plate, like a titlebar, with the logo in the middle of its top
    edge: Fill "Center" draws it once, and its ends fill the rest."""
    w, h = 10 + 100 + 10, 34
    im = Image.new("RGBA", (w * S, h * S))
    plate = even(Brushed(128, 64, SILVER, .019).plate(w, h, slope=.2))
    m = box(im, 0, 0, w, h, 5)
    cover(im, m, plate)
    paint(im, ring(m), (250, 246, 238), .3)
    cut(im, m)
    logo(im, 16.5, ink=INK)
    return im


def tile(w, h, r, color, alpha=1.0, line=None, edge=.8, slope=0.0, x0=0, y0=0):
    """A small panel that stretches: rows picked out, cells, entries, slots."""
    im = Image.new("RGBA", (w * S, h * S))
    m = box(im, x0, y0, w - x0, h - y0, r)
    ys = np.clip((np.arange(h * S) / S - y0) / (h - 2 * y0), 0, 1)
    a = np.full((h * S, w * S, 4), 255.0 * alpha)
    a[..., :3] = np.array(color, float) * (1 + slope * (.5 - ys))[:, None, None]
    cover(im, m, to_image(a))
    if line:
        paint(im, ring(m), line, edge)
    return im


# ---- The systembar --------------------------------------------------------

def bar():
    w = 16 + 128 + 16
    im = Image.new("RGBA", (w * S, BAR * S))
    glass(im, box(im, 0, 0, w, BAR), (13, 13, 12), .9)
    paint(im, box(im, 0, 0, w, 1), (178, 171, 160), .85)
    paint(im, box(im, 0, 1, w, 1.5), (0, 0, 0), .5)
    ruler(im, 16, w - 16, BAR - .5, LINE, .2, tall=(1, 1.5, 2.2), way=-1)
    return im


def start(hover):
    """The start button: the mark, the name in a serif, and the light."""
    w = 156
    im = Image.new("RGBA", (w * S, BAR * S))
    tone = (255, 248, 230) if hover else CREAM
    if hover:
        paint(im, box(im, 4, 6, w - 4, BAR - 6, 6), (220, 210, 190), .1)
    crest(im, 24, 23.5, 34, tone if hover else (196, 188, 174))
    font = None
    for name in ("NotoSerif-Regular.ttf", "DejaVuSerif.ttf"):
        try:
            font = ImageFont.truetype(name, 19 * S * SS)
            break
        except OSError:
            pass
    if not font:
        sys.exit("The start button needs Noto Serif or DejaVu Serif")
    text = mask(im, lambda d, k: d.text((42 * k, 30 * k), "visiwm",
                                        font=font, fill=255, anchor="ls"))
    paint(im, text, tone)
    light(im, w - 17, 25, BLUE, 2.2, 6 if hover else 4)
    return im


def workspace(current, hover):
    """A number between two fine lines; the current one hangs from a silver
    slide on the bar's line, with the light behind it."""
    w = 40
    im = Image.new("RGBA", (w * S, BAR * S))
    if current:
        lit = Image.new("L", im.size, 0)
        lit.paste(box(im, 7, 0, w - 7, 3), (0, 0))
        paint(im, lit.filter(ImageFilter.GaussianBlur(7)), BLUE, .95)
        paint(im, box(im, 1, 0, w - 1, 3), (228, 223, 213))
        paint(im, box(im, 6, 4.5, w - 6, 5.5), (228, 223, 213), .75)
        paint(im, box(im, 1, 0, 6, 3), BLUE)
    if hover:
        paint(im, box(im, 3, 9, w - 3, BAR - 9, 5), (220, 210, 190), .13)
    paint(im, box(im, w - .5, 15, w, BAR - 15), LINE, .6)
    return im


def clock(hover):
    w = 48
    im = Image.new("RGBA", (w * S, BAR * S))
    if hover:
        paint(im, box(im, 6, 8, w - 4, BAR - 8, 5), (220, 210, 190), .13)
    m = box(im, 2, 12, 3, BAR - 12)
    paint(im, m.filter(ImageFilter.GaussianBlur(4)), BLUE, 1)
    paint(im, m, (206, 226, 234))
    return im


# ---- The wallpaper --------------------------------------------------------

def wallpaper():
    """A record deck and a speaker in faint lines on black, 1920 x 1080."""
    W, H, Q = 1920, 1080, 2
    y, x = np.mgrid[-1:1:1080j, -1:1:1920j]
    rng = np.random.default_rng(5)
    n = rng.normal(size=(H, W))
    fy, fx = np.fft.fftfreq(H)[:, None], np.fft.fftfreq(W)[None]
    cloud = np.fft.ifft2(np.fft.fft2(n) * np.exp(-(fx ** 2 + fy ** 2) / .00006)).real
    a = np.full((H, W, 4), 255.0)
    a[..., :3] = np.array((20, 19, 18)) * (
        np.clip(1.05 - .45 * (x * x + y * y), .3, 1.1) *
        (1 + .1 * cloud / cloud.std()))[..., None] + n[..., None] * .8
    im = to_image(a)
    tone = (190, 180, 162)

    def draw(alpha, get, blur=0):
        m = Image.new("L", (W * Q, H * Q), 0)
        get(ImageDraw.Draw(m))
        m = m.resize((W, H), Image.BOX)
        if blur:
            m = m.filter(ImageFilter.GaussianBlur(blur))
        paint(im, m, tone, alpha)

    def oval(d, cx, cy, rx, ry, wide=1.0, a0=0, a1=360):
        d.arc([(cx - rx) * Q, (cy - ry) * Q, (cx + rx) * Q, (cy + ry) * Q],
              a0, a1, fill=255, width=round(wide * Q))

    def line(d, *p, wide=1.0):
        d.line([(u * Q, v * Q) for u, v in p], fill=255, width=round(wide * Q),
               joint="curve")

    # A dial behind it all.
    cx, cy = 960, 470

    def dial(d):
        for r in (400, 392, 300):
            oval(d, cx, cy, r, r)
        for i in range(360):
            t = math.radians(i)
            n = 22 if i % 30 == 0 else 13 if i % 10 == 0 else 6
            line(d, (cx + 392 * math.cos(t), cy + 392 * math.sin(t)),
                 (cx + (392 - n) * math.cos(t), cy + (392 - n) * math.sin(t)))
        line(d, (cx - 440, cy), (cx + 440, cy))
        line(d, (cx, cy - 440), (cx, cy + 440))
    draw(.1, dial)

    # The speaker, on the left.
    def speaker(d):
        d.rounded_rectangle([96 * Q, 110 * Q, 372 * Q, 800 * Q], 14 * Q,
                            outline=255, width=Q)
        d.rounded_rectangle([108 * Q, 122 * Q, 360 * Q, 788 * Q], 8 * Q,
                            outline=255, width=Q)
        for r in (52, 44, 20, 8):
            oval(d, 234, 226, r, r)
        for r in (112, 104, 94, 60, 30):
            oval(d, 234, 440, r, r)
        for r in (86, 78, 40, 14):
            oval(d, 234, 668, r, r)
        for u, v in ((120, 134), (348, 134), (120, 776), (348, 776)):
            oval(d, u, v, 4, 4)
    draw(.12, speaker)

    # The deck, along the bottom: its plate, the record, the arm.
    cx, cy = 800, 960

    def deck(d):
        line(d, (300, 1080), (420, 880), (1500, 880), (1640, 1080))
        line(d, (420, 880), (424, 872), (1496, 872), (1500, 880))
        for r in (430, 424, 416):
            oval(d, cx, cy, r, r * .235)
        oval(d, cx, cy + 12, 430, 101, 1, 0, 180)
        for r in (140, 134, 40):
            oval(d, cx, cy, r, r * .235)
        line(d, (cx, cy - 26), (cx, cy), wide=5)
        for u, v, r in ((1340, 1010, 34), (1430, 1010, 34), (1520, 1040, 26)):
            oval(d, u, v, r, r * .5)
            oval(d, u, v - 16, r * .8, r * .38)
            line(d, (u - r * .8, v - 16), (u - r, v))
            line(d, (u + r * .8, v - 16), (u + r, v))
    draw(.2, deck)

    def grooves(d):
        for r in range(150, 412, 5):
            oval(d, cx, cy, r, r * .235, .6)
    draw(.09, grooves)

    def sheen(d):                          # light across the record
        for a0 in (205, 25):
            d.pieslice([(cx - 414) * Q, (cy - 97) * Q, (cx + 414) * Q,
                        (cy + 97) * Q], a0, a0 + 26, fill=255)
    draw(.07, sheen, 9)

    def arm(d):
        oval(d, 1290, 912, 54, 20)
        oval(d, 1290, 904, 34, 13)
        line(d, (1296, 894), (1180, 906), (1040, 944), (1012, 966), wide=5)
        line(d, (1022, 954), (990, 978), wide=12)
        line(d, (1300, 894), (1350, 888), wide=14)
    draw(.3, arm)
    paint(im, disc(im, 1430 / S, 994 / S, 1.6).filter(
        ImageFilter.GaussianBlur(3)), BLUE, .9)
    im.convert("RGB").save(os.path.join(HERE, "wallpaper.jpg"), quality=93,
                           optimize=True)


def main():
    for state in FACES:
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
    save(panel(20, 20, True), "menu")
    save(panel(20, 20, False), "popup")
    save(heading(), "menu-title")
    save(tile(24, 24, 4, (92, 87, 80), .96, (206, 199, 187), .75, .5), "selected")
    save(tile(24, 24, 5, (12, 12, 11), .75, LINE, .5), "input")
    save(tile(24, 18, 3, (12, 12, 11), .7, LINE, .4), "cell")
    save(tile(24, 18, 3, (44, 74, 90), 1, BLUE, 1), "cell-current")
    save(bar(), "bar")
    for hover in (False, True):
        end = "-hover" if hover else ""
        save(start(hover), "bar-start" + end)
        save(clock(hover), "bar-clock" + end)
        save(workspace(False, hover), "bar-space" + end)
        save(workspace(True, hover), "bar-space-lit" + end)
    at = dict(x0=1, y0=9)
    save(tile(36, BAR, 6, (30, 29, 27), .55, LINE, .3, **at), "bar-task")
    save(tile(36, BAR, 6, (66, 63, 58), .8, LINE, .6, .3, **at), "bar-task-hover")
    save(tile(36, BAR, 6, (92, 87, 80), .96, (206, 199, 187), .8, .5, **at),
         "bar-task-focused")
    save(tile(36, BAR, 5, (220, 210, 190), .13, **at), "bar-tray-hover")
    wallpaper()


if __name__ == "__main__":
    main()
