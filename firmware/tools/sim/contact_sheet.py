"""Contact sheets for the simulator output: one per theme (every shot, labelled) plus one per shot name across themes.
Usage: python3 -I contact_sheet.py OUTDIR"""
import os, re, sys
from PIL import Image, ImageDraw
out = sys.argv[1]
shots = {}
for f in sorted(os.listdir(out)):
    m = re.fullmatch(r't(\d)_(.+)\.png', f)
    if m: shots.setdefault(m.group(1), []).append((m.group(2), f))
TW, TH, COLS = 341, 200, 4
def sheet(items, path):
    rows = (len(items) + COLS - 1) // COLS
    im = Image.new('RGB', (COLS * TW, rows * (TH + 16)), (24, 24, 24)); d = ImageDraw.Draw(im)
    for i, (label, f) in enumerate(items):
        x, y = (i % COLS) * TW, (i // COLS) * (TH + 16)
        im.paste(Image.open(os.path.join(out, f)).convert('RGB').resize((TW - 2, TH), Image.LANCZOS), (x + 1, y + 16))
        d.text((x + 4, y + 2), label, fill=(230, 230, 230))
    im.save(path)
names = ['Hoptics', 'Plain', '8-Bit', 'Containment', 'Terminal', 'Rainbow', 'Waifu', 'Field Ops', 'Bunker', 'Bluffman',
         'Night red', 'Amber CRT', 'Dracula', 'Waterfall', 'E-paper']   # main/theme_list.h's order
for t, items in sorted(shots.items()):
    sheet([(f'{names[int(t)]}: {n}', f) for n, f in items], os.path.join(out, f'contact_sheet_t{t}.png'))
# all themes side by side for the page shots (rows = shots, columns = themes)
by = {}
for t, items in shots.items():
    for n, f in items: by.setdefault(n, {})[t] = f
allth = sorted(shots)
if allth:
    global_cols = len(allth)
    rows = sorted(by)
    im = Image.new('RGB', (global_cols * TW, len(rows) * (TH + 16)), (24, 24, 24)); d = ImageDraw.Draw(im)
    for r, n in enumerate(rows):
        for c, t in enumerate(allth):
            if t in by[n]:
                im.paste(Image.open(os.path.join(out, by[n][t])).convert('RGB').resize((TW - 2, TH), Image.LANCZOS), (c * TW + 1, r * (TH + 16) + 16))
            d.text((c * TW + 4, r * (TH + 16) + 2), f'{names[int(t)]}: {n}', fill=(230, 230, 230))
    im.save(os.path.join(out, 'contact_sheet.png'))
print('contact sheets written to', out)
