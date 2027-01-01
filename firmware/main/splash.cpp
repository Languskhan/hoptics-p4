#include "splash.h"
#include <math.h>
#include "splash_draw.h"
#include "hw.h"
#include "ui.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_cache.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PACE 1.7f                                    // the pictures take 8.6 s on the Zero, which starts more slowly
static uint16_t *s_fb;
static void *s_mem;
static lv_obj_t *s_shield;                           // over everything, so a tap ends the splash and lands nowhere else
static volatile bool s_ready, s_skip;
static bool s_still;

static void lvgl_draws(bool on) {                    // with the LVGL lock. Held back as in ui_power.cpp: nothing to draw while areas aren't recorded
    lv_display_enable_invalidation(NULL, on);
    if (on) { lv_obj_invalidate(lv_screen_active()); lv_obj_invalidate(lv_layer_top()); lv_obj_invalidate(lv_layer_sys()); }
}
static void band_out(uint16_t *px, size_t bytes) { esp_cache_msync(px, bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED); }

static void task(void *) {
    const int which = s_still ? 1 : (int)(esp_random() % SPLASHES);
    const int64_t t0 = esp_timer_get_time();
    int frames = 0;
    for (;;) {
        const int64_t f0 = esp_timer_get_time();
        const float t = s_still ? SPLASH_DONE : (f0 - t0) / 1e6f * PACE;
        const bool ready = s_ready, last = ready && (s_still || s_skip || t >= SPLASH_DONE);
        // the bar waits at nine tenths for an interface that isn't there yet
        if (!(s_still && frames && !last)) splash_frame(which, t, last ? 1 : s_still ? .5f : fminf(t / SPLASH_DONE, ready ? 1 : .9f), s_fb, s_mem, band_out);
        if (!frames++) hw_backlight(ui_saved_brightness());
        if (last) break;
        const int ms = (int)((esp_timer_get_time() - f0) / 1000);
        vTaskDelay(pdMS_TO_TICKS(ms < 31 ? 33 - ms : 2));
    }
    const int ms = (int)((esp_timer_get_time() - t0) / 1000);
    if (!s_skip) vTaskDelay(pdMS_TO_TICKS(s_still ? 0 : 300));
    lvgl_port_lock(0);
    if (s_shield) lv_obj_delete(s_shield);
    s_shield = NULL;
    lvgl_draws(true);
    lvgl_port_unlock();
    heap_caps_free(s_mem); s_mem = NULL;
    ESP_LOGI("SPLASH", "picture %d, %d frames in %d ms", which, frames, ms);
    vTaskDelete(NULL);
}

extern "C" void splash_start(void) {
    s_fb = (uint16_t *)hw_frame_buffer();
    s_mem = s_fb ? heap_caps_calloc(1, splash_mem(), MALLOC_CAP_SPIRAM) : NULL;
    if (!s_mem) return;                              // no splash: the screen stays dark until the interface is there
    nvs_handle_t h; uint8_t calm = 0;                // prefs_load() comes later, in ui_start
    if (nvs_open("hxui", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, "calm", &calm); nvs_close(h); }
    s_still = calm == 1;
    lvgl_port_lock(0); lvgl_draws(false); lvgl_port_unlock();
    // core 1, below the mesh: the interface is being built on core 0
    if (xTaskCreatePinnedToCore(task, "splash", 4096, NULL, 1, NULL, 1) == pdPASS) return;
    lvgl_port_lock(0); lvgl_draws(true); lvgl_port_unlock();
    heap_caps_free(s_mem); s_mem = NULL;
}
extern "C" void splash_ui_ready(bool hurry) {
    lvgl_port_lock(0);
    if (s_mem) {
        s_shield = lv_obj_create(lv_layer_sys());
        lv_obj_remove_style_all(s_shield); lv_obj_set_size(s_shield, SPLASH_W, SPLASH_H); lv_obj_add_flag(s_shield, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_shield, [](lv_event_t *) { s_skip = true; if (lv_indev_active()) lv_indev_wait_release(lv_indev_active()); }, LV_EVENT_PRESSED, NULL);
    }
    if (hurry) s_skip = true;
    s_ready = true;
    lvgl_port_unlock();
}
