#!/usr/bin/env python3
"""Invisigoth Noir theme art for VisiWM. Needs Pillow and numpy.

Near-black panels with a hairline edge that catches the light at the top left,
a blank strip down the left side behind a second hairline, and one violet
accent. The emblem and the masks come from ../steelparts.py. All art is 2x
(ImageScale = "2"). Sizes here are logical pixels and must match theme.conf.

  frame-*.png     The window: header, left strip, thin right side and foot.
  shaded-*.png    Rolled up: the same without the header's line.
  max-*.png       Square: only the header and its line.
  drop-*.png      Strip, side and foot, for drop-down apps.
  title-*.png     Hugs the title: a violet line under the focused one, amber
                  for attention.
  menu.png        A panel with the strip. popup.png is one without.
  menu-title.png  The logo and a hairline, for menus and the start menu.
  bar*.png        The systembar. Its buttons are as high as the bar, and their
                  pictures have clear space round the part that shows.
  wallpaper.jpg   A wet street between dark blocks, hung with cables.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from steelparts import *  # noqa: E402,F403
from steelparts import _glyph, S  # noqa: E402

STRIP, TOP, SIDE, FOOT = 26, 44, 6, 10       # the frame's borders
LEFT, HEAD, RIGHT, BASE = 80, 60, 40, 30     # its slices
ROUND = 18
HAIR = .8                                    # how wide the fine lines are
BAR = 54

BODY = (10, 10, 12)
VIOLET = (155, 135, 217)
PALE = (195, 166, 232)
AMBER = (232, 200, 138)
ROSE = (232, 138, 138)
INK = (13, 11, 22)


def new(w, h):
    return Image.new("RGBA", (round(w * S), round(h * S)))


def save(im, name):
    im.save(os.path.join(HERE, name + ".png"), optimize=True)


def grid(im):
    """Logical x and y of every pixel."""
    y, x = np.mgrid[0:im.height, 0:im.width]
    return (x + .5) / S, (y + .5) / S


def gray(im, level, tint=(1, 1, 1.05)):
    """A picture whose brightness is the array level."""
    a = np.full((im.height, im.width, 4), 255.0)
    a[..., :3] = level[..., None] * np.array(tint)
    return to_image(a)


def fade(d, reach):
    """1 at 0, falling smoothly to exactly 0 at reach."""
    t = np.clip(1 - d / reach, 0, 1)
    return t * t


def panel(w, h, r, k=1.0, strip=0, x0=0, y0=0, x1=None, y1=None, reach=50,
          top=True):
    """A black panel in a hairline edge. k is how bright the edge is. x0 to y1
    may lie outside the picture, to leave out an edge. Without its top there is
    no light at the top left either."""
    im = new(w, h)
    x1, y1 = x1 or w, y1 or h
    x, y = grid(im)
    if not top:
        y = y + 200
    whole = box(im, x0, y0, x1, y1, r)
    # The body, with a breath of light under the top edge at the left.
    near = fade(np.hypot(x, y * 1.6), 78)
    body = 10 + 3.5 * fade(y, 34) * k + 9 * near * k
    cover(im, whole, gray(im, body, (1, 1, 1.12)))
    if strip:
        inside = box(im, 0, 0, strip, h)
        paint(im, ImageChops.multiply(inside, whole), (0, 0, 0), .22)
        line = box(im, strip - HAIR, 0, strip, h)
        level = (46 + 34 * fade(y, reach)) * k
        cover(im, ImageChops.multiply(line, whole), gray(im, level))
    inner = box(im, x0 + HAIR, y0 + HAIR, x1 - HAIR, y1 - HAIR,
                max(r - HAIR, 0))
    rim = ImageChops.subtract(whole, inner)
    level = 50 + 42 * fade(y, reach) + 95 * fade(np.hypot(x, y), 44)
    level -= 6 * fade(h - y if top else h + 200 - y, 28)
    cover(im, rim, gray(im, level * k, (1, 1, 1.03)))
    return im


def hline(im, y, x0, x1, level=44, wide=HAIR):
    level = round(level)
    paint(im, box(im, x0, y, x1, y + wide), (level, level, level + 3))


def window(im, x0, y0, x1, y1):
    """Clear the part the app covers, square corners and all."""
    im.paste((0, 0, 0, 0), tuple(round(v * S) for v in (x0, y0, x1, y1)))
    return im


STATE = {"focused": 1.0, "unfocused": .62, "attention": 1.0}


def frame(state):
    w, h, k = LEFT + 8 + RIGHT, HEAD + 8 + BASE, STATE[state]
    im = panel(w, h, ROUND, k, STRIP)
    hline(im, TOP - HAIR, STRIP, w - HAIR, 46 * k)
    return window(im, STRIP, TOP, w - SIDE, h - FOOT)


def shaded(state):
    return panel(LEFT + 8 + RIGHT, TOP + FOOT, ROUND, STATE[state], STRIP)


def maximized(state):
    w, k = LEFT + 8 + RIGHT, STATE[state]
    im = panel(w, TOP + 8, 0, k, 0, -4, -4, w + 4, TOP + 20)
    hline(im, TOP - HAIR, 0, w, 60 * k)
    return window(im, 0, TOP, w, TOP + 8)


def drop(state):
    w, h = LEFT + 8 + RIGHT, 8 + BASE
    im = panel(w, h, ROUND, STATE[state], STRIP, y0=-60, top=False)
    return window(im, STRIP, 0, w - SIDE, h - FOOT)


def title(state):
    """The line sits on the header's own, 2 deep, with a glow above it."""
    w, h = 40, 32
    im = new(w, h)
    if state == "unfocused":
        return im
    color = PALE if state == "focused" else AMBER
    x, y = grid(im)
    glow = fade(h - y, 22) * .15
    a = np.zeros((im.height, im.width, 4))
    a[..., :3] = color
    a[..., 3] = 255 * glow * np.clip(np.minimum(x, w - x) / 10, 0, 1)
    im.alpha_composite(to_image(a))
    paint(im, box(im, 0, h - 2, w, h), VIOLET if state == "focused" else AMBER)
    paint(im, box(im, 0, h - 2, w, h - 1.5), (255, 255, 255), .28)
    return im


def key(kind, state):
    """A bare glyph in fine lines. A tile comes up under the pointer."""
    n, c, a = 28, 14, 5.6
    im = new(n, n)
    ink = {"normal": (190, 197, 208), "unfocused": (92, 98, 110)}.get(state)
    if ink is None:
        tone = ROSE if kind == "close" else VIOLET
        k = 1 if state == "hover" else .74
        paint(im, box(im, 2, 2, n - 2, n - 2, 3), [round(v * k) for v in tone])
        ink = INK

    def draw(d, k):
        def line(*p):
            d.line([(x * k, y * k) for x, y in p], fill=255, width=round(1.15 * k))
        if kind == "min":                    # the mock-up's slash
            line((c - a, c + a), (c + a, c - a))
        elif kind == "close":
            line((c - a, c - a), (c + a, c + a))
            line((c - a, c + a), (c + a, c - a))
        else:
            def square(x0, y0, x1, y1):
                d.rounded_rectangle([x0 * k, y0 * k, x1 * k, y1 * k], .8 * k,
                                    outline=255, width=round(1.15 * k))
            if kind == "maximize":
                square(c - a, c - a, c + a, c + a)
            else:
                square(c - a, c - a + 3, c + a - 3, c + a)
                line((c - a + 3, c - a + 3), (c - a + 3, c - a + .5),
                     (c + a - .5, c - a + .5), (c + a - .5, c + a - 3),
                     (c + a - 3, c + a - 3))
    paint(im, mask(im, draw), ink)
    return im


def menu():
    return panel(STRIP + 24 + 8 + 30, 30 + 8 + 30, 16, 1, STRIP, reach=28)


def heading():
    """The logo in the middle of the top edge, which Fill "Center" draws once,
    and a hairline."""
    w, h = 10 + 100 + 10, 38
    im = new(w, h)
    logo(im, 15, color=(208, 220, 234), strands=(PALE, PALE, PALE))
    hline(im, h - 3, 4, w - 4, 46)
    return im


def tile(w, h, r, color, line=None, gap=(0, 0), wide=.8, alpha=1.0, slope=0.0):
    """A box, in clear space gap wide."""
    im = new(w, h)
    gx, gy = gap
    m = box(im, gx, gy, w - gx, h - gy, r)
    if color:
        x, y = grid(im)
        t = 1 + slope * (.5 - np.clip((y - gy) / (h - 2 * gy), 0, 1))
        a = np.full((im.height, im.width, 4), 255.0)
        a[..., :3] = t[..., None] * np.array(color)
        a[..., 3] = 255 * alpha
        cover(im, m, to_image(a))
    if line:
        inner = box(im, gx + wide, gy + wide, w - gx - wide, h - gy - wide,
                    max(r - wide, 0))
        paint(im, ImageChops.subtract(m, inner), line)
    return im


LIT = dict(color=VIOLET, line=(178, 160, 234), slope=.12)


def bar():
    im = new(24, BAR)
    x, y = grid(im)
    im.paste(gray(im, 9 + 5 * fade(y, 26), (1, 1, 1.12)))
    hline(im, 0, 0, 24, 66)
    return im


def start(hover):
    """Emblem at the left, a divider the full height at the right."""
    w, h = 72, BAR - 1
    im = new(w, h)
    if hover:
        paint(im, box(im, 0, 0, w, h), VIOLET, .10)
    paint(im, emblem(im, 28, 26, 28), (222, 204, 248) if hover else VIOLET)
    paint(im, box(im, w - HAIR, 0, w, h), (48, 48, 52))
    return im


def task(hover):
    """The window in use: a wash of violet over the title's line."""
    w, h, gx, gy = 32, BAR - 1, 2, 9
    im = tile(w, h, 2, VIOLET, gap=(gx, gy), alpha=.2 if hover else .12)
    paint(im, box(im, gx, h - gy - 2, w - gx, h - gy), VIOLET)
    return im


# ---- The wallpaper ----------------------------------------------------------

def cloud(rng, w, h, cx, cy):
    """Smooth noise from 0 to 1 with blobs about cx by cy."""
    a = rng.random((max(2, round(h / cy)) + 1, max(2, round(w / cx)) + 1))
    im = Image.fromarray((a * 255).astype(np.uint8)).resize((w, h), Image.BICUBIC)
    return np.asarray(im) / 255.0


def wallpaper():
    W, H = 2560, 1440
    rng = np.random.default_rng(47)
    yy, xx = np.mgrid[0:H, 0:W].astype(float)
    u, v = xx / W, yy / H
    gap, floor = .57, .735                    # the street's end
    # Mist, brightest far up between the blocks.
    haze = np.exp(-((u - gap) / .085) ** 2) * (1 - .62 * np.clip(v / floor, 0, 1))
    haze += .30 * np.exp(-((u - gap) / .24) ** 2)
    lum = 122 * haze * (.62 + .6 * cloud(rng, W, H, 300, 220))
    lum *= .82 + .36 * cloud(rng, W, H, 14, 420)        # stained, run down
    foot = np.full((H, W), floor)             # the nearer, the lower they end

    # The blocks, from the far ones to the near, each darker.
    for depth in range(11):
        t = depth / 10
        for side in (-1, 1):
            edge = gap + side * (.028 + .040 * depth + rng.uniform(0, .018))
            top = rng.uniform(-.1, .2) * (1 - t) - .05
            # Balconies, ducts and broken slabs along the corner.
            jut = sum(np.repeat(rng.random(H // n + 1) ** 3, n)[:H] * k
                      for n, k in ((150, .016), (47, .010), (13, .005)))[:, None]
            inside = (u - edge) * side > -jut * (.5 + t)
            m = inside & (v > top)
            tone = 74 * (1 - t) ** 1.6 + 9
            tex = .35 + .9 * cloud(rng, W, H, 26, 300) * cloud(rng, W, H, 200, 60)
            pitch = 22 + 15 * depth
            ribs = ((xx + rng.integers(99)) % pitch < 2 + depth * .6) * .4
            foot = np.where(inside, floor + .20 * t ** 1.4, foot)
            decks = ((yy + rng.integers(99)) % (pitch * 2.1) < 3 + depth * .7) * .45
            lum = np.where(m, tone * tex * (1 - ribs) * (1 - decks)
                           + 11 * haze, lum)

    # The wet street: what stands above it, upside down and drawn out.
    row = round(floor * H)
    n = H - row
    src = np.clip(row - (np.arange(n) * 1.7).astype(int), 0, H - 1)
    mirror = lum[src]
    deep = np.linspace(0, 1, n)[:, None]
    # Wet ground in perspective: noise looked up by how far off it lies.
    far = 1 / (deep + .07)
    across, along = (u[row:] - gap) * far * 620, far * 95
    ripple = np.zeros((n, W))
    for size, k in ((9, .45), (3.4, .35), (1.3, .3)):
        g = rng.random((512, 512))
        gx, gy = across / size, along / size * 2.4
        ix, iy = np.floor(gx).astype(int), np.floor(gy).astype(int)
        fx, fy = gx - ix, gy - iy
        ripple += k * (
            (g[iy % 512, ix % 512] * (1 - fx) + g[iy % 512, (ix + 1) % 512] * fx)
            * (1 - fy)
            + (g[(iy + 1) % 512, ix % 512] * (1 - fx)
               + g[(iy + 1) % 512, (ix + 1) % 512] * fx) * fy)
    ripple = np.clip((ripple - .60) * 3.6, 0, 1.6)
    path = np.exp(-((u[row:] - gap) / (.03 + .12 * deep)) ** 2)
    street = 6 + mirror * .35 + ripple * (20 + 125 * path * (1 - .4 * deep))
    spark = rng.random((n, W)) > .9988
    street += np.asarray(Image.fromarray((spark * 255).astype(np.uint8))
                         .filter(ImageFilter.GaussianBlur(1))) * (.3 + path)
    lum[row:] = np.where(v[row:] > foot[row:], street, lum[row:] * (
        1 - .5 * deep))
    lum += 13 * np.exp(-((v - floor) / .03) ** 2) * np.exp(-((u - gap) / .16) ** 2)

    a = np.stack([lum * .97, lum * 1.0, lum * 1.0], -1)
    im = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))

    # Lights: two pale signs, thin lamps, red points, each with a halo.
    lights = Image.new("RGB", (W, H))
    d = ImageDraw.Draw(lights)
    d.polygon([(1804, 712), (1868, 708), (1870, 738), (1806, 742)], (84, 86, 82))
    for x, y, w in ((1428, 828, 28), (1392, 874, 22), (1560, 640, 16), (1250, 700, 18)):
        d.line((x, y, x + w, y + 6), (215, 205, 190), 4)
    for x, y in ((1376, 954), (1384, 1096), (2274, 732), (1330, 1020), (1502, 905)):
        d.ellipse((x - 2, y - 2, x + 2, y + 2), (225, 74, 74))
    im = ImageChops.add(im, lights.filter(ImageFilter.GaussianBlur(14)))
    im = ImageChops.add(im, lights.filter(ImageFilter.GaussianBlur(1)))

    # Cables slung across, sagging; drawn double size and shrunk.
    ink = Image.new("L", (W * 2, H * 2), 0)
    d = ImageDraw.Draw(ink)
    for i in range(46):
        side = i % 2
        x0 = -60 if side else W + 60
        x1 = W * (gap + rng.uniform(-.30, .30))
        y0, y1 = rng.uniform(-.1, .62) * H, rng.uniform(-.16, -.02) * H
        if i % 5 == 0:
            x1, y1 = (W + 60 if side else -60), rng.uniform(0, .5) * H
        s = np.linspace(0, 1, 90)
        sag = rng.uniform(.03, .2) * H
        px = x0 + (x1 - x0) * s
        py = y0 + (y1 - y0) * s + sag * 4 * s * (1 - s) + 3 * np.sin(s * 30 + i)
        d.line(list(zip(px * 2, py * 2)), 255, int(rng.choice([3, 4, 6, 9, 14])),
               joint="curve")
    ink = ink.resize((W, H), Image.LANCZOS)
    glint = ImageChops.subtract(ink, shift(ink, 0, 1))
    im.paste((3, 3, 4), (0, 0), ink)
    im.paste((46, 48, 50), (0, 0), glint.point(lambda q: round(q * .4)))

    # Rain, then darker corners and a little grain.
    drops = (rng.random((H, W)) > .9982).astype(float)
    fall = np.zeros((H, W))
    for i in range(26):
        fall += np.roll(np.roll(drops, i, 0), -i // 9, 1) * (1 - i / 26)
    a = np.asarray(im).astype(float)
    a += (fall * (3 + 30 * haze))[..., None]
    a *= (1 - .55 * np.clip(np.hypot((u - .55) / .75, (v - .5) / .8), 0, 1) ** 2)[..., None]
    a += rng.normal(0, 1.6, (H, W, 1))
    Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).save(
        os.path.join(HERE, "wallpaper.jpg"), quality=90)


def main():
    for state in STATE:
        save(frame(state), "frame-" + state)
        save(shaded(state), "shaded-" + state)
        save(maximized(state), "max-" + state)
        save(drop(state), "drop-" + state)
        save(title(state), "title-" + state)
    for kind in ("min", "maximize", "restore", "close"):
        for state in ("normal", "hover", "pressed", "unfocused"):
            if (kind, state) != ("restore", "unfocused"):
                save(key(kind, state), kind + "-" + state)
    save(menu(), "menu")
    save(panel(68, 68, 12, reach=28), "popup")
    save(heading(), "menu-title")
    save(tile(24, 24, 2, **LIT), "selected")
    save(tile(24, 24, 3, (15, 15, 19), (58, 58, 68)), "input")
    save(tile(24, 18, 2, (18, 18, 22), (58, 58, 68)), "cell")
    save(tile(24, 18, 2, (58, 48, 92), VIOLET, wide=1), "cell-current")
    save(bar(), "bar")
    tall = dict(w=32, h=BAR - 1, r=3)
    for hover in (False, True):
        end = "-hover" if hover else ""
        save(start(hover), "bar-start" + end)
        save(task(hover), "bar-task-focused" + end)
        look = dict(LIT, color=PALE) if hover else LIT
        save(tile(**tall, gap=(2, 11), **look), "bar-space-current" + end)
    save(tile(**tall, gap=(2, 11), color=VIOLET, alpha=.16), "bar-hover")
    wallpaper()


if __name__ == "__main__":
    main()
