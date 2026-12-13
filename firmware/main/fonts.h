// Text fonts with fallbacks: Montserrat (built in) -> extra glyphs (accents, curly quotes, dashes) -> color emoji.
#pragma once
#include "lvgl.h"
#ifdef __cplusplus
extern "C" {
#endif
void hx_fonts_init(void);      // call once before building any UI
extern lv_font_t hx_f14, hx_f16, hx_f18, hx_f20, hx_f24, hx_f36;
#ifdef __cplusplus
}
#endif
