#include "devices.h"
#include "prefs.h"
#include "devices_calc.h"
#include <string.h>
#include <stdio.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "hw.h"
#include "esp_lvgl_port.h"
#include "node.h"

static const char *TAG = "DEV";
static SemaphoreHandle_t s_lk;
static dev_info_t s_dev[DEV_MAX]; static int s_n;
static uint32_t s_ver;                                  // changed under s_lk; read without it (a 32-bit read is atomic)
static volatile bool s_rescan;
static bool s_have_w; static int32_t s_t100, s_h100; static uint32_t s_pa;

#define I2C_HZ 100000
#define I2C_MS 50

// Every transaction runs under the LVGL lock: the touch screen is read inside LVGL on the same bus, so the two
// never overlap. The screen waits at most I2C_MS for one of ours. A bus left stuck is reset.
static bool xfer(uint8_t a, const uint8_t *w, size_t wn, uint8_t *r, size_t rn) {
    i2c_master_bus_handle_t bus = (i2c_master_bus_handle_t)hw_i2c_bus();
    if (!bus || !lvgl_port_lock(500)) return false;
    i2c_master_dev_handle_t d; i2c_device_config_t c = {};
    c.dev_addr_length = I2C_ADDR_BIT_LEN_7; c.device_address = a; c.scl_speed_hz = I2C_HZ;
    bool ok = false;
    if (i2c_master_bus_add_device(bus, &c, &d) == ESP_OK) {
        esp_err_t e = r ? i2c_master_transmit_receive(d, w, wn, r, rn, I2C_MS) : i2c_master_transmit(d, w, wn, I2C_MS);
        ok = e == ESP_OK;
        if (e == ESP_ERR_TIMEOUT) { i2c_master_bus_reset(bus); ESP_LOGW(TAG, "I2C timeout at 0x%02X: bus reset", a); }
        i2c_master_bus_rm_device(d);
    }
    lvgl_port_unlock();
    return ok;
}
static bool rd(uint8_t a, uint8_t reg, uint8_t *buf, size_t n) { return xfer(a, &reg, 1, buf, n); }
static bool wr(uint8_t a, const uint8_t *buf, size_t n) { return xfer(a, buf, n, NULL, 0); }
static bool probe(uint8_t a) {
    i2c_master_bus_handle_t bus = (i2c_master_bus_handle_t)hw_i2c_bus();
    if (!bus || !lvgl_port_lock(500)) return false;
    esp_err_t e = i2c_master_probe(bus, a, I2C_MS);
    if (e == ESP_ERR_TIMEOUT) i2c_master_bus_reset(bus);
    lvgl_port_unlock();
    return e == ESP_OK;
}
static void set_val(int i, bool ok, const char *v) {
    xSemaphoreTake(s_lk, portMAX_DELAY);
    if (i < s_n && (s_dev[i].ok != ok || strcmp(s_dev[i].value, v))) {
        s_dev[i].ok = ok; strlcpy(s_dev[i].value, v, sizeof s_dev[i].value); s_ver++;
    }
    xSemaphoreGive(s_lk);
}
static bool off_saved(uint8_t a) {
    nvs_handle_t h; uint8_t v = 0; char k[8]; snprintf(k, sizeof k, "off%02x", a);
    if (nvs_open("hxdev", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, k, &v); nvs_close(h); }
    return v == 1;
}

static void scan(void) {
    dev_info_t f[DEV_MAX]; int n = 0;
    // only the addresses of parts we know (a sweep of all 117 pokes chips that dislike it, and holds the bus longer)
    for (int ki = 0; ki < DEV_KNOWN_N && n < DEV_MAX; ki++) {
        uint8_t a = DEV_KNOWN[ki].addr;
        bool dup = false; for (int j = 0; j < n; j++) if (f[j].addr == a) dup = true;
        if (dup || !probe(a)) continue;
        vTaskDelay(pdMS_TO_TICKS(5));                                // let the screen in between probes
        const dev_known_t *k = dev_lookup(a);
        dev_info_t *d = &f[n++]; memset(d, 0, sizeof *d);
        d->addr = a; d->kind = k ? k->kind : (uint8_t)DK_OTHER;
        if (k) strlcpy(d->name, k->name, sizeof d->name); else snprintf(d->name, sizeof d->name, "Unknown device");
        d->on = d->kind == DK_BUILTIN || d->kind == DK_CLOCK || !off_saved(a);
        strlcpy(d->value, d->kind == DK_BUILTIN ? "Part of the board" : d->kind == DK_OTHER ? "Found (no driver yet)" : "Reading...", sizeof d->value);
    }
    xSemaphoreTake(s_lk, portMAX_DELAY);
    memcpy(s_dev, f, sizeof f); s_n = n; s_ver++; s_have_w = false;
    xSemaphoreGive(s_lk);
    ESP_LOGI(TAG, "%d device(s) on I2C", n);
    for (int i = 0; i < n; i++) ESP_LOGI(TAG, "  0x%02X %s", f[i].addr, f[i].name);
}

// ---- PCF8563 clock ----
static void clock_tick(int i, uint8_t a, bool first, int64_t *last_save) {
    uint8_t r[7]; uint32_t t; char v[64];
    if (!rd(a, 0x02, r, 7)) { set_val(i, false, "Not answering"); return; }
    bool valid = pcf8563_decode(r, &t);
    if (first && valid) hx_node_set_time_rtc(t);                    // start: the clock chip sets the time until GPS/internet do
    // keep the chip right: whenever GPS or internet time has set the clock, at most every 10 min (or at once if it's off)
    time_t now = time(NULL);
    bool off = !valid || (long long)now - (long long)t > 2 || (long long)t - (long long)now > 2;
    int64_t us = esp_timer_get_time();
    if (hx_node_time_trusted() && now > 1700000000 && (off ? us - *last_save > 60000000LL : us - *last_save > 600000000LL)) {
        uint8_t w[8]; w[0] = 0x02;
        if (pcf8563_encode((uint32_t)now, w + 1) && wr(a, w, 8)) { *last_save = us; valid = true; t = (uint32_t)now; ESP_LOGI(TAG, "clock chip set"); }
    }
    if (!valid) snprintf(v, sizeof v, "Lost its time (battery?). GPS or Wi-Fi will set it");
    else { time_t tt = (time_t)t; struct tm lt; localtime_r(&tt, &lt); prefs_time(v, sizeof v, "%H:%M:%S  %d %b %Y", &lt); }
    set_val(i, valid, v);
}

// ---- BME280 / BMP280 ----
static bme_cal_t s_cal; static uint8_t s_cal_addr;
static void weather_tick(int i, uint8_t a) {
    char v[64];
    if (s_cal_addr != a) {
        uint8_t id = 0, c26[26], c7[7];
        if (!rd(a, 0xD0, &id, 1) || (id != 0x60 && id != 0x58)) { set_val(i, false, "Not a BME280/BMP280"); return; }
        if (!rd(a, 0x88, c26, 26) || (id == 0x60 && !rd(a, 0xE1, c7, 7))) { set_val(i, false, "Not answering"); return; }
        bme_parse_cal(c26, c7, id == 0x60, &s_cal); s_cal_addr = a;
        if (id == 0x60) { uint8_t h[2] = { 0xF2, 0x01 }; wr(a, h, 2); }   // humidity x1 (takes effect with ctrl_meas)
    }
    uint8_t m[2] = { 0xF4, (1 << 5) | (1 << 2) | 1 };              // temp x1, pressure x1, forced (one reading)
    if (!wr(a, m, 2)) { set_val(i, false, "Not answering"); return; }
    vTaskDelay(pdMS_TO_TICKS(15));
    uint8_t r[8];
    if (!rd(a, 0xF7, r, s_cal.hum ? 8 : 6)) { set_val(i, false, "Not answering"); return; }
    int32_t aP = (r[0] << 12) | (r[1] << 4) | (r[2] >> 4), aT = (r[3] << 12) | (r[4] << 4) | (r[5] >> 4), aH = s_cal.hum ? (r[6] << 8) | r[7] : 0x8000;
    int32_t t100, h100; uint32_t pa;
    if (!bme_compensate(&s_cal, aT, aP, aH, &t100, &pa, &h100)) { set_val(i, false, "Reading out of range"); return; }
    int32_t f10 = (t100 * 9 / 5 + 3200 + 5) / 10;                    // F, one decimal
    if (h100 >= 0) snprintf(v, sizeof v, "%ld.%ld F  %ld %%  %lu.%lu hPa", (long)(f10 / 10), (long)(f10 < 0 ? -f10 % 10 : f10 % 10), (long)((h100 + 50) / 100), (unsigned long)(pa / 100), (unsigned long)(pa % 100 / 10));
    else snprintf(v, sizeof v, "%ld.%ld F  %lu.%lu hPa", (long)(f10 / 10), (long)(f10 < 0 ? -f10 % 10 : f10 % 10), (unsigned long)(pa / 100), (unsigned long)(pa % 100 / 10));
    xSemaphoreTake(s_lk, portMAX_DELAY); s_have_w = true; s_t100 = t100; s_h100 = h100; s_pa = pa; xSemaphoreGive(s_lk);
    set_val(i, true, v);
}

static void dev_task(void *) {
    vTaskDelay(pdMS_TO_TICKS(1500));                               // let touch start first
    int64_t last_save = 0; bool first = true;
    for (;;) {
        if (first || s_rescan) { s_rescan = false; s_cal_addr = 0; scan(); }
        dev_info_t l[DEV_MAX]; int n = devices_get(l, DEV_MAX);
        for (int i = 0; i < n; i++) {
            if (!l[i].on) { if (l[i].kind != DK_BUILTIN) set_val(i, true, "Off"); continue; }
            if (l[i].kind == DK_CLOCK) clock_tick(i, l[i].addr, first, &last_save);
            else if (l[i].kind == DK_WEATHER && (!s_cal_addr || s_cal_addr == l[i].addr)) weather_tick(i, l[i].addr);
        }
        first = false;
        for (int k = 0; k < 50 && !s_rescan; k++) vTaskDelay(pdMS_TO_TICKS(100));   // every 5 s, or now on Rescan
    }
}

extern "C" void devices_start(void) {
    if (!hw_i2c_bus() || s_lk) return;
    s_lk = xSemaphoreCreateMutex();
    xTaskCreate(dev_task, "devices", 4096, NULL, 2, NULL);
}
extern "C" int devices_get(dev_info_t *out, int max) {
    if (!s_lk) return 0;
    xSemaphoreTake(s_lk, portMAX_DELAY);
    int n = s_n < max ? s_n : max; memcpy(out, s_dev, (size_t)n * sizeof *out);
    xSemaphoreGive(s_lk);
    return n;
}
extern "C" uint32_t devices_version(void) { return __atomic_load_n(&s_ver, __ATOMIC_RELAXED); }
extern "C" void devices_rescan(void) { s_rescan = true; }
extern "C" void devices_set_on(uint8_t a, bool on) {
    if (!s_lk) return;
    xSemaphoreTake(s_lk, portMAX_DELAY);
    for (int i = 0; i < s_n; i++) if (s_dev[i].addr == a && s_dev[i].kind != DK_BUILTIN) { s_dev[i].on = on; s_ver++; }
    if (!on) s_have_w = false;
    xSemaphoreGive(s_lk);
    nvs_handle_t h; char k[8]; snprintf(k, sizeof k, "off%02x", a);
    if (nvs_open("hxdev", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, k, on ? 0 : 1); nvs_commit(h); nvs_close(h); }
}
extern "C" bool devices_weather(int32_t *t100, int32_t *h100, uint32_t *pa) {
    if (!s_lk) return false;
    xSemaphoreTake(s_lk, portMAX_DELAY);
    bool ok = s_have_w; if (ok) { *t100 = s_t100; *h100 = s_h100; *pa = s_pa; }
    xSemaphoreGive(s_lk);
    return ok;
}
