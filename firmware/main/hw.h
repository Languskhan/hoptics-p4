// Hoptics P4 hardware layer: display + LVGL, touch, backlight, sound, GPS.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t hw_display_init(void);     // LDOs, EK79007 panel, LVGL port, GT911 touch
bool hw_touch_two(int *x0, int *y0, int *x1, int *y1);   // two fingers down right now (LVGL task): their points
void *hw_frame_buffer(void);         // the panel's own picture, 1024 x 600 RGB565 (NULL before the display)
void *hw_i2c_bus(void);              // i2c_master_bus_handle_t of the touch / I2C_OUT bus (NULL before the display)
void hw_backlight(uint8_t pct);      // 0..100
void hw_sound_init(void);
void hw_beep(uint16_t hz, uint16_t ms);   // non-blocking (queued)
enum { HW_WAVE_SINE = 0, HW_WAVE_SQUARE, HW_WAVE_TRIANGLE };
#define HW_TONE_QUEUE 40              // notes waiting: a whole tone (32 notes) plus a few beeps
void hw_note(uint16_t hz, uint16_t ms, uint8_t wave, uint8_t vol);   // hz 0 = rest; vol 0..100; queued
void hw_sound_stop(void);            // drop the notes still waiting
bool hw_sound_busy(void);
bool hw_sd_mount(void);              // microSD at /sd (never formats a card)
bool hw_sd_ok(void);
void hw_gps_start(void);             // UART1 header, auto-baud, feeds hx_node_set_position/time
#ifdef __cplusplus
}
#endif
