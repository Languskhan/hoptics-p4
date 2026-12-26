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
// A dark map in the theme's colours behind another drawing (Reach's boxes 0..2). All with the LVGL lock held.
#define MAP_UNDER_N 3
#define MAP_UNDER_ZMIN 3
void map_under_build(int i, lv_obj_t *parent, int x, int y, int w, int h);   // once; hidden until shown
bool map_under_show(int i, double lat, double lon, int z, int px, int py);   // lat/lon sits at pixel px,py of the box
void map_under_pan(int dx, int dy);
void map_under_hide(void);                                                   // also gives the loader back to the Map page
int  map_under_zmax(void);                                                   // closest zoom the chosen source has (16 at most)
const char *map_credit(void);                                                // the chosen source's credit: show it with the map
// diagnostics: copy the cached tile at the view centre (RGB565, 256x256) and its z/x/y; false if none
bool map_debug_center(uint16_t *out, int *z, int *x, int *y);
#ifdef __cplusplus
}
#endif
