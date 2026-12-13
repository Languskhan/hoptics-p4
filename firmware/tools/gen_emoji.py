#!/usr/bin/env python3
"""Build the emoji pack embedded in the firmware from Noto Emoji PNGs (Apache-2.0, googlefonts/noto-emoji 2D/png/72).
Single-codepoint emoji only (>= U+203C). Format (little endian):
  'HXEM' u32 count, u16 size, u16 0, then count x u32 codepoint (sorted), then count x RGB565A8 images
  (size*size RGB565, then size*size alpha), which LVGL 9 draws directly."""
import sys, os, re, struct
from PIL import Image
src, out, size = sys.argv[1], sys.argv[2], int(sys.argv[3])
cps = []
for f in os.listdir(src):
    m = re.fullmatch(r'emoji_u([0-9a-f]+)\.png', f)
    if m:
        c = int(m.group(1), 16)
        if 0x203C <= c <= 0x3299 or 0x1F000 <= c <= 0x1FAFF: cps.append(c)
cps.sort()
blob = bytearray(b'HXEM' + struct.pack('<IHH', len(cps), size, 0) + b''.join(struct.pack('<I', c) for c in cps))
for c in cps:
    im = Image.open(os.path.join(src, 'emoji_u%x.png' % c)).convert('RGBA')
    w, h = im.size; s = max(w, h)
    sq = Image.new('RGBA', (s, s), (0, 0, 0, 0)); sq.paste(im, ((s - w) // 2, (s - h) // 2))
    sq = sq.resize((size, size), Image.LANCZOS)
    px = sq.load(); rgb = bytearray(); a = bytearray()
    for y in range(size):
        for x in range(size):
            r, g, b, al = px[x, y]
            rgb += struct.pack('<H', ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); a.append(al)
    blob += rgb + a
open(out, 'wb').write(blob)
print(len(cps), 'emoji,', len(blob), 'bytes')
