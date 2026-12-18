#include <string.h>
#include <limits.h>
#include <stdio.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "nvs.h"
#include "lwip/sockets.h"
#include "net.h"
#include "node.h"
#include "area.h"

static const char *TAG = "AREA";
#define AR_BODY (256 * 1024)
#define AR_PERIOD_S 600
#define AR_MANUAL_S 30
#define AR_STACK 8192

static SemaphoreHandle_t s_lk;
static TaskHandle_t s_task;
static ar_snap_t *s_pub, *s_work; static bool s_have;
static ar_status_t s_st;
static char *s_buf;
static bool s_manual; static int64_t s_manual_us;
#define LOCK() xSemaphoreTake(s_lk, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s_lk)

// ---- reply deadline (same design as region.cpp: a stalled server can't hold the task) ----
#define AR_REPLY_US (20 * 1000000LL)
static SemaphoreHandle_t s_dl_mx; static esp_timer_handle_t s_dl_t; static int s_dl_fd = -1; static int64_t s_dl_at; static bool s_dl_hit;
static void dl_fire(void *) {
    xSemaphoreTake(s_dl_mx, portMAX_DELAY);
    if (s_dl_fd >= 0 && esp_timer_get_time() >= s_dl_at) { shutdown(s_dl_fd, SHUT_RDWR); s_dl_hit = true; s_dl_fd = -1; }
    xSemaphoreGive(s_dl_mx);
}
static void dl_arm(int fd) {
    xSemaphoreTake(s_dl_mx, portMAX_DELAY); s_dl_fd = fd; s_dl_hit = false; s_dl_at = esp_timer_get_time() + AR_REPLY_US; xSemaphoreGive(s_dl_mx);
    if (fd >= 0) esp_timer_start_once(s_dl_t, AR_REPLY_US);
}
static bool dl_disarm(void) {
    esp_timer_stop(s_dl_t);
    xSemaphoreTake(s_dl_mx, portMAX_DELAY); s_dl_fd = -1; bool hit = s_dl_hit; xSemaphoreGive(s_dl_mx);
    return hit;
}
// One HTTPS GET to a fixed host. Body length, or -1 (reason logged).
static int get(const char *url, const char *accept) {
    if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 16 * 1024) { ESP_LOGW(TAG, "low memory: skipped"); return -1; }
    char ua[96]; snprintf(ua, sizeof ua, "HopticsP4/%.20s (mesh console area desk; github.com/Languskhan)", esp_app_get_description()->version);
    esp_http_client_config_t c = {};
    c.url = url; c.user_agent = ua; c.timeout_ms = 8000; c.crt_bundle_attach = esp_crt_bundle_attach;
    c.disable_auto_redirect = true; c.max_redirection_count = 0; c.buffer_size = 4096; c.buffer_size_tx = 2048; c.keep_alive_enable = false;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return -1;
    esp_http_client_set_header(h, "Accept", accept);
    esp_http_client_set_header(h, "Accept-Encoding", "identity");
    int n = -1;
    if (esp_http_client_open(h, 0) == ESP_OK) {
        dl_arm(esp_http_client_get_socket(h));
        int64_t cl = esp_http_client_fetch_headers(h);
        int st = esp_http_client_get_status_code(h);
        if (st == 200 && cl <= AR_BODY) {
            int got = 0, r;
            while (got < AR_BODY && (r = esp_http_client_read(h, s_buf + got, AR_BODY - got)) > 0) got += r;
            char x;
            if (got >= AR_BODY && esp_http_client_read(h, &x, 1) > 0) ESP_LOGW(TAG, "reply too large");
            else if (!esp_http_client_is_complete_data_received(h)) ESP_LOGW(TAG, "reply cut off");
            else if (got > 0) n = got;
        } else ESP_LOGW(TAG, "HTTP %d", st);
        if (dl_disarm()) { ESP_LOGW(TAG, "reply took too long"); n = -1; }
        esp_http_client_close(h);
    }
    esp_http_client_cleanup(h);
    return n;
}

// ---- your position for the Shack page and the 3D view: GPS, else the last fix saved here (about 100 m; it never
// leaves the device). Saved only when it moves about 200 m, so the flash isn't worn. Any task may call it.
extern "C" bool area_my_pos(double *la, double *lo, bool *live) {
    hx_status_t st; hx_get_status(&st);
    static int32_t saved[2] = {INT32_MIN, INT32_MIN};
    if (st.gps_fix && st.lat >= -90 && st.lat <= 90 && st.lon >= -180 && st.lon <= 180) {
        *la = st.lat; *lo = st.lon; if (live) *live = true;
        int32_t v[2] = {(int32_t)(st.lat * 10000), (int32_t)(st.lon * 10000)};
        if (saved[0] == INT32_MIN || abs(v[0] - saved[0]) > 20 || abs(v[1] - saved[1]) > 20) {
            nvs_handle_t h;
            if (nvs_open("hxarea", NVS_READWRITE, &h) == ESP_OK) { nvs_set_blob(h, "fix", v, sizeof v); nvs_commit(h); nvs_close(h); }
            saved[0] = v[0]; saved[1] = v[1];
        }
        return true;
    }
    if (live) *live = false;
    nvs_handle_t h; int32_t v[2]; size_t k = sizeof v; bool ok = false;
    if (nvs_open("hxarea", NVS_READONLY, &h) == ESP_OK) {
        ok = nvs_get_blob(h, "fix", v, &k) == ESP_OK && k == sizeof v && abs(v[0]) <= 900000 && abs(v[1]) <= 1800000;
        nvs_close(h);
    }
    if (ok) { *la = v[0] / 10000.0; *lo = v[1] / 10000.0; }
    return ok;
}

// ---- where: GPS, else the last GPS position saved, else Sacramento ----
static void where(double *la, double *lo, char *src, size_t n) {
    hx_status_t st; hx_get_status(&st);
    if (st.gps_fix) {
        *la = ar_round1(st.lat); *lo = ar_round1(st.lon); snprintf(src, n, "your GPS");
        int32_t v[2] = { (int32_t)(*la * 10), (int32_t)(*lo * 10) };
        static int32_t saved[2] = { 999, 999 };
        if (v[0] != saved[0] || v[1] != saved[1]) {                    // write only when the rounded place moves
            nvs_handle_t h;
            if (nvs_open("hxarea", NVS_READWRITE, &h) == ESP_OK) { nvs_set_blob(h, "pos", v, sizeof v); nvs_commit(h); nvs_close(h); }
            saved[0] = v[0]; saved[1] = v[1];
        }
        return;
    }
    nvs_handle_t h; int32_t v[2]; size_t k = sizeof v;
    if (nvs_open("hxarea", NVS_READONLY, &h) == ESP_OK) {
        bool ok = nvs_get_blob(h, "pos", v, &k) == ESP_OK && k == sizeof v && abs(v[0]) <= 900 && abs(v[1]) <= 1800;
        nvs_close(h);
        if (ok) { *la = v[0] / 10.0; *lo = v[1] / 10.0; snprintf(src, n, "last GPS fix"); return; }
    }
    *la = 38.6; *lo = -121.5; snprintf(src, n, "Sacramento");
}

static void cycle(void) {
    double la, lo; char src[24]; where(&la, &lo, src, sizeof src);
    LOCK(); if (s_have) *s_work = *s_pub; else memset(s_work, 0, sizeof *s_work); s_st.busy = true; UNLOCK();
    s_work->lat = la; s_work->lon = lo;
    char url[640]; int n, ok = 0; char err[72] = "";
    // weather alerts (US)
    snprintf(url, sizeof url, "https://api.weather.gov/alerts/active?point=%.1f,%.1f", la, lo);
    n = get(url, "application/geo+json");
    if (n > 0 && ar_parse_nws(s_buf, (size_t)n, s_work)) ok++; else { s_work->al_ok = false; snprintf(err, sizeof err, "Weather alerts unavailable"); }
    vTaskDelay(pdMS_TO_TICKS(300));
    // earthquakes: last 24 h, M2.5+, within 300 km (needs the clock)
    time_t now = time(NULL);
    if (now > 1700000000) {
        time_t from = now - 86400; struct tm g; gmtime_r(&from, &g);
        snprintf(url, sizeof url, "https://earthquake.usgs.gov/fdsnws/event/1/query?format=geojson&latitude=%.1f&longitude=%.1f"
                 "&maxradiuskm=300&minmagnitude=2.5&orderby=time&limit=%d&starttime=%04d-%02d-%02dT%02d:%02d:00",
                 la, lo, AR_N, g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min);
        n = get(url, "application/json");
        if (n > 0 && ar_parse_usgs(s_buf, (size_t)n, la, lo, s_work)) ok++; else if (!err[0]) snprintf(err, sizeof err, "Earthquakes unavailable");
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    // wildfires within about 1.5 degrees (US)
    snprintf(url, sizeof url, "https://services3.arcgis.com/T4QMspbfLg3qTGWY/arcgis/rest/services/WFIGS_Incident_Locations_Current/FeatureServer/0/query"
             "?where=1%%3D1&geometry=%.1f%%2C%.1f%%2C%.1f%%2C%.1f&geometryType=esriGeometryEnvelope&inSR=4326&spatialRel=esriSpatialRelIntersects"
             "&outFields=IncidentName%%2CIncidentSize%%2CPercentContained%%2CFireDiscoveryDateTime%%2CIncidentTypeCategory"
             "&returnGeometry=true&outSR=4326&resultRecordCount=40&f=json", lo - 1.5, la - 1.2, lo + 1.5, la + 1.2);
    n = get(url, "application/json");
    if (n > 0 && ar_parse_fires(s_buf, (size_t)n, la, lo, s_work)) ok++; else if (!err[0]) snprintf(err, sizeof err, "Fire incidents unavailable");
    vTaskDelay(pdMS_TO_TICKS(300));
    // space weather (worldwide)
    n = get("https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json", "application/json");
    if (n > 0 && ar_parse_kp(s_buf, (size_t)n, s_work)) ok++; else if (!err[0]) snprintf(err, sizeof err, "Space weather unavailable");
    vTaskDelay(pdMS_TO_TICKS(300));
    // HF band conditions and solar numbers for the Shack page (worldwide; N0NBH, hamqsl.com)
    n = get("https://www.hamqsl.com/solarxml.php", "application/xml");
    s_work->hf_ok = false;
    if (n > 0) { s_buf[n] = 0; if (ar_parse_hf(s_buf, (size_t)n, s_work)) ok++; }
    s_work->updated = now > 1700000000 ? (int64_t)now : 0;
    LOCK();
    if (ok) { *s_pub = *s_work; s_have = true; s_st.version++; }
    snprintf(s_st.err, sizeof s_st.err, "%s", err); snprintf(s_st.where, sizeof s_st.where, "%s", src);
    s_st.busy = false;
    UNLOCK();
    ESP_LOGI(TAG, "refresh: %d of 5 feeds, %d alerts, %d quakes, %d fires, Kp %.2f", ok, s_work->al_n, s_work->q_n, s_work->f_n, (double)s_work->kp);
}
static void task(void *) {
    int64_t last = 0, wifi_since = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000));
        net_status_t ns; net_get_status(&ns);
        LOCK(); bool on = s_st.on, manual = s_manual; s_manual = false; s_st.wifi = ns.connected; UNLOCK();
        if (!ns.connected) { wifi_since = 0; continue; }
        int64_t now = esp_timer_get_time();
        if (!wifi_since) wifi_since = now;
        if (!on) continue;
        bool due = manual || (now - wifi_since > 20000000LL && (!last || now - last > AR_PERIOD_S * 1000000LL));
        if (!due) continue;
        last = now;
        cycle();
    }
}
extern "C" void area_start(void) {
    static bool started; if (started) return; started = true;
    s_lk = xSemaphoreCreateMutex(); s_dl_mx = xSemaphoreCreateMutex();
    s_pub = (ar_snap_t *)heap_caps_calloc(1, sizeof(ar_snap_t), MALLOC_CAP_SPIRAM);
    s_work = (ar_snap_t *)heap_caps_calloc(1, sizeof(ar_snap_t), MALLOC_CAP_SPIRAM);
    s_buf = (char *)heap_caps_malloc(AR_BODY + 1, MALLOC_CAP_SPIRAM);   // +1: room for a closing NUL
    nvs_handle_t h; uint8_t on = 1;
    if (nvs_open("hxarea", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, "on", &on); nvs_close(h); }
    esp_timer_create_args_t ta = {}; ta.callback = dl_fire; ta.name = "ar_dl";
    if (!s_lk || !s_dl_mx || !s_pub || !s_work || !s_buf || esp_timer_create(&ta, &s_dl_t) != ESP_OK) { ESP_LOGE(TAG, "not started: no memory"); s_lk = NULL; return; }
    s_st.on = on != 0;
    if (xTaskCreatePinnedToCore(task, "area", AR_STACK, NULL, 2, &s_task, 0) != pdPASS) { s_task = NULL; ESP_LOGE(TAG, "no task"); }
}
extern "C" bool area_get(ar_snap_t *out) { if (!s_lk) return false; LOCK(); bool h = s_have; if (h) *out = *s_pub; UNLOCK(); return h; }
extern "C" void area_get_status(ar_status_t *out) { if (!s_lk) { memset(out, 0, sizeof *out); return; } LOCK(); *out = s_st; UNLOCK(); }
extern "C" uint32_t area_version(void) { if (!s_lk) return 0; LOCK(); uint32_t v = s_st.version; UNLOCK(); return v; }
extern "C" int area_refresh(void) {
    if (!s_lk || !s_task) return -1;
    int64_t now = esp_timer_get_time();
    LOCK();
    if (!s_st.on) { UNLOCK(); return -1; }
    int64_t left = s_manual_us ? s_manual_us + AR_MANUAL_S * 1000000LL - now : 0;
    if (left > 0) { UNLOCK(); return (int)(left / 1000000) + 1; }
    s_manual_us = now; s_manual = true; UNLOCK();
    xTaskNotifyGive(s_task);
    return 0;
}
extern "C" void area_set_on(bool on) {
    if (!s_lk) return;
    LOCK(); s_st.on = on; if (!on) { s_have = false; s_st.version++; } UNLOCK();
    nvs_handle_t h; if (nvs_open("hxarea", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, "on", on ? 1 : 0); nvs_commit(h); nvs_close(h); }
    if (on && s_task) { LOCK(); s_manual = true; UNLOCK(); xTaskNotifyGive(s_task); }
}
