#!/usr/bin/env python3
"""Draws the start-up splash's words (main/splash_text.h) from Montserrat (SIL OFL), two pixels to a byte.
   gen_splash_text.py FOLDER_WITH_THE_TTFS > main/splash_text.h     (Montserrat-Bold.ttf, Montserrat-Medium.ttf; needs Pillow)"""
import sys
from PIL import Image, ImageDraw, ImageFont

D = sys.argv[1]
bold, big, small = (ImageFont.truetype(f"{D}/Montserrat-{n}.ttf", s) for n, s in (("Bold", 86), ("Bold", 61), ("Medium", 30)))


def mask(name, font, s):
    x0, y0, x1, y1 = font.getbbox(s, anchor="ls")
    x1 += (x1 - x0) & 1  # whole bytes
    im = Image.new("L", (x1 - x0, y1 - y0))
    ImageDraw.Draw(im).text((-x0, -y0), s, 255, font, anchor="ls")
    d = [(v + 8) // 17 for v in im.tobytes()]
    print(f"static const uint8_t {name}_px[] = {{ // {s}")
    b = [str(d[i] << 4 | d[i + 1]) for i in range(0, len(d), 2)]
    for k in range(0, len(b), 40):
        print(",".join(b[k:k + 40]) + ",")
    print("};")
    return f"{{{name}_px, {im.width}, {im.height}, {x0}, {y0}, {font.getlength(s):.2f}f}}"


print("// The start-up splash's words, made by tools/gen_splash_text.py from Montserrat (SIL OFL). Don't edit.")
print("#pragma once\n#include <stdint.h>")
print("typedef struct { const uint8_t *px; int w, h, dx, dy; float adv; } splash_text_t;   // 4 bits a pixel; dx, dy: from the pen, on the baseline")
seen = {c: mask("kGlyph" + c, bold, c) for c in "HOPTICS4"}
print("static const splash_text_t kWord[] = {\n    " + ",\n    ".join(seen[c] for c in "HOPTICSP4") + "};")
for n, f, s in (("kBig", big, "HOPTICS"), ("kTag", small, "mesh, made visible"), ("kStarting", small, "Starting Hoptics")):
    t = mask(n + "Mask", f, s)
    print(f"static const splash_text_t {n} = {t};")
