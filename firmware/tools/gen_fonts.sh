#!/bin/sh
# Extra glyphs for the built-in Montserrat: accents, curly quotes, dashes, symbols. Needs: npm i lv_font_conv@1.5.3
# Symbols Montserrat lacks (infinity, maths, shapes, stars, notes) come from DejaVu Sans (free licence: fonts/LICENSE.dejavu).
# Nothing here overlaps the colour emoji pack except the diagonal arrows, which read better in the text colour.
set -e
FONT=deps/lvgl__lvgl/scripts/built_in_font/Montserrat-Medium.ttf
R="0xA0-0x17F,0x2010-0x2027,0x2030,0x2032-0x2033,0x2039-0x203A,0x20AC,0x2122,0x2190-0x2193"
SYM=${SYM_FONT:-/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf}
RS="0x2116,0x2194-0x2199,0x21D0-0x21D4,0x2206,0x2211,0x2212,0x221A,0x221E,0x2248,0x2260,0x2264-0x2265,0x2302,0x25A0-0x25A1,0x25AA-0x25AB,0x25B2-0x25B3,0x25BC-0x25BD,0x25C6-0x25C7,0x25CB,0x25CF,0x2605-0x2606,0x2661-0x2662,0x2664,0x2667,0x266A-0x266B"
for s in 14 16 18 20 24 36; do
  npx --prefix /tmp/lvfc lv_font_conv --no-compress --no-prefilter --bpp 4 --size $s --font "$FONT" -r "$R" --font "$SYM" -r "$RS" \
    --format lvgl --lv-include lvgl.h --lv-font-name hx_extra_$s -o main/fonts/hx_extra_$s.c
done
