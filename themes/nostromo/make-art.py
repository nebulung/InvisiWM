#!/usr/bin/env python3
"""Nostromo theme art for InvisiWM. Needs Pillow and numpy.

All the metal and its worn edges come from source/slab.png: dark, scratched,
rust-patched plate, cut from one of the theme's idea pictures. knot.png, the
emblem, is cut from another. The button glyphs and the wear on the titlebar
glass are pictures ComfyUI drew; drop one on ComfyUI for its workflow.

All the glass is one kind: smoked and scratched, lit green by the LED line
beside it. That line runs along the bottom of a titlebar or a lit bar button,
and down the left of a menu or popup, where the glass meets the metal. The
middle of a menu is stretched, not tiled, so its picture is drawn at about the
size of a real one: that keeps the scratches from smearing.

All art is 2x (ImageScale = "2"). Sizes here are logical pixels, and must
match theme.conf. How the pieces fit together:

  frame-*.png     Smoked glass titlebar with the LED line, a hull metal rim
                  with brackets and a thin light along the bottom, and the
                  emblem on a hull plate in the top-left corner, which never stretches.
                  The middle is fully clear.
  titlebar-*.png  The hull plate behind the title, laid over the glass. With
                  Width = "Title" it hugs the title. Its metal tiles, and
                  its right end is cut on a slant, with a lit edge.
  *-shaded-*      The frame of a rolled-up window (its own bottom rim).
  *-max-*         The frame of a maximised window (square, titlebar only).
  menu.png        The slab as a wide spine, then the glass in one thin line.
  popup.png       The same with a narrow spine, for hints and lists.
  menu-selected.png  The chosen row, in menus and popups: light on the glass.
  bar.png         The bar: a titlebar's glass upside down, the LED line on top.
  bar-start*.png  A hull plate with the emblem, its right end on a slant.
  bar-clock.png   The same at the other end, slanted on its left.
  bar-pane.png, bar-hover.png, bar-lit.png
                  A window's button, one under the pointer, and the focused
                  window or current workspace: only light, so the bar's glass
                  shows through.
"""
import os
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

S = 2                     # ImageScale
SS = 4                    # extra supersampling for shapes
TOP, SIDE, BOTTOM = 48, 6, 8
CUT = 10                  # how much of each corner is cut off
END, SLANT = 30, 18       # titlebar slice right, and the slant inside it
CELL, RIGHT = 48, 24      # frame slice left and right
HULL_W, HULL_H = 256, 160 # the hull plate repeats every 256 x 160 logical px,
                          # and the wear on the glass every 256
HULL_LIGHT = 40           # the metal's average brightness
ROUND = 7.5               # corner radius of menus and popups, as on the slab

LED = (126, 224, 92)
AMBER = (255, 176, 64)
BONE = (222, 214, 188)
SMOKED = (27, 30, 23)     # the glass
SPILL = (6, 26, 4)        # the LED's light in it
EDGE = 14                 # slice top, right and bottom of menus and popups
DIM = 0.72                # the hairline, away from its bright left side
OUT = os.path.dirname(os.path.abspath(__file__))


def save(im, name):
    im.save(os.path.join(OUT, name), optimize=True)


# ---- Materials ------------------------------------------------------------

def source(name):
    return Image.open(os.path.join(OUT, "source", name)).convert("RGB")


def pixels(im):
    return np.asarray(im).astype(float)


def flatten(a, radius):
    """Even out the light, or the tiling would show as bands."""
    grey = Image.fromarray(np.clip(a.mean(2), 0, 255).astype(np.uint8))
    grey = pixels(grey.filter(ImageFilter.GaussianBlur(radius)))
    return a * (a.mean() / np.maximum(grey, 1))[..., None]


def wrap(a, n, axis):
    """Make a tile n long: fade its start into what comes after its end."""
    a = np.moveaxis(a, axis, 0).copy()
    m = a.shape[0] - n
    t = np.linspace(0, 1, m).reshape((m,) + (1,) * (a.ndim - 1))
    a[:m] = a[:m] * t + a[n:] * (1 - t)
    return np.moveaxis(a[:n], 0, axis)


def make_slab():
    """slab.png with its light evened out from top to bottom."""
    a = pixels(source("slab.png"))
    rows = np.pad(a[4:-4, 16:76].mean((1, 2)), 24, mode="reflect")
    rows = np.convolve(rows, np.ones(41) / 41, "valid")
    a *= (HULL_LIGHT / rows)[:, None, None]
    return a


def seam(cost):
    """The cheapest top-to-bottom path through cost: one column per row."""
    total = cost.copy()
    for i in range(1, len(total)):
        p = np.pad(total[i - 1], 1, constant_values=np.inf)
        total[i] += np.minimum(np.minimum(p[:-2], p[1:-1]), p[2:])
    path = [int(total[-1].argmin())]
    for i in range(len(total) - 2, -1, -1):
        lo = max(path[-1] - 1, 0)
        path.append(lo + int(total[i, lo:path[-1] + 2].argmin()))
    return np.array(path[::-1])


def make_hull(n=56, lap=16, tries=1500):
    """Metal that tiles both ways, quilted from pieces of the slab: each new
    piece is one that fits its neighbours, joined along the least visible
    line. It keeps the slab's own scratches at their own size."""
    rng = np.random.default_rng(79)
    slab = SLAB[8:-8, 5:87]
    views = [slab, slab[::-1], slab[:, ::-1], slab[::-1, ::-1]]
    step = n - lap
    rows = -(-(HULL_H * S + lap) // step)
    cols = -(-(HULL_W * S + lap) // step)
    out = np.zeros((rows * step + lap, cols * step + lap, 3))
    for r in range(rows):
        for c in range(cols):
            y, x = r * step, c * step
            old = out[y:y + n, x:x + n]
            known = np.zeros((n, n))
            if r:
                known[:lap] = 1
            if c:
                known[:, :lap] = 1
            picks = []
            for _ in range(tries if r or c else 1):
                v = views[rng.integers(4)]
                i = rng.integers(v.shape[0] - n + 1)
                j = rng.integers(v.shape[1] - n + 1)
                new = v[i:i + n, j:j + n]
                picks.append((((new - old) ** 2).sum(2)[known > 0].sum(), new))
            picks.sort(key=lambda p: p[0])
            new = picks[rng.integers(min(4, len(picks)))][1]
            diff = ((new - old) ** 2).sum(2)
            m = np.ones((n, n))
            if c:
                m *= np.arange(n) >= seam(diff[:, :lap])[:, None]
            if r:
                m *= np.arange(n)[:, None] >= seam(diff[:lap].T)[None]
            m = m[..., None]
            out[y:y + n, x:x + n] = old * (1 - m) + new * m
    out = out[:HULL_H * S + lap, :HULL_W * S + lap]
    out = wrap(wrap(out, HULL_H * S, 0), HULL_W * S, 1)
    return out * HULL_LIGHT / out.mean()


def make_edge(x0, x1, length):
    """A worn edge from columns x0 to x1 of the slab, tiling along."""
    a = SLAB[28:28 + length * S + 24, x0:x1].transpose(1, 0, 2)
    return wrap(a, length * S, 1)


SLAB = make_slab()
HULL = make_hull()
LIP_TOP = make_edge(0, 2, HULL_W)        # the thin bright line
LIP_SIDE = make_edge(0, 2, HULL_H)
LIP_BOTTOM = make_edge(89, 92, HULL_W)   # the ragged, rusty one
LIP_SPINE = make_edge(89, 92, HULL_H)
KNOT = source("knot.png")


def hull(w, h, x0=0, y0=0):
    """w x h raw pixels of hull as RGBA floats, from x0, y0 in the tile."""
    out = np.empty((h, w, 4))
    out[..., :3] = HULL[(np.arange(h) + y0) % HULL.shape[0]][
        :, (np.arange(w) + x0) % HULL.shape[1]]
    out[..., 3] = 255
    return out


def make_wear():
    """Scratches and smudges on the glass, as light to add. Tiles across."""
    a = pixels(source("glass.png").crop((300, 60, 1452, 252)).resize(
        (HULL_W * S + 64, TOP * S), Image.LANCZOS)).mean(2)
    soft = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))
    a = a - pixels(soft.filter(ImageFilter.GaussianBlur(16)))
    return wrap(a, HULL_W * S, 1)


WEAR = make_wear()


def wear(w, h, lap=32):
    """w x h raw pixels of that wear, for glass taller than a titlebar: bands
    of it, each shifted and turned another way, faded into one another."""
    rng = np.random.default_rng(79)
    n = WEAR.shape[0]
    out = np.zeros((h + n, w))
    for y in range(0, h, n - lap):
        band = np.roll(WEAR, rng.integers(WEAR.shape[1]), axis=1)[:, :w]
        band = band[::rng.choice((-1, 1)), ::rng.choice((-1, 1))]
        t = np.clip((np.arange(n) + 0.5) / lap, 0, 1) if y else np.ones(n)
        t = (t * np.pi / 2)[:, None]      # keeps the scratches as strong
        out[y:y + n] = out[y:y + n] * np.cos(t) + band * np.sin(t)
    return out[:h]


def smoked(w, h, light):
    """Smoked glass with worn scratches that tile across. light adds green
    towards the bottom, where the LED is."""
    out = np.empty((h, w, 4))
    y = np.linspace(0, 1, h)[:, None, None]
    out[..., :3] = np.array(SMOKED) * (1.12 - 0.2 * y)
    out[..., :3] += np.array(SPILL) * light * y ** 3
    out[..., :3] += WEAR[:h, np.arange(w) % WEAR.shape[1], None] * 1.3
    out[..., 3] = 214
    return out


def led_glow(a, x, led, power):
    """The LED line's glow over glass, x raw pixels away from the line."""
    s = (power * np.where(x < 0, 1, 0.42 * np.exp(-x / 5.0) * (x < 19)))[..., None]
    a[..., :3] = a[..., :3] * (1 - s) + np.array(led) * s
    a[..., 3:] = a[..., 3:] * (1 - s) + 255 * s


def to_image(a):
    return Image.fromarray(np.clip(a, 0, 255).round().astype(np.uint8), "RGBA")


def shape(w, h, draw):
    """An antialiased mask, w x h raw pixels. draw(d, k) draws in white,
    with k supersampled pixels to a logical one."""
    im = Image.new("L", (w * SS, h * SS), 0)
    draw(ImageDraw.Draw(im), S * SS)
    return im.resize((w, h), Image.BOX)


def cut_box(d, q, w, h, inset, fill):
    """A w x h box with its corners cut off, inset from its edges."""
    a, b, r, t = inset * q, inset * q, (w - inset) * q - 1, (h - inset) * q - 1
    c = (CUT - inset * 0.59) * q          # keeps the line as thick on the cut
    d.polygon([(a + c, b), (r - c, b), (r, b + c), (r, t - c), (r - c, t),
               (a + c, t), (a, t - c), (a, b + c)], fill=fill)


def outline(im, lw, lh, k):
    """Give a frame its cut corners and thin worn outline."""
    w, h = im.size
    line = shape(w, h, lambda d, q: (cut_box(d, q, lw, lh, 0, 255),
                                     cut_box(d, q, lw, lh, 1, 0)))
    # The wear follows the strips, so that it tiles as they do.
    worn = np.empty((h, w, 4))
    worn[..., :3] = LIP_TOP[0][(np.arange(w) - CELL * S) % (HULL_W * S)]
    side = LIP_SIDE[0][(np.arange(h) - TOP * S) % (HULL_H * S)][:, None]
    worn[4:h - 4, :4, :3] = worn[4:h - 4, w - 4:, :3] = side[4:h - 4]
    worn[..., :3] *= k
    worn[..., 3] = np.asarray(line)
    im.alpha_composite(to_image(worn))
    return clip(im, shape(w, h, lambda d, q: cut_box(d, q, lw, lh, 0, 255)))


def paint(im, mask, colour, alpha=1.0):
    layer = Image.new("RGBA", im.size, tuple(colour) + (0,))
    layer.putalpha(mask.point(lambda v: round(v * alpha)))
    im.alpha_composite(layer)


def clip(im, mask):
    a = np.asarray(im).astype(float)
    a[..., 3] *= np.asarray(mask) / 255.0
    return to_image(a)


# ---- States ---------------------------------------------------------------

STATES = {
    # LED colour, LED strength, brightness of everything else
    "focused": (LED, 1.0, 1.0),
    "unfocused": (LED, 0.28, 0.74),
    "attention": (AMBER, 1.0, 1.0),
}


def dim(a, k):
    a[..., :3] *= k           # colour only: never touches the opacity
    return a


def bevel(a, x0=0):
    """Give a hull plate its thin worn top edge and ragged bottom one."""
    h, w = a.shape[:2]
    across = (np.arange(w) + x0) % LIP_TOP.shape[1]
    y = np.linspace(0, 1, h)[:, None, None]
    a[..., :3] *= 1.10 - 0.22 * y
    n = LIP_TOP.shape[0]
    a[:n, :, :3] = LIP_TOP[:, across]
    a[n:n + 2, :, :3] *= 0.6              # the lip's shadow
    n = LIP_BOTTOM.shape[0]
    a[h - 3 - n:h - 3, :, :3] = LIP_BOTTOM[:, across]
    a[h - 3:, :, :3] *= 0.25              # shadow line under the plate
    return a


def emblem(im, state, wide=33, cx=CELL / 2, cy=22, ink=None):
    """The knot, in the same worn paint as the hull markings, wide logical
    pixels across and centred on cx, cy."""
    k = STATES[state][2]
    wide *= S
    tall = round(wide * KNOT.height / KNOT.width)
    a = pixels(KNOT.resize((wide, tall), Image.LANCZOS))
    out = np.empty((tall, wide, 4))
    ink = ink or (AMBER if state == "attention" else BONE)
    shade = np.clip(a.mean(2, keepdims=True) / 175, 0.6, 1.08)
    out[..., :3] = np.array(ink) * shade * (k if k == 1 else 0.6)
    out[..., 3] = np.clip((a.mean(2) - 62) / 75, 0, 1) * 255
    x, y = int(cx * S - wide / 2), cy * S - tall // 2
    shadow = np.zeros_like(out)
    shadow[..., 3] = out[..., 3] * 0.7
    im.alpha_composite(to_image(shadow), (x, y + 2))
    im.alpha_composite(to_image(out), (x, y))


# ---- Frames ---------------------------------------------------------------

def rim(a, k, led, power, lit):
    """The hull metal round the app: thin sides, a deeper bottom with a light
    along it, and heavier brackets in the two bottom corners."""
    h, w = a.shape[:2]
    top, side, bot, arm = TOP * S, SIDE * S, BOTTOM * S, 24 * S
    metal = hull(w, h - top, x0=-CELL * S)
    metal[..., :3] *= 0.95
    heavy = metal[..., :3] * 1.3
    n = metal.shape[0]
    if lit:                               # the brackets
        for x in (slice(0, side), slice(w - side, w)):
            metal[n - arm:, x, :3] = heavy[n - arm:, x]
            metal[n - arm:n - arm + 2, x, :3] *= 0.2
    for x in (slice(0, arm), slice(w - arm, w)):
        metal[n - bot:, x, :3] = heavy[n - bot:, x]
    metal[:, side - 2:side, :3] *= 0.3    # the groove round the app
    metal[:, w - side:w - side + 2, :3] *= 0.3
    metal[n - bot:n - bot + 2, side:w - side, :3] *= 0.3
    metal[n - bot:, arm - 2:arm, :3] *= 0.2
    metal[n - bot:, w - arm:w - arm + 2, :3] *= 0.2
    a[top:] = dim(metal, k)
    if lit:                               # the light: a line and its glow
        for i in range(bot - 2):
            s = power * (1.0 if i < 1 else 0.3 * (1 - i / bot) ** 2)
            row = a[h - bot + i, arm:w - arm, :3]
            row[:] = row * (1 - s) + np.array(led) * s


def frame(state, kind):
    led, power, k = STATES[state]
    lw = CELL + HULL_W + RIGHT
    lh = {"normal": TOP + HULL_H + 24, "shaded": TOP + BOTTOM,
          "max": TOP + 8}[kind]
    w, h, top = lw * S, lh * S, TOP * S

    a = np.zeros((h, w, 4))
    if kind != "max":
        rim(a, k, led, power, kind == "normal")
    # Glass first, so its wear lines up with the tiled top strip.
    a[:top] = dim(np.roll(smoked(w, top, power), CELL * S, axis=1), k)

    # The LED line along the bottom of the glass, with its glow above.
    led_glow(a[:top], np.arange(top)[::-1, None] - 3.0, led, power)

    # The hull plate in the corner.
    c = CELL * S
    cell = bevel(hull(c, top, x0=-c), -c)    # runs on into the title panel
    a[:top, :c] = dim(cell, k)
    im = to_image(a)
    emblem(im, state)

    # Outline and cut corners; then clear the middle completely.
    if kind != "max":
        im = outline(im, lw, lh, k)
    a = np.asarray(im).copy()
    if kind == "max":
        a[top:] = 0
    elif kind == "normal":
        a[top:h - BOTTOM * S, SIDE * S:w - SIDE * S] = 0
    return Image.fromarray(a, "RGBA")


def slant(a, d, yy, out, led, power, k):
    """End a hull plate on a slant with a lit edge. d is how far each pixel is
    past the slant, out how far from the picture's edge beyond it."""
    lip = LIP_SPINE[np.clip(-d - 3, 0, LIP_SPINE.shape[0] - 1).astype(int),
                    yy.astype(int)] * k
    m = (np.clip(d + 3 + LIP_SPINE.shape[0], 0, 1) * (yy > S))[..., None]
    a[..., :3] = a[..., :3] * (1 - m) + lip * m
    a[..., :3] *= 1 - 0.8 * np.clip(d + 3, 0, 1)[..., None]
    # Past the plate there is only light: the hairline, then its faint glow.
    light = np.where(d < 1.5, 1, 0.22 * np.clip(1 - d / 12, 0, 1) ** 2)
    light *= np.clip(out / 4, 0, 1) * (0.35 + 0.65 * power)
    m = np.clip(d + 0.5, 0, 1)[..., None]
    a[..., :3] = a[..., :3] * (1 - m) + np.array(led) * m
    a[..., 3] = 255 * (1 - m[..., 0]) + 255 * light * m[..., 0]
    return a


def titlebar(state):
    """The title panel: slice 4 | 256 tiled | 30, all of it the top strip.
    The right end is cut on a slant, and the glass shows beside it."""
    led, power, k = STATES[state]
    w, h = (4 + HULL_W + END) * S, TOP * S
    a = dim(bevel(hull(w, h)), k)
    yy, xx = np.mgrid[0:h, 0:w] + 0.5
    edge = w - (6 + SLANT) * S + SLANT * S * yy / h
    d = (xx - edge) / np.hypot(1, SLANT / TOP)
    return to_image(slant(a, d, yy, w - xx, led, power, k))


# ---- Buttons --------------------------------------------------------------

BTN = 20


# Where each glyph is in glyphs.png, and how wide it is drawn (logical px).
GLYPHS = {"close": (256, 256, 10.4), "min": (768, 256, 10.4),
          "max": (256, 768, 10.4), "restore": (764, 762, 11.4)}


def glyph(kind):
    """A lit glyph as RGBA floats: its brightness becomes its opacity."""
    x, y, wide = GLYPHS[kind]
    half = round(300 * BTN / wide / 2)
    im = source("glyphs.png")
    quad = im.crop((x // 512 * 512, y // 512 * 512,
                    x // 512 * 512 + 512, y // 512 * 512 + 512))
    im = Image.new("RGB", im.size)
    im.paste(quad, (x // 512 * 512, y // 512 * 512))
    im = im.crop((x - half, y - half, x + half, y + half))
    a = pixels(im.resize((BTN * S, BTN * S), Image.LANCZOS))
    if kind == "max":         # an outline: darken the pane inside it
        c = slice(BTN * S // 2 - 6, BTN * S // 2 + 6)
        a[c, c] *= 0.25
    top = a.max(2, keepdims=True)
    out = np.empty(a.shape[:2] + (4,))
    out[..., :3] = a / np.maximum(top, 1) * 255
    out[..., 3] = np.clip((top[..., 0] - 8) * 1.45, 0, 255)
    return out


def button(kind, state):
    n = BTN * S
    im = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    pad = shape(n, n, lambda d, q: d.rounded_rectangle(
        [q, q, (BTN - 1) * q, (BTN - 1) * q], radius=3 * q, fill=255))
    rim = shape(n, n, lambda d, q: d.rounded_rectangle(
        [q, q, (BTN - 1) * q, (BTN - 1) * q], radius=3 * q, outline=255,
        width=round(0.6 * q)))
    g = glyph(kind)
    lit = kind in ("max", "restore")
    if lit:                   # the theme's own green
        shade = g[..., :3].max(2, keepdims=True) / 255
        g[..., :3] = np.array(LED) * shade
    if state == "pressed":
        paint(im, pad, LED)
        g[..., :3] = (14, 22, 10)
    elif state == "hover":
        paint(im, pad, LED, 0.20)
        paint(im, rim, LED, 0.45)
        g[..., :3] = g[..., :3] * 0.4 + np.array((200, 255, 175)) * 0.6
        g[..., 3] = np.clip(g[..., 3] * 1.3, 0, 255)
    elif state == "unfocused":
        g[..., :3] = (112, 116, 102)
        g[..., 3] *= 0.85
    im.alpha_composite(to_image(g))
    return im


# ---- Popup ----------------------------------------------------------------

POPUP_SPINE, MENU_SPINE = 28, 46
MENU_H, POPUP_H = 331, 120    # the slab between its end caps, which tiles
MENU_W, POPUP_W = 220, 180    # the glass


def slab(wide, tall):
    """The slab, wide raw pixels across, with its own edges and corners. A
    small one loses its middle. The part between the 14px end caps tiles."""
    a, cap, m = SLAB, EDGE * S, 14
    lost = a.shape[1] - wide
    if lost:
        t = np.clip((np.arange(wide) - wide / 2) / 12 + 0.5, 0, 1)[:, None]
        a = a[:, :wide] * (1 - t) + a[:, lost:] * t
    end = cap + tall * S
    a = np.concatenate([a[:end], a[-cap:]])
    t = np.linspace(0, 1, m)[:, None, None]    # runs on into its own start
    a[end - m:end] = a[end - m:end] * (1 - t) + a[cap - m:cap] * t
    return a


def panel(spine, wide, tall):
    """The slab, then smoked glass with one hairline round it, brightest where
    the glass meets the slab and lights it. The spine tiles downwards.
    Slice spine + 1, 14 14 14: all the glass stretches as one piece."""
    lw, lh = spine + wide, tall + 2 * EDGE
    w, h, sp = lw * S, lh * S, spine * S

    def pane(d, q, inset, fill):          # square where it meets the slab
        d.rounded_rectangle([(spine + inset) * q, inset * q,
                             (lw - inset) * q - 1, (lh - inset) * q - 1],
                            (ROUND - inset) * q, fill,
                            corners=(False, True, True, False))
    x = np.arange(w - sp)[None, :]
    a = np.zeros((h, w, 4))
    g = a[:, sp:]
    g[..., :3] = SMOKED + wear(w - sp, h)[..., None] * 1.3
    # A titlebar's light, but never less than its average.
    g[..., :3] += np.array(SPILL) * np.maximum(
        np.clip(1 - x / (TOP * S), 0, 1) ** 3, 0.35)[..., None]
    g[..., 3] = 214
    led_glow(g, np.broadcast_to(x, g.shape[:2]) - 1.0, LED, 1.0)
    im = to_image(a)
    paint(im, shape(w, h, lambda d, q: (pane(d, q, 0, 255),
                                        pane(d, q, 1 / S, 0))),
          [round(v * DIM) for v in LED])
    a = pixels(im)
    a[:, sp] = LED + (255,)
    a[:, :sp, :3] = slab(sp, tall)        # it has its own worn outline
    a[:, :sp, 3] = 255
    return clip(to_image(a), shape(w, h, lambda d, q: d.rounded_rectangle(
        [0, 0, lw * q - 1, lh * q - 1], ROUND * q, 255)))


def menu_selected():
    """The chosen row: light on the glass, fading to the right, with a thin
    outline and a bar on the left. The glass's scratches show through it.
    Slice 4 1 4 1."""
    w, h = 64 * S, 16 * S
    a = np.zeros((h, w, 4))
    a[..., :3] = (70, 150, 54)
    a[..., 3] = np.linspace(120, 36, w)
    a[:1] = a[-1:] = a[:, -1:] = LED + (130,)
    a[:, :3 * S - 1] = LED + (255,)
    return to_image(a)


# ---- Bar ------------------------------------------------------------------

BAR = 40                  # its height
BAR_CELL = 46             # the emblem's part of the Menu plate


def bar():
    """The bar: slice 0 40 0 0, all of it the top strip, which tiles."""
    a = smoked(HULL_W * S, BAR * S, 1.0)[::-1].copy()
    led_glow(a, np.arange(BAR * S)[:, None] - 3.0, LED, 1.0)
    return to_image(a)


def bar_plate(first, last, right, lit=False):
    """A hull plate the bar's height: first | 256 tiled | last, all of it the
    top strip. It is slanted at its right end or its left, the way the LED
    line on top of the glass runs into it."""
    w, h = (first + HULL_W + last) * S, BAR * S
    a = bevel(hull(w, h, x0=-first * S), -first * S)
    if lit:
        a[..., :3] = a[..., :3] * 1.25 + np.array(LED) * 0.07
    yy, xx = np.mgrid[0:h, 0:w] + 0.5
    lean = SLANT / TOP
    out = w - xx if right else xx
    d = (6 * S + lean * yy - out) / np.hypot(1, lean)
    return to_image(slant(a, d, yy, out, LED, 1.0, 1.0))


def bar_start(lit):
    im = bar_plate(BAR_CELL, END, True, lit)
    emblem(im, "focused", 28, BAR_CELL / 2, 19, LED if lit else None)
    return im


def bar_light(line, top, base, side):
    """Light on the bar's glass, falling from the LED line. line is how much
    of a brighter line there is, top and base the light's opacity under the
    line and at the bottom, side that of a hairline at each end.
    Slice 4 4 4 4."""
    w, h = 32 * S, BAR * S
    y = np.linspace(0, 1, h)[:, None]
    a = np.empty((h, w, 4))
    a[..., :3] = LED
    a[..., 3] = base + (top - base) * (1 - y) ** 2.2
    a[:, :1, 3] = a[:, -1:, 3] = (side * (1 - 0.6 * y))
    if line:
        a[:5] = (190, 255, 165, 255 * line)
    return to_image(a)


if __name__ == "__main__":
    for state in STATES:
        save(frame(state, "normal"), f"frame-{state}.png")
        save(frame(state, "shaded"), f"frame-shaded-{state}.png")
        save(frame(state, "max"), f"frame-max-{state}.png")
        save(titlebar(state), f"titlebar-{state}.png")
    for kind in ("close", "max", "min"):
        for state in ("normal", "hover", "pressed", "unfocused"):
            save(button(kind, state), f"{kind}-{state}.png")
    # Restore: Normal Hover Pressed Unfocused UnfocusedHover UnfocusedPressed
    n = BTN * S
    strip = Image.new("RGBA", (n * 6, n))
    for i, state in enumerate(("normal", "hover", "pressed", "unfocused",
                               "hover", "pressed")):
        strip.paste(button("restore", state), (i * n, 0))
    save(strip, "restore-strip.png")
    save(panel(POPUP_SPINE, POPUP_W, POPUP_H), "popup.png")
    save(panel(MENU_SPINE, MENU_W, MENU_H), "menu.png")
    save(menu_selected(), "menu-selected.png")
    save(bar(), "bar.png")
    save(bar_start(False), "bar-start.png")
    save(bar_start(True), "bar-start-hover.png")
    save(bar_plate(END, 8, False), "bar-clock.png")
    save(bar_light(0, 10, 4, 60), "bar-pane.png")
    save(bar_light(0, 60, 14, 110), "bar-hover.png")
    save(bar_light(1, 88, 22, 150), "bar-lit.png")
    print("art done")
