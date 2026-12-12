// Hoptics P4 hardware layer: display + LVGL, touch, backlight, sound, GPS.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t hw_display_init(void);     // LDOs, EK79007 panel, LVGL port, GT911 touch
void hw_backlight(uint8_t pct);      // 0..100
void hw_sound_init(void);
void hw_beep(uint16_t hz, uint16_t ms);   // non-blocking (queued)
void hw_gps_start(void);             // UART1 header, auto-baud, feeds hx_node_set_position/time
#ifdef __cplusplus
}
#endif
