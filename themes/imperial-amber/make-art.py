#!/usr/bin/env python3
"""Draws Imperial Amber's pictures. Run it in any folder; it writes next to
itself. Needs Pillow. Everything is 2x art (ImageScale = "2"), and the sizes
here must match theme.conf.

source/logo.png is the InvisiWM logo."""
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw

HERE = Path(__file__).resolve().parent
S = 2                   # the art's scale
AA = 4                  # drawn this much bigger still, then shrunk

CREAM = (240, 229, 204)
AMBER = (232, 161, 58)
ORANGE = (224, 128, 52)
TAN = (190, 146, 98)
STEEL = (72, 104, 138)
RUBY = (208, 74, 48)
INK = (18, 22, 27)

BAR = 40                # titlebar height
ROUND = 8               # corner radius of windows, menus and dialogs
FOOT = ROUND            # bottom edge, as tall as its corners are round
CELL = 40               # the logo's cell at the titlebar's left
SYSBAR, STEP = 56, 6    # systembar height, and how far its left part rises
LIP = 292               # where the raised part ends, just past four workspaces


def canvas(w, h):
    return Image.new("RGBA", (round(w * S * AA), round(h * S * AA)))


def shrink(im):
    # Premultiplied, so clear pixels don't darken the edges.
    return im.convert("RGBa").resize(
        (im.width // AA, im.height // AA), Image.BOX).convert("RGBA")


def px(*v):
    return [round(x * S * AA) for x in v]


def save(im, name):
    im.save(HERE / name, optimize=True)


def gradient(w, h, top, bottom):
    im = Image.new("RGBA", (1, h))
    for y in range(h):
        t = y / max(1, h - 1)
        im.putpixel((0, y), tuple(
            round(a + (b - a) * t) for a, b in zip(top, bottom)) + (255,))
    return im.resize((w, h))


def logo(size, dim=1.0):
    """The logo, size logical pixels wide, its bands cream and amber."""
    src = Image.open(HERE / "source/logo.png").convert("RGBA")
    solid = src.getchannel("A").point(lambda a: 255 if a > 127 else 0)
    out = Image.new("RGBA", src.size)
    # A point inside each band that is separate from the others.
    for seed, ink in ((300, 90), AMBER), ((100, 200), CREAM), ((560, 330), AMBER):
        band = solid.copy()
        ImageDraw.floodfill(band, seed, 128)
        band = band.point(lambda a: 255 if a == 128 else 0)
        out.paste(tuple(round(c * dim) for c in ink) + (255,), (0, 0), band)
    out = out.crop(out.getbbox())
    w = round(size * S)
    return out.convert("RGBa").resize(
        (w, round(w * out.height / out.width)), Image.LANCZOS).convert("RGBA")


def place(im, art, cx, cy):
    im.alpha_composite(art, (round(cx * S - art.width / 2),
                             round(cy * S - art.height / 2)))


# --- windows

LOOKS = {               # titlebar top and bottom, outline, seam, logo strength
    "focused": ((40, 55, 70), (29, 41, 53), (70, 97, 122), (52, 73, 92), 1.0),
    "unfocused": ((27, 35, 43), (22, 29, 36), (46, 60, 74), (36, 47, 58), .55),
    "attention": ((82, 58, 26), (54, 40, 22), AMBER, (150, 104, 40), 1.0),
}


def frame(look, square=False):
    top, bottom, line, seam, dim = LOOKS[look]
    w, h = CELL + 8 + 12, BAR + 8 + (0 if square else FOOT)
    big = canvas(w, h)
    big.paste(gradient(big.width, px(BAR)[0], top, bottom), (0, 0))
    d = ImageDraw.Draw(big)
    d.rectangle(px(0, BAR) + [big.width, big.height], fill=(14, 19, 24, 255))
    d.rectangle([0, px(BAR - 1)[0], big.width, px(BAR)[0] - 1], fill=seam + (255,))
    if not square:
        shape = Image.new("L", big.size)
        m = ImageDraw.Draw(shape)
        m.rounded_rectangle([0, 0, big.width - 1, big.height - 1], px(FOOT)[0], fill=255)
        # The outline goes over everything, inside the rounded shape.
        d.rounded_rectangle([0, 0, big.width - 1, big.height - 1], px(FOOT)[0],
                            outline=line + (255,), width=px(1)[0])
        big.putalpha(shape)
    im = shrink(big)
    place(im, logo(21, dim), CELL / 2 + 3, BAR / 2 + 1)
    return im


def tab(fill, line):
    """Behind the title: a faint lit panel on an amber underline."""
    big = canvas(28, BAR)
    if fill:
        big.paste(gradient(big.width, big.height, fill[0], fill[1]), (0, 0))
        big.putalpha(Image.linear_gradient("L").resize(big.size).point(
            lambda v: round(v * fill[2] / 255)))
    if line:
        ImageDraw.Draw(big).rectangle(
            [0, px(BAR - 2)[0], big.width, big.height], fill=line + (255,))
    return shrink(big)


# --- buttons

def button(ink, glyph=None, light=1.0, size=16):
    big = canvas(size, size)
    d = ImageDraw.Draw(big)
    c = tuple(min(255, round(v * light)) for v in ink)
    d.ellipse(px(.5, .5, size - .5, size - .5), fill=c + (255,))
    if glyph:
        g, wide = INK + (255,), px(1.5)[0]
        if glyph == "close":
            d.line(px(5.2, 5.2, 10.8, 10.8), fill=g, width=wide)
            d.line(px(10.8, 5.2, 5.2, 10.8), fill=g, width=wide)
        elif glyph == "min":
            d.line(px(4.6, 8, 11.4, 8), fill=g, width=wide)
        elif glyph == "max":
            d.rectangle(px(5, 5, 11, 11), outline=g, width=wide)
        else:           # restore
            d.rectangle(px(6.6, 4.4, 11.6, 9.4), outline=g, width=px(1.2)[0])
            d.rectangle(px(4.4, 6.6, 9.4, 11.6), fill=c + (255,), outline=g,
                        width=px(1.2)[0])
    return shrink(big)


def buttons():
    for name, ink, over in (("min", TAN, TAN), ("max", ORANGE, ORANGE),
                            ("close", STEEL, RUBY)):
        dull = tuple(round(v * .45 + 24) for v in ink)
        save(button(ink), f"{name}-normal.png")
        save(button(over, name, 1.15), f"{name}-hover.png")
        save(button(over, name, .8), f"{name}-pressed.png")
        save(button(dull), f"{name}-unfocused.png")
    dull = tuple(round(v * .45 + 24) for v in ORANGE)
    six = [button(ORANGE), button(ORANGE, "restore", 1.15),
           button(ORANGE, "restore", .8), button(dull),
           button(ORANGE, "restore", 1.15), button(ORANGE, "restore", .8)]
    strip = Image.new("RGBA", (sum(b.width for b in six), six[0].height))
    for i, b in enumerate(six):
        strip.paste(b, (i * b.width, 0))
    save(strip, "restore-strip.png")


# --- menus

def selected():
    big = canvas(20, 32)
    big.paste(gradient(big.width, big.height, (244, 172, 66), (228, 152, 48)), (0, 0))
    shape = Image.new("L", big.size)
    ImageDraw.Draw(shape).rounded_rectangle(
        [0, 0, big.width - 1, big.height - 1], px(5)[0], fill=255)
    big.putalpha(shape)
    return shrink(big)


def box(size, fill, line, radius, wide=1):
    """A plain rounded box with an outline."""
    big = canvas(size, size)
    ImageDraw.Draw(big).rounded_rectangle(
        [0, 0, big.width - 1, big.height - 1], px(radius)[0],
        fill=fill, outline=line + (255,), width=px(wide)[0])
    return shrink(big)


def menu_title():
    """Only the logo's cell."""
    im = Image.new("RGBA", (60 * S, 45 * S))
    place(im, logo(28), 27, 22)
    return im


# --- systembar

def sysbar():
    w = LIP + 24
    big = canvas(w, SYSBAR)
    edge = [(0, 0), (LIP - 14, 0), (LIP - 14 + STEP, STEP), (w, STEP)]
    pts = [tuple(px(*p)) for p in edge]
    shape = Image.new("L", big.size)
    ImageDraw.Draw(shape).polygon(
        pts + [(big.width, big.height), (0, big.height)], fill=255)
    big.paste(gradient(big.width, big.height, (31, 34, 38), (20, 22, 25)), (0, 0), shape)
    line = Image.new("L", big.size)
    ImageDraw.Draw(line).line(pts, fill=255, width=px(2)[0], joint="curve")
    big.paste((74, 96, 116, 255), (0, 0), Image.composite(
        line, Image.new("L", big.size), shape))
    return shrink(big)


def start(hover):
    im = Image.new("RGBA", (70 * S, 40 * S))
    if hover:
        d = ImageDraw.Draw(im)
        d.rounded_rectangle([0, 0, im.width - 1, im.height - 1], 5 * S,
                            fill=AMBER + (38,))
    place(im, logo(34), 25, 20.5)
    return im


def pane(fill, line, underline=False):
    big = canvas(24, 40)
    d = ImageDraw.Draw(big)
    box = [0, 0, big.width - 1, big.height - 1]
    d.rounded_rectangle(box, px(5)[0], fill=fill, outline=line, width=px(1)[0])
    if underline:
        glow = Image.new("RGBA", big.size)
        ImageDraw.Draw(glow).rounded_rectangle(box, px(5)[0], fill=AMBER + (255,))
        glow.paste((0, 0, 0, 0), (0, 0, big.width, px(38)[0]))
        big.alpha_composite(glow)
    return shrink(big)


def tile(top, bottom, edge, light, dark):
    """A workspace's button: a small tile in the middle of the bar's height,
    top to bottom in colour, with a 1 px inner bevel. light is the bevel's
    upper edge and dark its lower one; swap them and the tile is sunken."""
    w, h, size, r = 30, 40, 28, 7
    x, y = (w - size) / 2, (h - size) / 2
    big = canvas(w, h)

    def shape(inset, dy=0):
        m = Image.new("L", big.size)
        ImageDraw.Draw(m).rounded_rectangle(
            [v - (i > 1) for i, v in enumerate(px(
                x + inset, y + inset + dy, x + size - inset, y + size - inset + dy))],
            px(r - inset)[0], fill=255)
        return m

    def paint(colour, mask):
        layer = Image.new("RGBA", big.size, colour[:3] + (0,))
        layer.putalpha(mask.point(lambda a: a * colour[3] // 255))
        big.alpha_composite(layer)

    paint(edge, shape(0))
    inner = shape(1)
    face = Image.new("RGBA", big.size)
    face.paste(gradient(big.width, px(size)[0], top, bottom), (0, px(y)[0]))
    big.paste(face, (0, 0), inner)
    paint(light, ImageChops.subtract(inner, shape(1, 1)))
    paint(dark, ImageChops.subtract(inner, shape(1, -1)))
    return shrink(big)


def main():
    for look in LOOKS:
        save(frame(look), f"frame-{look}.png")
        save(frame(look, square=True), f"frame-max-{look}.png")
    save(tab(((58, 78, 98), (58, 78, 98), 150), AMBER), "title-focused.png")
    save(tab(None, None), "title-unfocused.png")
    save(tab(((120, 84, 34), (120, 84, 34), 150), (255, 190, 90)), "title-attention.png")
    buttons()
    save(selected(), "selected.png")
    save(menu_title(), "menu-title.png")
    save(box(28, (16, 22, 28, 250), (61, 82, 102), ROUND), "popup.png")
    save(box(20, (10, 14, 18, 255), (138, 109, 59), 5), "input.png")
    save(box(20, (29, 41, 53, 255), (70, 97, 122), 4), "cell.png")
    save(box(20, AMBER + (255,), (255, 215, 150), 4), "cell-current.png")
    save(sysbar(), "bar.png")
    save(start(False), "bar-start.png")
    save(start(True), "bar-start-hover.png")
    save(pane((26, 30, 34, 255), (58, 66, 74, 255)), "bar-task.png")
    save(pane((40, 46, 52, 255), (96, 108, 120, 255)), "bar-task-hover.png")
    save(pane((38, 40, 42, 255), (92, 84, 70, 255), True), "bar-task-focused.png")
    save(tile((17, 19, 22), (27, 30, 34), (52, 60, 68, 255),
              (0, 0, 0, 150), (255, 255, 255, 22)), "bar-workspace.png")
    save(tile((52, 58, 65), (35, 40, 45), (150, 118, 74, 255),
              (255, 255, 255, 46), (0, 0, 0, 90)), "bar-workspace-hover.png")
    save(tile((246, 186, 92), (214, 134, 42), (112, 66, 18, 255),
              (255, 240, 205, 190), (120, 62, 10, 120)), "bar-workspace-current.png")
    save(tile((255, 204, 120), (230, 152, 58), (140, 86, 28, 255),
              (255, 248, 225, 210), (120, 62, 10, 100)),
         "bar-workspace-current-hover.png")


if __name__ == "__main__":
    main()
