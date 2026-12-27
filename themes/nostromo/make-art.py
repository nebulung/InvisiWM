#!/usr/bin/env python3
"""Nostromo theme art for TrinityWM. Needs Pillow and numpy.

The metal, plate edges, rivets, emblem, button glyphs and glass wear come from
the pictures in source/, which ComfyUI redrew from the hull in wallpaper.png
and from an earlier version of this art. Drop one on ComfyUI for its workflow.

All art is 2x (ImageScale = "2"). Sizes here are logical pixels, and must
match theme.conf. How the pieces fit together:

  frame-*.png     Smoked glass titlebar with the LED line, thin edges, and the
                  emblem on a hull plate in the top-left corner, which never
                  stretches. The middle is fully clear.
  titlebar-*.png  The hull plate behind the title, laid over the glass. With
                  Width = "Title" it hugs the title. Its metal tiles.
  *-shaded-*      The frame of a rolled-up window (rounded all round).
  *-max-*         The frame of a maximised window (square, titlebar only).
  popup.png       Hull plate spine with rivets, green seam, smoked glass.
"""
import os
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

S = 2                     # ImageScale
SS = 4                    # extra supersampling for shapes
TOP, SIDE, RADIUS = 48, 4, 10
CELL, RIGHT = 48, 24      # frame slice left and right
HULL_W, HULL_H = 256, 160 # the hull plate repeats every 256 x 160 logical px,
                          # and the wear on the glass every 256
HULL_LIGHT = 47           # the metal's average brightness

LED = (126, 224, 92)
AMBER = (255, 176, 64)
BONE = (222, 214, 188)
EDGE = (91, 90, 84)
GLASS = (27, 30, 23)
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


def painted(a):
    """Bring ComfyUI's bluer metal back to the colour of the wallpaper's."""
    a = a * np.array([1.028, 1.031, 0.941]) * a.mean() / a.mean((0, 1))
    grey = a.mean(2, keepdims=True)
    return grey + (a - grey) * 0.75


def make_hull():
    """The hull plate, at the wallpaper's own scale, tiling both ways."""
    im = source("hull.png").resize((320 * S, 200 * S), Image.LANCZOS)
    a = painted(flatten(pixels(im), 70))
    a = wrap(wrap(a, HULL_H * S, 0), HULL_W * S, 1)
    return a * HULL_LIGHT / a.mean()


def make_lip(y0, y1, thick, length):
    """A chipped plate edge from rows y0 to y1 of plate.png, tiling along."""
    im = source("plate.png").crop((280, y0, 1830, y1))
    m = length + 32
    a = pixels(im.resize((max(m, 520) * S, round(thick * S)), Image.LANCZOS))
    return wrap(painted(a)[:, :m * S], length * S, 1) * 0.62


HULL = make_hull()
LIP_TOP = make_lip(0, 42, 5, HULL_W)
LIP_BOTTOM = make_lip(244, 274, 4.5, HULL_W)
LIP_SPINE = make_lip(244, 274, 4.5, HULL_H)
EMBLEM = pixels(source("emblem.png").resize((CELL * S, CELL * S), Image.LANCZOS))


def hull(w, h, x0=0, y0=0):
    """w x h raw pixels of hull as RGBA floats, from x0, y0 in the tile."""
    out = np.empty((h, w, 4))
    out[..., :3] = HULL[(np.arange(h) + y0) % HULL.shape[0]][
        :, (np.arange(w) + x0) % HULL.shape[1]]
    out[..., 3] = 255
    return out


def rivet(a, x, y):
    """A rivet in its seat, cut from the emblem picture, centred on x, y."""
    n = 8                     # raw pixels each way
    cut = EMBLEM[16 - n:16 + n, 16 - n:16 + n] * 0.85
    yy, xx = np.mgrid[-n:n, -n:n] + 0.5
    m = np.clip(3.3 * S - np.hypot(xx, yy), 0, 1)[..., None]
    x, y = round(x * S), round(y * S)
    view = a[y - n:y + n, x - n:x + n, :3]
    view[:] = view * (1 - m) + cut * m


def make_wear():
    """Scratches and smudges on the glass, as light to add. Tiles across."""
    a = pixels(source("glass.png").crop((300, 60, 1452, 252)).resize(
        (HULL_W * S + 64, TOP * S), Image.LANCZOS)).mean(2)
    soft = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))
    a = a - pixels(soft.filter(ImageFilter.GaussianBlur(16)))
    return wrap(a, HULL_W * S, 1)


WEAR = make_wear()


def glass(w, h, alpha=214, wear=1.3, light=0.0):
    """Smoked glass with worn scratches that tile across. light adds
    green towards the bottom, where the LED is."""
    out = np.empty((h, w, 4))
    y = np.linspace(0, 1, h)[:, None, None]
    out[..., :3] = np.array(GLASS) * (1.12 - 0.2 * y)
    out[..., :3] += np.array([6, 26, 4]) * light * y ** 3
    if wear:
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
    """Give a hull plate its chipped top lip, groove and bottom lip."""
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
    """The diamond panel. Its green lights take the state's colour."""
    led, power, k = STATES[state]
    w, h = im.size
    lights = np.clip((EMBLEM[..., 1] - EMBLEM[..., [0, 2]].max(2) - 6) / 58,
                     0, 1)[..., None]
    base = np.repeat(EMBLEM[..., [0, 2]].min(2)[..., None], 3, 2) * 0.62 * k
    glow = np.array(led) * (0.25 + 0.75 * power)
    y = np.linspace(1.22, 0.86, CELL * S)[:, None, None]
    out = np.full((CELL * S, CELL * S, 4), 255.0)
    out[..., :3] = base * (1 - lights) + glow * y * lights

    def diamond(d, q, x, y, r):
        d.polygon([(x * q, (y - r) * q), ((x + r) * q, y * q),
                   (x * q, (y + r) * q), ((x - r) * q, y * q)], fill=255)

    if power > 0.5:           # the lamp also lights the plate round it
        halo = shape(w, h, lambda d, q: diamond(d, q, 16.9, 23.5, 6.7))
        paint(im, halo.filter(ImageFilter.GaussianBlur(7)), led, 0.55)
    mask = shape(CELL * S, CELL * S, lambda d, q: diamond(d, q, 24.6, 23.6, 16.8))
    im.alpha_composite(clip(to_image(out), mask))


# ---- Frames ---------------------------------------------------------------

def frame(state, kind):
    led, power, k = STATES[state]
    mid_w = HULL_W
    lw = CELL + mid_w + RIGHT
    lh = {"normal": TOP + 32 + 12, "shaded": TOP + SIDE, "max": TOP + 8}[kind]
    w, h, top = lw * S, lh * S, TOP * S

    a = np.zeros((h, w, 4))
    if kind != "max":         # the thin dark rim round the app
        a[..., :3] = np.array((22, 23, 20)) * k
        a[..., 3] = 242
    # Glass first, so its wear lines up with the tiled top strip.
    a[:top] = dim(np.roll(glass(w, top, light=power), CELL * S, axis=1), k)

    # The LED line along the bottom of the glass, with its glow above.
    for i in range(22):
        y = top - 1 - i
        s = power * (1.0 if i < 3 else 0.42 * np.exp(-(i - 3) / 5.0))
        a[y, :, :3] = a[y, :, :3] * (1 - s) + np.array(led) * s
        a[y, :, 3] = a[y, :, 3] * (1 - s) + 255 * s

    # The hull plate in the corner.
    c = CELL * S
    cell = bevel(hull(c, top, x0=-c), -c)    # runs on into the title panel
    cell[:, 2:4, :3] *= 1.35
    cell[:, c - 4:c - 1, :3] *= 0.22      # groove before the title panel
    for x, y in ((8, 12), (40, 12), (8, 35), (40, 35)):
        rivet(cell, x, y)
    a[:top, :c] = dim(cell, k)
    im = to_image(a)
    emblem(im, state)

    # Outline and rounded corners; then clear the middle completely.
    if kind == "max":
        a = np.asarray(im).astype(float)
        a[top:] = 0
        return to_image(a)
    box = lambda d, q, inset, fill: d.rounded_rectangle(
        [inset * q, inset * q, (lw - inset) * q - 1, (lh - inset) * q - 1],
        radius=(RADIUS - inset) * q, fill=fill)
    line = shape(w, h, lambda d, q: (box(d, q, 0, 255), box(d, q, 1, 0)))
    paint(im, line, tuple(int(v * k) for v in EDGE), 0.95)
    im = clip(im, shape(w, h, lambda d, q: box(d, q, 0, 255)))
    if kind == "normal":
        a = np.asarray(im).copy()
        a[top:h - SIDE * S, SIDE * S:w - SIDE * S] = 0
        im = Image.fromarray(a, "RGBA")
    return im


def titlebar(state):
    """The title panel: slice 4 | 256 tiled | 16, all of it the top strip."""
    k = STATES[state][2]
    w, h = (4 + HULL_W + 16) * S, TOP * S
    a = bevel(hull(w, h))
    a[:, 0:1, :3] *= 1.4                  # lit left lip
    for y in (12, 35):
        rivet(a, w / S - 7.5, y)
    a[:, w - 5:w - 3, :3] *= 1.5          # lit right lip
    a[:, w - 3:, :3] *= 0.18              # drop on to the glass
    a[:S, :, :3] = np.array(EDGE)         # carries on the frame's outline
    return to_image(dim(a, k))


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

SPINE = 28


def popup():
    """Slice 34 14 14 14 (the spine, then 6 of glow, which must not stretch).
    The spine tiles downwards every 160."""
    lw, lh = SPINE + 32 + 14, 14 + HULL_H + 14
    w, h = lw * S, lh * S
    a = glass(w, h, alpha=236, wear=0)
    a[..., :3] = np.array(GLASS) * 1.05   # flat: the middle is stretched
    sp = SPINE * S
    spine = hull(sp, h, x0=40 * S, y0=-14 * S)
    spine[:, 2:4, :3] *= 1.35
    # Rivets, 32 logical px apart so that they tile.
    for y in range(30, h // S - 4, 32):
        rivet(spine, 11, y)
    n = LIP_SPINE.shape[0]
    down = (np.arange(h) - 14 * S) % LIP_SPINE.shape[1]
    spine[:, sp - 5 - n:sp - 5, :3] = LIP_SPINE[:, down].transpose(1, 0, 2)
    spine[:, sp - 5:sp - 2, :3] *= 0.25
    a[:, :sp] = spine
    a[:, sp - 2:sp, :3] = LED             # the seam
    for i in range(12):                   # its light on the glass
        s = 0.32 * np.exp(-i / 4)
        a[:, sp + i, :3] = a[:, sp + i, :3] * (1 - s) + np.array(LED) * s
    im = to_image(a)
    box = lambda d, q, inset, fill: d.rounded_rectangle(
        [inset * q, inset * q, (lw - inset) * q - 1, (lh - inset) * q - 1],
        radius=(RADIUS - inset) * q, fill=fill)
    paint(im, shape(w, h, lambda d, q: (box(d, q, 0, 255), box(d, q, 1, 0))),
          EDGE, 0.95)
    return clip(im, shape(w, h, lambda d, q: box(d, q, 0, 255)))


def selected():
    """The chosen row: slice 4 1 4 1, a lit bar on the left."""
    w, h = 32 * S, 16 * S
    a = np.zeros((h, w, 4))
    a[..., :3] = (42, 68, 33)
    a[..., 3] = 235
    a[:S // 2] = a[-(S // 2):] = (66, 104, 50, 235)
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
    save(popup(), "popup.png")
    save(selected(), "popup-selected.png")
    print("art done")
