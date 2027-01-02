"""Parts for themes made of worn steel plate: the steel itself, rivets, vents,
slots, inset panels, round buttons, the knot and the emblem. Needs Pillow and numpy.

A theme's make-art.py imports this and puts the parts together; hull-plating
and gunmetal do. Everything is drawn at 2x (ImageScale = "2"). Positions and
sizes are logical pixels, and may be fractions. A picture under construction
is an RGBA Image; every function here draws onto it in place, except the ones
that return a mask or a new picture.
"""
import math
import os
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter

S = 2                     # ImageScale
SS = 4                    # extra supersampling for shapes


# ---- Steel ----------------------------------------------------------------

def _wrap(a, n, axis):
    """Make a tile n long: fade its start into what comes after its end."""
    a = np.moveaxis(a, axis, 0).copy()
    m = a.shape[0] - n
    t = np.linspace(0, 1, m).reshape((m,) + (1,) * (a.ndim - 1))
    a[:m] = a[:m] * t + a[n:] * (1 - t)
    return np.moveaxis(a[:n], 0, axis)


class Steel:
    """Steel plate that tiles both ways, every w x h logical pixels."""

    def __init__(self, path, w, h, tone, color=0.45, contrast=0.8):
        """tone is the average color; color is how much of the picture's
        own (its rust) is kept, contrast how much of its light and dark."""
        im = Image.open(path).convert("RGB")
        lap = 64
        k = max((w * S + lap) / im.width, (h * S + lap) / im.height, 0.6)
        im = im.resize((math.ceil(im.width * k), math.ceil(im.height * k)),
                       Image.LANCZOS)
        a = np.asarray(im).astype(float)
        # Even out the light, or the tiling would show as bands.
        soft = np.asarray(im.convert("L").filter(
            ImageFilter.GaussianBlur(70))).astype(float)
        a *= (a.mean() / np.maximum(soft, 1))[..., None]
        a = _wrap(_wrap(a[:h * S + lap, :w * S + lap], h * S, 0), w * S, 1)
        gray = a.mean(2, keepdims=True)
        light = (gray / gray.mean()) ** contrast
        tint = 1 + ((a + 4) / (gray + 4) /
                    ((a + 4) / (gray + 4)).mean((0, 1)) - 1) * color
        self.a = np.clip(np.array(tone) * light / light.mean() * tint, 0, 215)

    def plate(self, w, h, x0=0, y0=0, light=1.0, slope=0.22):
        """A new w x h picture of it, from x0, y0 in the tile, brighter at
        the top than the bottom by slope."""
        W, H = round(w * S), round(h * S)
        ys = (np.arange(H) + round(y0 * S)) % self.a.shape[0]
        xs = (np.arange(W) + round(x0 * S)) % self.a.shape[1]
        a = self.a[ys][:, xs] * light
        a = a * (1 + slope * (0.5 - np.linspace(0, 1, H)))[:, None, None]
        out = np.full((H, W, 4), 255.0)
        out[..., :3] = a
        return to_image(out)


def to_image(a):
    return Image.fromarray(np.clip(a, 0, 255).round().astype(np.uint8), "RGBA")


# ---- Masks and paint ------------------------------------------------------

def mask(im, draw):
    """An antialiased mask as big as im. draw(d, k) draws in white, with k
    supersampled pixels to a logical one."""
    m = Image.new("L", (im.width * SS, im.height * SS), 0)
    draw(ImageDraw.Draw(m), S * SS)
    return m.resize(im.size, Image.BOX)


def box(im, x0, y0, x1, y1, r=0):
    """The mask of a box with round corners."""
    return mask(im, lambda d, k: d.rounded_rectangle(
        [x0 * k, y0 * k, x1 * k - 1, y1 * k - 1], r * k, fill=255))


def cut_box(im, x0, y0, x1, y1, c):
    """The mask of a box with its corners cut off."""
    return mask(im, lambda d, k: d.polygon([(x * k, y * k) for x, y in (
        (x0 + c, y0), (x1 - c, y0), (x1, y0 + c), (x1, y1 - c),
        (x1 - c, y1), (x0 + c, y1), (x0, y1 - c), (x0, y0 + c))], fill=255))


def shift(m, x, y):
    """A mask moved by raw pixels, with nothing coming in at the edges."""
    out = Image.new("L", m.size, 0)
    out.paste(m, (x, y))
    return out


def paint(im, m, color, alpha=1.0):
    layer = Image.new("RGBA", im.size, tuple(color) + (0,))
    layer.putalpha(m.point(lambda v: round(v * alpha)))
    im.alpha_composite(layer)


def cover(im, m, picture):
    """Lay picture over im where the mask is."""
    layer = picture.copy()
    layer.putalpha(ImageChops.multiply(layer.getchannel("A"), m))
    im.alpha_composite(layer)


def cut(im, m):
    """Keep only what is inside the mask."""
    im.putalpha(ImageChops.multiply(im.getchannel("A"), m))


def shade(im, k):
    """Dim everything, but not its opacity."""
    a = np.asarray(im).astype(float)
    a[..., :3] *= k
    im.paste(to_image(a))


def raised(im, m, light=0.34, dark=0.6, n=2):
    """Bevel the mask's edges as a plate that stands up: light above and to
    the left, dark below and to the right."""
    paint(im, ImageChops.subtract(m, shift(m, 0, n)), (232, 232, 220), light)
    paint(im, ImageChops.subtract(m, shift(m, n, 0)), (232, 232, 220), light * .45)
    paint(im, ImageChops.subtract(m, shift(m, 0, -n)), (0, 0, 0), dark)
    paint(im, ImageChops.subtract(m, shift(m, -n, 0)), (0, 0, 0), dark * .6)


def sunk(im, m, color, lip=0.3, depth=5):
    """A panel let into the plate: flat, with a shadow under its upper edge
    and light on the plate's lip below it."""
    rim = ImageChops.subtract(shift(m, 0, 2), m)
    paint(im, rim, (232, 232, 220), lip)
    wide = m.filter(ImageFilter.MaxFilter(3))
    paint(im, ImageChops.subtract(wide, m), (0, 0, 0), 0.65)
    paint(im, m, color)
    inner = shift(m, 0, depth).filter(ImageFilter.GaussianBlur(depth / 2))
    paint(im, ImageChops.multiply(ImageChops.invert(inner), m), (0, 0, 0), 0.55)


def seam(im, x, y0, y1):
    """Where two plates meet: a dark groove, lit on its right."""
    paint(im, box(im, x - 1, y0, x + .5, y1), (0, 0, 0), 0.72)
    paint(im, box(im, x + .5, y0, x + 1, y1), (232, 232, 220), 0.2)


def rivet(im, x, y, r=2.4):
    def dot(cx, cy, q):
        return mask(im, lambda d, k: d.ellipse(
            [(cx - q) * k, (cy - q) * k, (cx + q) * k, (cy + q) * k], fill=255))
    paint(im, dot(x, y + .5, r + 1), (0, 0, 0), 0.6)
    paint(im, dot(x, y, r), (58, 58, 54))
    paint(im, dot(x - r * .12, y - r * .15, r * .78), (104, 104, 97))
    paint(im, dot(x - r * .28, y - r * .32, r * .36), (178, 178, 166))


def slots(im, x0, y0, x1, y1, lit=None, pitch=7, wide=3.6, r=1.5):
    """A row of slanted slots cut through the plate. lit: light behind."""
    lean = (y1 - y0) * 0.62
    window = box(im, x0, y0, x1, y1, r)

    def bars(d, k):
        x = x0 - lean
        while x < x1 + lean:
            d.polygon([(p * k, q * k) for p, q in (
                (x + lean, y0), (x + lean + wide, y0), (x + wide, y1), (x, y1))],
                fill=255)
            x += pitch
    m = ImageChops.multiply(mask(im, bars), window)
    if lit:
        paint(im, m.filter(ImageFilter.GaussianBlur(5)), lit, 0.5)
    paint(im, ImageChops.subtract(shift(m, 1, 1), m), (232, 232, 220), 0.32)
    paint(im, m, (10, 11, 12) if not lit else lit)
    if not lit:
        paint(im, ImageChops.subtract(m, shift(m, 1, 2)), (0, 0, 0), 1)


def grille(im, x0, y0, x1, y1, pitch=4.4, r=1.45):
    """Round holes in a honeycomb."""
    def holes(d, k):
        rows = int((y1 - y0 - 2 * r) / (pitch * .866)) + 1
        cols = int((x1 - x0 - 2 * r - pitch / 2) / pitch) + 1
        for i in range(rows):
            for j in range(cols):
                x = x0 + r + j * pitch + (i % 2) * pitch / 2
                y = y0 + r + i * pitch * .866
                d.ellipse([(x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k],
                          fill=255)
    m = mask(im, holes)
    paint(im, ImageChops.subtract(shift(m, 0, 1), m), (232, 232, 220), 0.35)
    paint(im, m, (12, 13, 14))


# ---- Buttons --------------------------------------------------------------

def _glyph(d, k, c, kind, w):
    a = 3.6
    def line(*p):
        d.line([(x * k, y * k) for x, y in p], fill=255, width=round(w * k))
    if kind == "min":
        line((c - a, c), (c + a, c))
    elif kind == "max":
        a -= .3
        line((c - a, c - a), (c + a, c - a), (c + a, c + a), (c - a, c + a),
             (c - a, c - a - w / 2))
    elif kind == "restore":
        line((c - 1, c - 3.4), (c + 3.4, c - 3.4), (c + 3.4, c + 1.4))
        line((c - 3.4, c - 1), (c + 1, c - 1), (c + 1, c + 3.4),
             (c - 3.4, c + 3.4), (c - 3.4, c - 1 - w / 2))
    elif kind == "close":
        a -= .5
        line((c - a, c - a), (c + a, c + a))
        line((c + a, c - a), (c - a, c + a))


def button(size, kind, color, state):
    """A domed push button in a steel ring, as a new picture. state: normal,
    hover, pressed or unfocused."""
    im = Image.new("RGBA", (size * S, size * S))
    c = size / 2
    def disc(r, y=0):
        return mask(im, lambda d, k: d.ellipse(
            [(c - r) * k, (c - r + y) * k, (c + r) * k, (c + r + y) * k], fill=255))
    R = c - 1
    face = np.array(color, float) * {
        "normal": 1, "hover": 1.32, "pressed": .72, "unfocused": .5}[state]
    if state == "unfocused":              # half the color gone, too
        face = face * .5 + face.mean() * .5
    if state == "hover":
        paint(im, disc(R).filter(ImageFilter.GaussianBlur(3)), color, 0.75)
    paint(im, disc(R, .5), (0, 0, 0), 0.55)
    paint(im, disc(R), (30, 31, 31))                       # the ring
    paint(im, ImageChops.subtract(disc(R), disc(R, -.7)), (190, 190, 180), 0.5)
    dome = disc(R - 1.6)
    y = np.linspace(-1, 1, size * S)[:, None, None]
    slope = -0.3 if state != "pressed" else 0.25
    a = np.full((size * S, size * S, 4), 255.0)
    a[..., :3] = np.clip(face * (1 + slope * y), 0, 255)
    cover(im, dome, to_image(a))
    paint(im, ImageChops.subtract(dome, disc(R - 1.6, .8 if state != "pressed"
          else -.8)), (255, 255, 255), 0.36)
    dy = 1 if state == "pressed" else 0
    g = mask(im, lambda d, k: _glyph(d, k, c, kind, 1.6))
    g = shift(g, 0, dy)
    ink = (240, 238, 230) if state == "hover" else (14, 15, 17)
    if state != "hover":
        paint(im, shift(g, 0, 1), (255, 255, 255), 0.2)
    paint(im, g, ink, 0.92)
    return im


# ---- The knot -------------------------------------------------------------

def knot(im, cx, cy, size, color=(172, 173, 166)):
    """The triquetra on its ring, size wide, centered on cx, cy: three half
    circles, each over one of the others and under the next."""
    u = size / (2 * math.sqrt(3)) / 1.06
    cy = cy + u * .5
    r, w = math.sqrt(3) * u, u * .34

    def arc(k, a0=0, a1=180, wide=w):
        # Half circle k: its center is 1u from the middle, at 90 + 120k.
        t = math.radians(90 + 120 * k)
        x, y = cx + u * math.cos(t), cy + u * math.sin(t)
        turn = 90 + 120 * k + 90
        def draw(d, q):
            R = r + wide / 2
            d.arc([(x - R) * q, (y - R) * q, (x + R) * q, (y + R) * q],
                  turn + a0, turn + a1, fill=255, width=round(wide * q))
        return mask(im, draw)

    def ring(wide):
        R = u * 1.28 + wide / 2
        return mask(im, lambda d, q: d.ellipse(
            [(cx - R) * q, (cy - R) * q, (cx + R) * q, (cy + R) * q],
            outline=255, width=round(wide * q)))

    def strand(get):
        paint(im, get(w * 1.75), (14, 15, 15), 0.9)
        paint(im, get(w), [round(v * .72) for v in color])
        paint(im, shift(get(w * .5), 0, -1), color)
        paint(im, shift(get(w * .2), 0, -1), [min(255, v + 45) for v in color], .8)

    strand(ring)
    for k in range(3):
        strand(lambda wide, k=k: arc(k, wide=wide))
    strand(lambda wide: arc(0, 42, 78, wide))     # the first over the last


# ---- The emblem -----------------------------------------------------------

EMBLEM = (                # three interlaced strands, in a 1024 square
    ((104, 56), (916, 56), (848, 168), (758, 168), (781, 131), (240, 131),
     (504, 562), (459, 637)),
    ((25, 177), (167, 177), (213, 252), (165, 252), (435, 691), (701, 261),
     (794, 261), (481, 767), (512, 816), (543, 767), (517, 726), (563, 652),
     (588, 691), (859, 252), (325, 252), (279, 177), (998, 177), (512, 968)),
    ((353, 297), (621, 297), (486, 516), (441, 443), (485, 372), (399, 372)))


def emblem(im, cx, cy, size):
    """The mask of the interlaced triangle, size wide, centered on cx, cy."""
    u = size / 973

    def draw(d, k):
        for strand in EMBLEM:
            d.polygon([((cx + (x - 511.5) * u) * k, (cy + (y - 512) * u) * k)
                       for x, y in strand], fill=255)
    return mask(im, draw)


# ---- The logo --------------------------------------------------------------

def logo(im, y, wide=88, color=(232, 226, 208), strands=None, ink=None):
    """The VisiWM logo from visiwm-logo.png, its worn face in color: wide
    across, in the middle of im, centered on y. strands: three colors for the
    emblem's strands. ink: one flat color instead, for a light plate."""
    a = Image.open(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "visiwm-logo.png")).convert("RGBA")
    a = a.crop(a.getchannel("A").getbbox())
    face = np.asarray(a.convert("L"), float)[..., None] / 225
    tone = np.ones(face.shape[:2] + (3,)) * color
    if strands:
        mark = a.width * .283
        for strand, c in zip(EMBLEM, strands):
            m = Image.new("L", a.size)
            ImageDraw.Draw(m).polygon([((x - 25) / 973 * mark, (y1 - 177) / 791 * a.height)
                                       for x, y1 in strand], fill=255)
            tone[np.asarray(m.filter(ImageFilter.MaxFilter(9))) > 127] = c
    rgb = np.ones_like(tone) * ink if ink else np.clip(tone * face, 0, 255)
    b = Image.fromarray(rgb.round().astype(np.uint8), "RGB").convert("RGBA")
    b.putalpha(a.getchannel("A"))
    b = b.convert("RGBa").resize((wide * S, round(wide * S * a.height / a.width)),
                                 Image.LANCZOS).convert("RGBA")
    top = Image.new("RGBA", im.size)
    top.paste(b, ((im.width - b.width) // 2, round(y * S - b.height / 2)))
    im.alpha_composite(top)


def even(im):
    """im with each row in its own average color, so a strip cut from it can
    be drawn out sideways (Fill "Center") without its texture smearing."""
    a = np.asarray(im.convert("RGB"), float).mean(1, keepdims=True)
    a = np.broadcast_to(a, (im.height, im.width, 3))
    return Image.fromarray(a.round().astype(np.uint8), "RGB").convert("RGBA")


def ends(im, worn, n):
    """Copy the n at each end from worn, im with marks that mustn't stretch."""
    for x in (0, im.width - n * S):
        part = worn.crop((x, 0, x + n * S, im.height))
        im.paste(part, (x, 0))
