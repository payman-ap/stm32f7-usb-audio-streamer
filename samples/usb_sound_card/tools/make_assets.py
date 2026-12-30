"""Draws the icons and font as 8-bit opacity maps and writes Src/assets.c.

Font: DejaVu Sans (free licence), taken from the matplotlib package.
Usage: python tools/make_assets.py
"""
from pathlib import Path

import matplotlib
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
FONTS = Path(matplotlib.get_data_path()) / "fonts" / "ttf"
S = 8  # drawn 8 times larger, then reduced, for smooth edges


def canvas(n):
    im = Image.new("L", (n * S, n * S), 0)
    return im, ImageDraw.Draw(im)


def shrink(im):
    return im.resize((im.width // S, im.height // S), Image.Resampling.BOX)


def p(*v):
    return [round(x * S) for x in v]


def disc(r):
    im, d = canvas(2 * r)
    d.ellipse([0, 0, im.width - 1, im.height - 1], fill=255)
    return shrink(im)


def slash(d):
    # A gap around the line separates it from the icon
    d.line(p(5, 5, 23, 23), fill=0, width=6 * S)
    d.line(p(5, 5, 23, 23), fill=255, width=round(2.4 * S))
    for c in (5, 23):
        d.ellipse(p(c - 1.2, c - 1.2, c + 1.2, c + 1.2), fill=255)


def speaker(muted):
    im, d = canvas(28)
    d.rounded_rectangle(p(3, 10, 9, 18), S, fill=255)
    d.polygon(p(7, 10.5, 14, 4.5, 14, 23.5, 7, 17.5), fill=255)
    for r in (4.5, 9):
        d.arc(p(14.5 - r, 14 - r, 14.5 + r, 14 + r), -48, 48, fill=255, width=round(2.2 * S))
    if muted:
        slash(d)
    return shrink(im)


def mic(muted):
    im, d = canvas(28)
    d.rounded_rectangle(p(10, 3, 18, 17), 4 * S, fill=255)
    d.arc(p(6.5, 5.5, 21.5, 20.5), 0, 180, fill=255, width=round(2.2 * S))
    d.line(p(14, 20, 14, 24), fill=255, width=round(2.2 * S))
    d.rounded_rectangle(p(9.5, 23, 18.5, 25.2), S, fill=255)
    if muted:
        slash(d)
    return shrink(im)


def sign(plus):
    im, d = canvas(20)
    d.rounded_rectangle(p(3, 8.7, 17, 11.3), round(1.3 * S), fill=255)
    if plus:
        d.rounded_rectangle(p(8.7, 3, 11.3, 17), round(1.3 * S), fill=255)
    return shrink(im)


def media(kind):
    im, d = canvas(28)
    if kind == "play":  # play and pause in one icon
        d.polygon(p(4, 6, 14, 14, 4, 22), fill=255)
        for x in (17, 22):
            d.rounded_rectangle(p(x, 6, x + 3, 22), S, fill=255)
    elif kind in ("next", "previous"):
        d.polygon(p(5, 6, 13, 14, 5, 22), fill=255)
        d.polygon(p(12, 6, 20, 14, 12, 22), fill=255)
        d.rounded_rectangle(p(20.5, 6, 23.5, 22), S, fill=255)
        if kind == "previous":
            im = im.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
    else:  # volume: loudspeaker with plus or minus
        d.rounded_rectangle(p(2, 10, 7, 18), S, fill=255)
        d.polygon(p(5, 10.5, 12, 5, 12, 23, 5, 17.5), fill=255)
        d.rounded_rectangle(p(16, 12.8, 26, 15.2), S, fill=255)
        if kind == "louder":
            d.rounded_rectangle(p(19.8, 9, 22.2, 19), S, fill=255)
    return shrink(im)


out = ["/* Made by tools/make_assets.py: do not edit. Font: DejaVu Sans. */",
       '#include "assets.h"', ""]


def data(name, raw):
    out.append(f"static const uint8_t {name}[] = {{")
    out.extend("  " + ",".join(map(str, raw[i:i + 24])) + "," for i in range(0, len(raw), 24))
    out.append("};")


masks = {"disc_26": disc(26), "disc_20": disc(20), "disc_10": disc(10), "disc_7": disc(7),
         "disc_3": disc(3), "icon_speaker": speaker(False), "icon_speaker_off": speaker(True),
         "icon_mic": mic(False), "icon_mic_off": mic(True), "icon_plus": sign(True),
         "icon_minus": sign(False),
         "icon_play": media("play"), "icon_next": media("next"),
         "icon_previous": media("previous"), "icon_louder": media("louder"),
         "icon_quieter": media("quieter")}
for name, im in masks.items():
    data(name + "_px", im.tobytes())
    out.append(f"const mask_t {name} = {{{im.width}, {im.height}, {name}_px}};\n")

for name, file, size in (("font_small", "DejaVuSans.ttf", 11),
                         ("font_medium", "DejaVuSans-Bold.ttf", 13),
                         ("font_large", "DejaVuSans-Bold.ttf", 19)):
    f = ImageFont.truetype(str(FONTS / file), size)
    ascent, descent = f.getmetrics()
    height, raw, glyphs = ascent + descent, bytearray(), []
    for c in map(chr, range(32, 127)):
        left, _, right, _ = f.getbbox(c)
        left, w = min(left, 0), max(right, 1) - min(left, 0)
        im = Image.new("L", (w, height), 0)
        ImageDraw.Draw(im).text((-left, 0), c, font=f, fill=255)
        glyphs.append(f"{{{len(raw)},{w},{round(f.getlength(c))}}}")
        raw += im.tobytes()
    data(name + "_px", raw)
    out.append(f"static const glyph_t {name}_glyphs[] = {{{','.join(glyphs)}}};")
    out.append(f"const font_t {name} = {{{height}, {name}_glyphs, {name}_px}};\n")

(ROOT / "Src/assets.c").write_text("\n".join(out) + "\n", newline="\n")
