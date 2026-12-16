// Text fonts with fallbacks: Montserrat (built in) -> extra glyphs (accents, curly quotes, dashes) -> color emoji.
#pragma once
#include "lvgl.h"
#ifdef __cplusplus
extern "C" {
#endif
void hx_fonts_init(void);      // call once before building any UI
extern lv_font_t hx_f14, hx_f16, hx_f18, hx_f20, hx_f24, hx_f36;
// HUD fonts (SIL OFL, see fonts/LICENSE.*): Oxanium for headings and big numbers, JetBrains Mono for data.
// ASCII plus a few symbols only; anything else (accents, LV_SYMBOL icons, emoji) falls back to the Montserrat chain.
extern lv_font_t hx_ox14, hx_ox18, hx_ox24, hx_ox32, hx_mono12, hx_mono14, hx_mono16;
#ifdef __cplusplus
}
#endif
