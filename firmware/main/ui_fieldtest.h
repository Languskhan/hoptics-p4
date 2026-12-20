// Field test UI hooks (ui_fieldtest.cpp). All on the LVGL task.
#pragma once
#include <stddef.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif
void ft_ui_open(void);                                  // field test view over the page area (Radio page button, FT chip)
void ft_ui_tick(void);                                  // ~1 Hz (top bar): keeps the map points current
bool ft_ui_chip(char *out, size_t n, lv_color_t *dot);  // top-bar chip text while a session is live; false = hide
void ft_map_attach(lv_obj_t *view);                     // map.cpp: one draw layer for the session's points
void ft_map_view(double ox, double oy, int z, int w, int h);   // map.cpp relayout: top-left pixel, zoom and size of the view
bool ft_map_busy(int x1, int y1, int x2, int y2);       // a field test dot (or the legend) is in this box (view pixels)
#ifdef __cplusplus
}
#endif
