#!/usr/bin/env python3
"""The themes' pictures for the P4: Hoptics-MC's 960x540 art (its assets/themes/tv) as 640x368 JPEGs in main/themes.
The P4 decodes them on its JPEG hardware and scales them to its 1024x600 screen.

usage: make_theme_art.py HOPTICS_MC_FOLDER      Needs Pillow.
"""
import pathlib
import sys
from PIL import Image

NAMES = "8bit containment terminal rainbow waifu fieldops bunker bluffman amber dracula waterfall".split()
src = pathlib.Path(sys.argv[1]) / "assets/themes/tv"
out = pathlib.Path(__file__).resolve().parent.parent / "main/themes"
out.mkdir(exist_ok=True)
for n in NAMES:
    im = Image.open(src / f"{n}.png").convert("RGB")
    w = round(im.height * 1024 / 600)                    # the screen's shape: a little off each side
    x = {"8bit": 0, "bluffman": 0, "waifu": im.width - w}.get(n, (im.width - w) // 2)
    im = im.crop((x, 0, x + w, im.height)).resize((640, 368), Image.LANCZOS)
    im.save(out / f"th_{n}.jpg", quality=60, optimize=True, progressive=False, subsampling=2)
