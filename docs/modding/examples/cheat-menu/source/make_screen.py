"""make_screen.py: writes the cheats' screen, layers/base/files/LayoutData/CheatMenu.arc, in the look of Nebula's settings
menu: its pictures (timg/) and its layout.

    python -X utf8 source/make_screen.py

Needs Pillow. The colours are the settings menu's (native/petari/src/Game/Screen/NebulaSettingsMenu.cpp).
"""
import json
import os

from PIL import Image, ImageDraw

ARCHIVE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../layers/base/files/LayoutData/CheatMenu.arc")
INK, SUB, ACCENT, OFF = "4a5274ff", "737b9aff", "2f6fd0ff", "a9b1c8ff"
PANEL_W, PANEL_H, SHADOW, ROW_W, ROW_H = 600, 428, 6, 556, 26


def rgba(c):
    return tuple(int(c[i:i + 2], 16) for i in (0, 2, 4, 6))


def box(w, h, r, fill, ring=None, ring_w=0, edge=None, drop=0, scale=3, shadow=0):
    """A rounded box, `scale` pixels a unit, drawn four times as large and made smaller for smooth corners."""
    s = scale * 4
    im = Image.new("RGBA", (round((w + shadow * 2) * s), round((h + shadow * 2) * s)), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)

    def rounded(x, y, width, height, radius, c):
        d.rounded_rectangle([x * s, y * s, (x + width) * s - 1, (y + height) * s - 1], radius * s, fill=rgba(c))

    face = h - drop
    if shadow:
        rounded(shadow + 3, shadow + 4, w, h, r, "00000050")
    if edge:
        rounded(shadow, shadow + drop, w, face, r, edge)
    rounded(shadow, shadow, w, face, r, ring or fill)
    if ring:
        rounded(shadow + ring_w, shadow + ring_w, w - 2 * ring_w, face - 2 * ring_w, max(r - ring_w, 1), fill)
    return im.resize((im.width // 4, im.height // 4), Image.LANCZOS)


def arrow(way):
    """A setting's arrow button; `way` -1 left, 1 right."""
    s = 6
    im = box(36, 21, 6, "E4F6FFFF", "5CC4F0FF", 2, "3E86C8FF", 1.5, s)
    big = Image.new("RGBA", (im.width * 4, im.height * 4), (0, 0, 0, 0))
    cx, cy, k = 18 * s, 9.75 * s, 4.6 * s
    back, tip = cx - way * k * 0.8, cx + way * k * 0.9
    ImageDraw.Draw(big).polygon([(back * 4, (cy - k) * 4), (back * 4, (cy + k) * 4), (tip * 4, cy * 4)], fill=rgba(ACCENT))
    im.alpha_composite(big.resize(im.size, Image.LANCZOS))
    return im


def picture(name, texture, x, y, w, h, **more):
    return dict(name=name, type="picture", position=[x, y], size=[w, h], texture=texture, **more)


def text(name, x, y, w, h, words, size, place, colour, length, **more):
    return dict(name=name, type="text", position=[x, y], size=[w, h], text=words, length=length, font="MessageFont26",
                font_size=size, place=place, colour=colour, **more)


def row(i):
    setting = [picture(f"Left{i}", "ArrowL", 116, 0, 36, 21), picture(f"Right{i}", "ArrowR", 252, 0, 36, 21),
               text(f"On{i}", 184, 0, 96, 24, " ", 15.5, "center", ACCENT, 16),
               text(f"Value{i}", 184, 0, 96, 24, " ", 15.5, "center", INK, 16)]
    return dict(name=f"Row{i}", type="pane", position=[0, 155 - i * 29], visible=False, children=[
        picture(f"Back{i}", "Row", 0, 0, ROW_W, ROW_H), picture(f"Focus{i}", "Focus", 0, 0, ROW_W, ROW_H, visible=False),
        text(f"Name{i}", -264, 0, 340, 24, " ", 16, "left", INK, 48, anchor="left"),
        text(f"Dim{i}", -264, 0, 340, 24, " ", 16, "left", OFF, 48, anchor="left", visible=False),
        dict(name=f"Set{i}", type="pane", position=[0, 0], visible=False, children=setting)])


def main():
    pictures = {
        "Panel": box(PANEL_W, PANEL_H, 24, "C8DCF5FF", "FFFFFFFF", 6.4, shadow=SHADOW),
        "Row": box(ROW_W, ROW_H, 8, "FFFFFFB4"),
        "Focus": box(ROW_W, ROW_H, 8, "FFFFFFFF", "7EC8F4FF", 2.4),
        "ArrowL": arrow(-1),
        "ArrowR": arrow(1),
    }
    os.makedirs(os.path.join(ARCHIVE, "timg"), exist_ok=True)
    for name, im in pictures.items():
        im.save(os.path.join(ARCHIVE, "timg", name + ".png"), optimize=True)
    hint = "A: Choose     Left / Right: Change     B: Back     Start: Close"
    panes = [dict(name="Dim", type="picture", position=[0, 0], size=[1400, 480], colour="00000060"),
             picture("Panel", "Panel", 0, 0, PANEL_W + 2 * SHADOW, PANEL_H + 2 * SHADOW),
             text("Title", -272, 186, 400, 28, "Cheats", 21, "left", INK, 32, anchor="left"),
             *[row(i) for i in range(11)],
             text("About", -272, -161, 544, 20, " ", 12.5, "left", SUB, 110, anchor="left"),
             text("Hint", -272, -182, 544, 20, hint, 12.5, "left", SUB, 96, anchor="left")]
    with open(os.path.join(ARCHIVE, "CheatMenu.layout.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(dict(size=[608, 456], panes=panes), f, indent=1)
        f.write("\n")


main()
