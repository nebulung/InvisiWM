#!/usr/bin/env python3
"""Draws DieHard4's pictures. Run it in any folder; it writes next to itself.
Needs Pillow. Everything is 2x art (ImageScale = "2"), and the sizes here must
match theme.conf. Colours and shapes are those of DieHard4 for Cinnamon."""
from pathlib import Path

from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
S = 2                   # the art's scale
AA = 8                  # drawn this much bigger still, then shrunk

NAVY = (13, 21, 29)     # windows, menus, the bar
CONTROL = (26, 39, 51)  # buttons
WELL = (12, 17, 24)     # text fields, workspaces
ORANGE = (159, 68, 13)
BRIGHT = (184, 84, 24)  # orange under the pointer
ALERT = (240, 74, 80)   # a window that wants attention
TEXT = (164, 168, 172)
WHITE = (255, 255, 255)

STRIPE = 18             # a window's stripe
MENU_STRIPE = 8         # a menu's
GAP = 2                 # clear, between the stripe and the rest
R = 4                   # corner radius of everything
BAR = 40                # systembar height


def canvas(w, h):
    im = Image.new("RGBA", (w * S * AA, h * S * AA))
    return im, ImageDraw.Draw(im)


def px(*v):
    return [round(x * S * AA) for x in v]


def box(x, y, w, h):
    """Pillow's boxes include their last pixel."""
    a, b, c, d = px(x, y, x + w, y + h)
    return [a, b, c - 1, d - 1]


def save(im, name):
    # Premultiplied, so clear pixels don't darken the edges.
    im = im.convert("RGBa").resize(
        (im.width // AA, im.height // AA), Image.BOX).convert("RGBA")
    im.save(HERE / name, optimize=True)


def frame(colour, name, stripe=STRIPE):
    """The stripe with its 45 degree foot, a clear gap, then the window."""
    left = stripe + GAP
    w, h = left + 22, 40
    im, d = canvas(w, h)
    d.rounded_rectangle(box(0, 0, stripe, h), px(R)[0], fill=colour,
                        corners=(True, False, False, False))
    # The cut: from the stripe's left edge down to its bottom right corner.
    d.polygon([tuple(px(0, h - stripe)), tuple(px(stripe, h)), tuple(px(0, h))],
              fill=(0, 0, 0, 0))
    d.rounded_rectangle(box(left, 0, w - left, h), px(R)[0], fill=NAVY,
                        corners=(False, True, True, False))
    save(im, name)


def plain(name):
    im, d = canvas(12, 12)
    d.rectangle(box(0, 0, 12, 12), fill=NAVY)
    save(im, name)


def button(glyph, back, ink, name):
    im, d = canvas(22, 18)
    d.rounded_rectangle(box(0, 0, 22, 18), px(R)[0], fill=back)

    def outline(x, y, w, h, top=1):
        d.rectangle(box(x, y, w, h), fill=ink)
        d.rectangle(box(x + 1, y + top, w - 2, h - top - 1), fill=back)

    if glyph == "close":
        for a, b in ((7.5, 14.5), (14.5, 7.5)):
            d.line(px(a, 5.5, b, 12.5), fill=ink, width=px(1.6)[0])
    elif glyph == "max":
        outline(7, 5, 8, 8, top=2)
    elif glyph == "restore":
        outline(9, 4, 7, 6)
        d.rectangle(box(6, 7, 7, 6), fill=back)
        outline(6, 7, 7, 6)
    else:
        d.rectangle(box(7, 11, 8, 2), fill=ink)
    save(im, name)


def start(back, ink, name):
    """The start button: nine squares, as in the theme's thumbnail."""
    im, d = canvas(BAR, BAR)
    d.rectangle(box(0, 0, BAR, BAR), fill=back)
    for i in range(3):
        for j in range(3):
            d.rectangle(box(12 + 6 * i, 12 + 6 * j, 4, 4), fill=ink)
    save(im, name)


def workspace(back, name):
    """A small tile in the middle of the bar's height."""
    im, d = canvas(24, BAR)
    d.rounded_rectangle(box(0, 8, 24, 24), px(R)[0], fill=back)
    save(im, name)


def task(back, name):
    """The focused window's button, on its orange line."""
    im, d = canvas(12, BAR)
    d.rectangle(box(0, 0, 12, BAR), fill=back)
    d.rectangle(box(0, BAR - 2, 12, 2), fill=ORANGE)
    save(im, name)


def main():
    frame(ORANGE, "frame.png")
    frame(ALERT, "frame-attention.png")
    frame(ORANGE, "menu.png", MENU_STRIPE)
    plain("frame-max.png")
    for glyph in "close", "max", "restore", "min":
        button(glyph, CONTROL, TEXT, f"{glyph}-normal.png")
        button(glyph, ORANGE, WHITE, f"{glyph}-hover.png")
    start(CONTROL, TEXT, "bar-start.png")
    start(ORANGE, WHITE, "bar-start-hover.png")
    workspace(WELL, "bar-workspace.png")
    workspace(CONTROL, "bar-workspace-hover.png")
    workspace(ORANGE, "bar-workspace-current.png")
    workspace(BRIGHT, "bar-workspace-current-hover.png")
    task(CONTROL, "bar-task-focused.png")


if __name__ == "__main__":
    main()
