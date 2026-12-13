// Hoptics P4 live map: OpenStreetMap tiles fetched over Wi-Fi only for what is on screen, cached on the
// SD card (/sd/tiles/z/x/y.png) so they work offline after that. Shows this node and contacts with a position.
#pragma once
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif
void map_build(lv_obj_t *page, int w, int h);   // call with the LVGL lock held
void map_show(bool visible);                    // page shown/hidden (LVGL lock held)
void map_tick(void);
void map_set_mine(const uint8_t (*keys)[6], int n);   // highlight your own devices (copied; LVGL lock held)                            // ~1 s from the UI refresh (LVGL lock held)
// diagnostics: copy the cached tile at the view centre (RGB565, 256x256) and its z/x/y; false if none
bool map_debug_center(uint16_t *out, int *z, int *x, int *y);
#ifdef __cplusplus
}
#endif
