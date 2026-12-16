// Field test UI hooks (ui_fieldtest.cpp). All on the LVGL task.
#pragma once
#include <stddef.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif
void ft_ui_open(void);                                  // full-screen field test view (Radio page button, FT chip)
void ft_ui_tick(void);                                  // ~1 Hz (top bar): keeps the map points current
bool ft_ui_chip(char *out, size_t n, lv_color_t *dot);  // top-bar chip text while a session is live; false = hide
void ft_map_attach(lv_obj_t *view);                     // map.cpp: one draw layer for the session's points
void ft_map_view(double ox, double oy, int z);          // map.cpp relayout: top-left pixel and zoom of the view
#ifdef __cplusplus
}
#endif
