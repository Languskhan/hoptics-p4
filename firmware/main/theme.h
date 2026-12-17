// Colour themes for the Hoptics P4 Console. A theme is only a palette plus a few look flags, so themes cost a
// few dozen bytes each. The theme is read once at boot (NVS "hxui"/"theme"); changing it asks for a restart,
// which keeps every widget consistent without restyling hundreds of objects at runtime.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "lvgl.h"

typedef struct {
    const char *name;
    uint32_t bg, rail, card, line, text, dim, mute, soft, faint;
    uint32_t acc, ok, good, warn, bad, mine, on_acc;
    uint8_t card_opa;      // card fill opacity over the background (LV_OPA_*); 255 = solid
    bool grid;             // draw the hex-grid / mesh background
    bool hud;              // HUD details: corner brackets, Oxanium headings, glow accents
    bool night;            // night vision: map tiles drawn in red and map markers in the palette (nothing bright)
    uint8_t art;           // background picture (HX_ART_*), decoded once at boot on the JPEG hardware; 0 = generated
    uint8_t radius;        // corner radius of cards, buttons and fields (6 in the classic themes, rounder in glass ones)
    uint8_t chrome_opa;    // top bar and rail fill opacity over the background (255 = solid)
    uint32_t acc2;         // second accent: primary buttons fade acc -> acc2 left to right (0 = flat acc)
} hx_theme_t;
enum { HX_ART_NONE = 0, HX_ART_HOLO, HX_ART_AURORA, HX_ART_ORBITAL, HX_ART_DOTS };

#ifdef __cplusplus
extern "C" {
#endif
const hx_theme_t *hx_th(void);           // active theme (never NULL)
int  hx_theme_count(void);
const hx_theme_t *hx_theme_at(int i);
int  hx_theme_saved(void);               // index stored in NVS (what will be used after a restart)
void hx_theme_save(int i);               // store a new choice; takes effect at the next boot
void hx_theme_load(void);                // read NVS once at boot, before any widget is created
// Paint the screen background: the theme's picture (art), or a gradient plus (if 'grid') a faint hex grid and mesh
// dots. Drawn once into a PSRAM buffer (1024x600 RGB565, about 1.2 MB). Falls back to a plain colour if PSRAM is
// short or the picture can't be decoded.
void hx_theme_paint_bg(lv_obj_t *scr);
// HUD corner brackets on a card (two small L shapes, top-left and bottom-right), drawn by the card itself.
// Safe to call more than once on the same card. No-op when !hud.
void hx_hud_corners(lv_obj_t *card);
// Put LVGL's own widgets (keyboard, message box, switch, slider, list, text field, buttons) in the active palette.
// Call once after hx_fonts_init() and before building widgets: it applies to everything created afterwards.
void hx_theme_lvgl(const lv_font_t *font, const lv_font_t *key_font);
#ifdef __cplusplus
}
#endif
