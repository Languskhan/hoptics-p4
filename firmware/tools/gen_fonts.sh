#!/bin/sh
# Extra glyphs for the built-in Montserrat: accents, curly quotes, dashes, symbols. Needs: npm i lv_font_conv@1.5.3
set -e
FONT=deps/lvgl__lvgl/scripts/built_in_font/Montserrat-Medium.ttf
R="0xA0-0x17F,0x2010-0x2027,0x2030,0x2032-0x2033,0x2039-0x203A,0x20AC,0x2122,0x2190-0x2193"
for s in 14 16 18 20 24 36; do
  npx --prefix /tmp/lvfc lv_font_conv --no-compress --no-prefilter --bpp 4 --size $s --font "$FONT" -r "$R" \
    --format lvgl --lv-include lvgl.h --lv-font-name hx_extra_$s -o main/fonts/hx_extra_$s.c
done
