// Hoptics P4 live map: OpenStreetMap tiles fetched over Wi-Fi only for what is on screen, cached on the
// SD card (/sd/tiles/z/x/y.png) so they work offline after that. Shows this node and contacts with a position.
#pragma once
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif
void map_build(lv_obj_t *page, int w, int h);   // call with the LVGL lock held
void map_show(bool visible);                    // page shown/hidden (LVGL lock held)
void map_tick(void);                            // ~1 s from the UI refresh (LVGL lock held)
#ifdef __cplusplus
}
#endif
