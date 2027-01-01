// The start-up splash (splash_draw.cpp) on the panel while the interface is built. Picked at random at every start.
// A tap ends it. Options > Animations, Reduced: a still picture, gone as soon as the interface is ready.
#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
void splash_start(void);        // after hw_display_init: LVGL draws nothing from here on
void splash_ui_ready(bool hurry);   // after ui_start: the splash finishes its picture (at once: hurry) and hands the screen to LVGL
#ifdef __cplusplus
}
#endif
