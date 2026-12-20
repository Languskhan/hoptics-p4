// Restart history: the last few reset reasons live in NVS ("hxdiag"), so a crash or watchdog restart shows
// up on the dashboard afterwards instead of looking like nothing happened. One small write per boot only.
#include <string.h>
#include "esp_system.h"
#include "esp_log.h"
#include "nvs.h"
#include "diag.h"

static uint8_t s_hist[DIAG_RESETS]; static int s_n;
static uint32_t s_boots;

extern "C" const char *diag_reason_name(uint8_t r) {
    if (r == DIAG_RST_SCREEN) return "Screen froze (watchdog)";
    switch ((esp_reset_reason_t)r) {
    case ESP_RST_POWERON:   return "Power on";
    case ESP_RST_EXT:       return "Reset pin";
    case ESP_RST_SW:        return "Restart (update or settings)";
    case ESP_RST_PANIC:     return "Crash";
    case ESP_RST_INT_WDT:   return "Watchdog (interrupt)";
    case ESP_RST_TASK_WDT:  return "Watchdog (task stuck)";
    case ESP_RST_WDT:       return "Watchdog";
    case ESP_RST_DEEPSLEEP: return "Woke from sleep";
    case ESP_RST_BROWNOUT:  return "Power dipped (brownout)";
    case ESP_RST_SDIO:      return "SDIO reset";
    case ESP_RST_USB:       return "USB reset";
    case ESP_RST_JTAG:      return "JTAG reset";
    case ESP_RST_EFUSE:     return "eFuse error";
    case ESP_RST_PWR_GLITCH:return "Power glitch";
    case ESP_RST_CPU_LOCKUP:return "CPU lockup";
    default:                return "Unknown";
    }
}

extern "C" void diag_boot(void) {
    uint8_t r = (uint8_t)esp_reset_reason();
    nvs_handle_t h;
    if (nvs_open("hxdiag", NVS_READWRITE, &h) != ESP_OK) { s_hist[0] = r; s_n = 1; return; }
    size_t n = sizeof s_hist;
    if (nvs_get_blob(h, "rst", s_hist, &n) != ESP_OK || n > sizeof s_hist) n = 0;
    s_n = (int)n;
    nvs_get_u32(h, "boots", &s_boots);
    uint8_t frz = 0;                                          // the screen watchdog restarted us: say so, not "Software"
    if (nvs_get_u8(h, "frz", &frz) == ESP_OK) { nvs_erase_key(h, "frz"); if (frz && r == ESP_RST_SW) r = DIAG_RST_SCREEN; }
    memmove(s_hist + 1, s_hist, sizeof s_hist - 1);           // newest first
    s_hist[0] = r; if (s_n < DIAG_RESETS) s_n++;
    s_boots++;
    nvs_set_blob(h, "rst", s_hist, (size_t)s_n); nvs_set_u32(h, "boots", s_boots);
    nvs_commit(h); nvs_close(h);
    ESP_LOGI("DIAG", "restart #%lu, reason: %s", (unsigned long)s_boots, diag_reason_name(r));
}
extern "C" int diag_resets(uint8_t *out, int max) { int n = s_n < max ? s_n : max; memcpy(out, s_hist, (size_t)n); return n; }
extern "C" uint32_t diag_boot_count(void) { return s_boots; }

// ---- screen watchdog: the UI refresh (LVGL task) checks in every second; if it hasn't for 30 s the screen is
// frozen (stuck LVGL task, a deadlock on its lock): note why and restart. A separate low-priority task watches.
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_system.h"
static volatile int64_t s_ui_us;
extern "C" void diag_ui_alive(void) { s_ui_us = esp_timer_get_time(); }
static void watch_fn(void *) {
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        int64_t t = s_ui_us;
        if (t && esp_timer_get_time() - t > 30000000LL) {
            ESP_LOGE("DIAG", "screen frozen for 30 s: restarting");
            nvs_handle_t h;
            if (nvs_open("hxdiag", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, "frz", 1); nvs_commit(h); nvs_close(h); }
            esp_restart();
        }
    }
}
extern "C" void diag_watch_start(void) { xTaskCreatePinnedToCore(watch_fn, "uiwdt", 3072, NULL, 1, NULL, 0); }
