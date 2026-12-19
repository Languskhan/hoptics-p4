// Hoptics P4 live map: OpenStreetMap or USGS tiles fetched over Wi-Fi only for what is on screen, cached on the
// SD card (one folder per source) so they work offline after that. Shows this node and contacts with a position,
// with looks (night vision, red, ops) and an MGRS grid with a tap-for-grid-reference readout.
#pragma once
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif
void map_build(lv_obj_t *page, int w, int h);   // call with the LVGL lock held
void map_show(bool visible);                    // page shown/hidden (LVGL lock held)
void map_tick(void);                            // ~1 s from the UI refresh (LVGL lock held)
void map_set_mine(const uint8_t (*keys)[6], int n);   // highlight your own devices (copied; LVGL lock held)
void map_focus(double lat, double lon);         // centre on a point (LVGL lock held); show the Map page after
void map_fit(double lat1, double lon1, double lat2, double lon2);   // fit a lat/lon box in the view (LVGL lock held)
bool map_target(double *lat, double *lon, bool *tapped);           // the tapped point, else the view centre
uint32_t chq_st_color(int st); uint32_t chq_mk_color(int kind); const char *chq_mk_letter(int kind);   // team layer colours
// diagnostics: copy the cached tile at the view centre (RGB565, 256x256) and its z/x/y; false if none
bool map_debug_center(uint16_t *out, int *z, int *x, int *y);
#ifdef __cplusplus
}
#endif
