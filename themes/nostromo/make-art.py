#!/usr/bin/env python3
"""Nostromo theme art for TrinityWM. Needs Pillow and numpy.

All the metal and its worn edges come from source/slab.png: dark, scratched,
rust-patched plate, cut from one of the theme's idea pictures. knot.png, the
emblem, is cut from another. The button glyphs and glass wear are pictures
ComfyUI drew; drop one on ComfyUI for its workflow.

All art is 2x (ImageScale = "2"). Sizes here are logical pixels, and must
match theme.conf. How the pieces fit together:

  frame-*.png     Green glass titlebar with the LED line, a hull metal rim with
                  brackets and a light along the bottom, and the emblem on a
                  hull plate in the top-left corner, which never stretches.
                  The middle is fully clear.
  titlebar-*.png  The hull plate behind the title, laid over the glass. With
                  Width = "Title" it hugs the title. Its metal tiles, and
                  its right end is cut on a slant, with a lit edge.
  *-shaded-*      The frame of a rolled-up window (its own bottom rim).
  *-max-*         The frame of a maximised window (square, titlebar only).
  menu.png        The slab as a wide spine, then green glass in one thin line.
  popup.png       A narrow spine, then lit glass, for hints and lists.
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
EDGE = (91, 90, 84)
GLASS = (17, 23, 16)
TINT = {LED: (44, 176, 58), AMBER: (176, 96, 22)}   # their light in the glass
POPUP_GLASS = (19, 50, 23)
MENU_GLASS = (22, 82, 34)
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


def glass(w, h, led, power, alpha=212, wear=1.3):
    """Glass lit green from below, with worn scratches that tile across."""
    out = np.empty((h, w, 4))
    y = np.linspace(0, 1, h)[:, None, None]
    out[..., :3] = np.array(GLASS) * 1.05
    out[..., :3] += np.array(TINT[led]) * power * (0.15 + 0.30 * y ** 2.2)
    out[..., :3] += WEAR[np.arange(h) % WEAR.shape[0]][
        :, np.arange(w) % WEAR.shape[1], None] * wear
    out[..., 3] = alpha
    return out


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


def outline(im, lw, lh, k=1.0):
    """Give a picture its cut corners and thin worn outline."""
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


def emblem(im, state):
    """The knot, in the same worn paint as the hull markings."""
    k = STATES[state][2]
    wide = 33 * S
    tall = round(wide * KNOT.height / KNOT.width)
    a = pixels(KNOT.resize((wide, tall), Image.LANCZOS))
    out = np.empty((tall, wide, 4))
    ink = AMBER if state == "attention" else BONE
    shade = np.clip(a.mean(2, keepdims=True) / 175, 0.6, 1.08)
    out[..., :3] = np.array(ink) * shade * (k if k == 1 else 0.6)
    out[..., 3] = np.clip((a.mean(2) - 62) / 75, 0, 1) * 255
    x, y = (CELL * S - wide) // 2, 22 * S - tall // 2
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
            s = power * (1.0 if i < 3 else 0.6 * np.exp(-(i - 3) / 3.5))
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
    a[:top] = dim(np.roll(glass(w, top, led, power), CELL * S, axis=1), k)
    a[2:4, :, :3] += np.array(TINT[led]) * 0.45 * power   # its top edge

    # The LED line along the bottom of the glass, with its glow above.
    for i in range(34):
        y = top - 1 - i
        s = power * (1.0 if i < 3 else 0.55 * np.exp(-(i - 3) / 7.0))
        a[y, :, :3] = a[y, :, :3] * (1 - s) + np.array(led) * s
        a[y, :, 3] = a[y, :, 3] * (1 - s) + 255 * s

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


def titlebar(state):
    """The title panel: slice 4 | 256 tiled | 30, all of it the top strip.
    The right end is cut on a slant, and the glass shows beside it."""
    led, power, k = STATES[state]
    w, h = (4 + HULL_W + END) * S, TOP * S
    a = bevel(hull(w, h))
    a = dim(a, k)

    # How far each pixel is to the right of the slant.
    yy, xx = np.mgrid[0:h, 0:w] + 0.5
    edge = w - (6 + SLANT) * S + SLANT * S * yy / h
    d = (xx - edge) / np.hypot(1, SLANT / TOP)
    lip = LIP_SPINE[np.clip(-d - 3, 0, LIP_SPINE.shape[0] - 1).astype(int),
                    yy.astype(int)] * k
    m = (np.clip(d + 3 + LIP_SPINE.shape[0], 0, 1) * (yy > S))[..., None]
    a[..., :3] = a[..., :3] * (1 - m) + lip * m
    a[..., :3] *= 1 - 0.8 * np.clip(d + 3, 0, 1)[..., None]
    # Past the plate there is only light: a line, then its glow.
    light = np.where(d < 2, 1, 0.5 * np.exp(-np.maximum(d - 2, 0) / 5))
    light *= np.clip((w - xx) / 8, 0, 1) * (0.55 + 0.45 * yy / h) * power
    m = np.clip(d + 0.5, 0, 1)[..., None]
    a[..., :3] = a[..., :3] * (1 - m) + np.array(led) * m
    a[..., 3] = 255 * (1 - m[..., 0]) + 255 * light * m[..., 0]
    return to_image(a)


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
SLAB_H = 331              # the slab between its end caps, which tiles


def slab(wide):
    """The slab, wide raw pixels across, with its own edges and corners. A
    narrow one loses its middle. The part between the 14px end caps tiles."""
    a = SLAB
    lost = a.shape[1] - wide
    if lost:
        t = np.clip((np.arange(wide) - wide / 2) / 12 + 0.5, 0, 1)[:, None]
        a = a[:, :wide] * (1 - t) + a[:, lost:] * t
    cap, m = 14 * S, 14
    a = a.copy()
    end = a.shape[0] - cap                # runs on into its own start
    t = np.linspace(0, 1, m)[:, None, None]
    a[end - m:end] = a[end - m:end] * (1 - t) + a[cap - m:cap] * t
    return a


def popup(spine):
    """Slice spine + 2, 14 14 14. The spine tiles downwards; the glass is
    flat in the middle, where it is stretched."""
    lw, lh = spine + 2 + 32 + 14, 14 + SLAB_H + 14
    w, h, sp = lw * S, lh * S, spine * S
    a = np.empty((h, w, 4))
    a[..., :3] = POPUP_GLASS
    a[..., 3] = 236
    # Light in from the glass's edges, brightest along the bottom.
    yy, xx = np.mgrid[0:h, 0:w] + 0.5
    right, low = w - xx, h - yy
    ends = np.minimum(yy, low)
    r = ROUND * S
    near = np.where((right < r) & (ends < r), r - np.hypot(r - right, r - ends),
                    np.minimum(right, ends)) - S
    s = np.where(near < 2, 0.8, 0.42 * np.exp(-np.maximum(near - 2, 0) / 5))
    s = np.maximum(s, np.where(low - S < 4, 1.0,
                               0.6 * np.exp(-np.maximum(low - S - 4, 0) / 5)))
    s = (s * (near < 13 * S - 4))[..., None]
    a[..., :3] = a[..., :3] * (1 - s) + np.array(LED) * s
    a[:, sp:sp + 2, :3] *= 0.6            # the slab's shadow on the glass
    im = to_image(a)

    def box(d, q, inset, fill):
        d.rounded_rectangle([inset * q, inset * q, (lw - inset) * q - 1,
                             (lh - inset) * q - 1], (ROUND - inset) * q, fill)
    paint(im, shape(w, h, lambda d, q: (box(d, q, 0, 255), box(d, q, 1, 0))),
          EDGE, 0.95)
    a = pixels(im)
    a[:, :sp, :3] = slab(sp)              # it has its own worn outline
    a[:, :sp, 3] = 255
    return clip(to_image(a), shape(w, h, lambda d, q: box(d, q, 0, 255)))


def menu():
    """The slab, then clear glass with one hairline round it, brightest where
    the glass meets the slab.
    Slice spine + 14, 14 14 14: the faint light inside the edges fits there."""
    lw, lh = MENU_SPINE + 14 + 32 + 14, 14 + SLAB_H + 14
    w, h, sp = lw * S, lh * S, MENU_SPINE * S

    def pane(d, q, inset, fill):          # square where it meets the slab
        d.rounded_rectangle([(MENU_SPINE + inset) * q, inset * q,
                             (lw - inset) * q - 1, (lh - inset) * q - 1],
                            (ROUND - inset) * q, fill,
                            corners=(False, True, True, False))
    a = np.empty((h, w, 4))
    yy, xx = np.mgrid[0:h, 0:w] + 0.5
    left, right, ends = xx - sp, w - xx, np.minimum(yy, h - yy)
    r = 14 * S
    near = np.where((right < r) & (ends < r), r - np.hypot(r - right, r - ends),
                    np.minimum(np.minimum(left, right), ends))
    s = (np.clip(1 - near / r, 0, 1) ** 2)[..., None]   # 0 where it stretches
    a[..., :3] = np.array(MENU_GLASS) * (1 - 0.22 * s) + np.array(LED) * 0.22 * s
    a[..., 3:] = 158 + 24 * s
    im = to_image(a)
    paint(im, shape(w, h, lambda d, q: (pane(d, q, 0, 255),
                                        pane(d, q, 1 / S, 0))),
          [round(v * 0.72) for v in LED])
    a = pixels(im)
    a[:, sp] = LED + (255,)
    a[:, :sp, :3] = slab(sp)              # it has its own worn outline
    a[:, :sp, 3] = 255
    return clip(to_image(a), shape(w, h, lambda d, q: d.rounded_rectangle(
        [0, 0, lw * q - 1, lh * q - 1], ROUND * q, 255)))


def menu_selected():
    """The menu's chosen row: lit glass, fading to the right. Slices as
    selected()."""
    w, h = 64 * S, 16 * S
    a = np.zeros((h, w, 4))
    a[..., :3] = (84, 176, 66)
    a[..., 3] = np.linspace(150, 70, w)
    a[:1] = a[-1:] = a[:, -1:] = LED + (170,)
    a[:, :3 * S - 1] = LED + (255,)
    return to_image(a)


def selected():
    """The chosen row: slice 4 1 4 1, a thin outline and a bar on the left."""
    w, h = 32 * S, 16 * S
    a = np.zeros((h, w, 4))
    a[..., :3] = (44, 104, 42)
    a[..., 3] = 240
    a[:1] = a[-1:] = a[:, -1:] = LED + (255,)
    a[:, :3 * S - 1] = LED + (255,)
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
    save(popup(POPUP_SPINE), "popup.png")
    save(menu(), "menu.png")
    save(menu_selected(), "menu-selected.png")
    save(selected(), "popup-selected.png")
    print("art done")
