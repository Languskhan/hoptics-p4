// Wi-Fi station via the C6. Security: WPA2 or better only (open/WEP/WPA1 refused), PMF when offered,
// credentials kept in our own NVS namespace (Wi-Fi driver storage set to RAM so the C6 keeps no copy).
#include <string.h>
#include <stdio.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "net.h"
#include "web.h"
#include "node.h"
#include "esp_netif_sntp.h"

static const char *TAG = "NET";

enum { N_ENABLE, N_SCAN, N_CONNECT, N_FORGET, N_REJOIN };
typedef struct { uint8_t op; bool flag; char ssid[33]; char pass[65]; } ncmd_t;

static QueueHandle_t s_q;
static SemaphoreHandle_t s_lock;
static net_status_t s_st;
static char s_pass[65];
static net_ap_t s_aps[NET_SCAN_MAX];
static int s_ap_n;
static bool s_inited, s_started, s_scan_done;
static int64_t s_retry_at;          // 0 = no retry pending
static int64_t s_scan_until;        // a scan that hasn't reported by then is stopped (the UI would wait forever)
static int s_backoff_s = 2;
static volatile bool s_need_retry, s_got_ip;   // set by event handlers, handled on the net task
static int64_t s_web_try;           // last dashboard start attempt

static void set_note(const char *n) { xSemaphoreTake(s_lock, portMAX_DELAY); snprintf(s_st.note, sizeof s_st.note, "%s", n); xSemaphoreGive(s_lock); }
static bool auth_ok(wifi_auth_mode_t a) {
    return a == WIFI_AUTH_WPA2_PSK || a == WIFI_AUTH_WPA_WPA2_PSK || a == WIFI_AUTH_WPA3_PSK ||
           a == WIFI_AUTH_WPA2_WPA3_PSK || a == WIFI_AUTH_WPA3_EXT_PSK || a == WIFI_AUTH_WPA3_EXT_PSK_MIXED_MODE;
}

// ---- settings ----
static void load(void) {
    nvs_handle_t h;
    if (nvs_open("hxnet", NVS_READONLY, &h) != ESP_OK) return;
    uint8_t on = 0; nvs_get_u8(h, "on", &on); s_st.enabled = on;
    size_t n = sizeof s_st.ssid; if (nvs_get_str(h, "ssid", s_st.ssid, &n) != ESP_OK) s_st.ssid[0] = 0;
    n = sizeof s_pass; if (nvs_get_str(h, "pass", s_pass, &n) != ESP_OK) s_pass[0] = 0;
    s_st.have_creds = s_st.ssid[0] != 0;
    nvs_close(h);
}
static void save(void) {
    nvs_handle_t h;
    if (nvs_open("hxnet", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "on", s_st.enabled);
    if (s_st.have_creds) { nvs_set_str(h, "ssid", s_st.ssid); nvs_set_str(h, "pass", s_pass); }
    else { nvs_erase_key(h, "ssid"); nvs_erase_key(h, "pass"); }
    nvs_commit(h); nvs_close(h);
}

// ---- events (run on the default event loop task) ----
static void on_event(void *, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && !s_st.chip_ok) { xSemaphoreTake(s_lock, portMAX_DELAY); s_st.chip_ok = true; xSemaphoreGive(s_lock); }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = (const wifi_event_sta_disconnected_t *)data;
        uint8_t r = d ? d->reason : 0;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (r == WIFI_REASON_ASSOC_LEAVE) {                     // we asked to leave (reconnect / forget / off)
            s_st.connected = false; s_st.ip[0] = 0;
            xSemaphoreGive(s_lock);
            return;
        }
        bool was = s_st.connected;
        if (was) s_st.drops++;
        s_st.connected = false; s_st.ip[0] = 0;
        if (r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || r == WIFI_REASON_HANDSHAKE_TIMEOUT ||
            r == WIFI_REASON_CONNECTION_FAIL)
            snprintf(s_st.note, sizeof s_st.note, "Could not join: check the password");
        else if (r == WIFI_REASON_NO_AP_FOUND || r == WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY)
            snprintf(s_st.note, sizeof s_st.note, "Network not found (or not WPA2/WPA3)");
        else snprintf(s_st.note, sizeof s_st.note, was ? "Disconnected (reason %u), retrying" : "Join failed (reason %u), retrying", r);
        xSemaphoreGive(s_lock);
        s_need_retry = true;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        s_scan_done = true;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *g = (const ip_event_got_ip_t *)data;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_st.connected = true; s_st.note[0] = 0;
        snprintf(s_st.ip, sizeof s_st.ip, IPSTR, IP2STR(&g->ip_info.ip));
        xSemaphoreGive(s_lock);
        s_got_ip = true;
        ESP_LOGI(TAG, "connected, IP %s", s_st.ip);
    }
}

// ---- driver ----
// Each step runs once. If the C6 doesn't answer (esp_wifi_init fails), the next Scan / Join / switch-on retries
// only the steps still missing: creating the default station netif twice would assert (duplicate key) and crash.
static bool ensure_init(void) {
    if (s_inited) return true;
    static bool netif_ok, wifi_ok, handlers_ok;
    esp_err_t e = ESP_OK;
    if (!netif_ok) {
        e = esp_netif_init();
        if (e == ESP_OK) { e = esp_event_loop_create_default(); if (e == ESP_ERR_INVALID_STATE) e = ESP_OK; }
        if (e == ESP_OK && !esp_netif_create_default_wifi_sta()) e = ESP_FAIL;
        netif_ok = e == ESP_OK;
    }
    if (e == ESP_OK && !wifi_ok) {
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        e = esp_wifi_init(&cfg);
        if (e == ESP_OK) e = esp_wifi_set_storage(WIFI_STORAGE_RAM);
        if (e == ESP_OK) e = esp_wifi_set_mode(WIFI_MODE_STA);
        if (e != ESP_OK) esp_wifi_deinit();                    // half-started driver: start clean next time
        wifi_ok = e == ESP_OK;
    }
    if (e == ESP_OK && !handlers_ok) {
        e = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
        if (e == ESP_OK) e = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
        if (e != ESP_OK) esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event);
        handlers_ok = e == ESP_OK;
    }
    if (e != ESP_OK) { ESP_LOGE(TAG, "Wi-Fi init: %s", esp_err_to_name(e)); set_note("Wi-Fi chip (C6) did not start"); return false; }
    s_inited = true;
    return true;
}
static void do_connect(void) {
    if (!s_st.have_creds || !s_started) return;
    wifi_config_t wc = {};
    memcpy(wc.sta.ssid, s_st.ssid, strnlen(s_st.ssid, 32));
    memcpy(wc.sta.password, s_pass, strnlen(s_pass, 64));
    wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;          // never join open/WEP/WPA1
    wc.sta.pmf_cfg.capable = true; wc.sta.pmf_cfg.required = false;
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    esp_wifi_disconnect();
    esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (e == ESP_OK) e = esp_wifi_connect();
    memset(&wc, 0, sizeof wc);                               // don't leave the password on the stack
    if (e != ESP_OK) ESP_LOGW(TAG, "connect: %s", esp_err_to_name(e));
    set_note("Joining...");
}
static void do_enable(bool on) {
    if (on && !s_started) {
        if (!ensure_init()) return;
        if (esp_wifi_start() != ESP_OK) { set_note("Wi-Fi start failed"); return; }
        s_started = true; s_backoff_s = 2;
        esp_wifi_set_ps(WIFI_PS_NONE);                          // no modem sleep: steady uploads and a responsive dashboard
        do_connect();
    } else if (!on && s_started) {
        s_retry_at = 0;
        esp_wifi_disconnect(); esp_wifi_stop(); s_started = false;
        s_scan_until = 0; s_scan_done = false;                   // a scan in flight never reports once stopped
        xSemaphoreTake(s_lock, portMAX_DELAY); s_st.connected = false; s_st.chip_ok = false; s_st.ip[0] = 0; s_st.note[0] = 0; s_st.scanning = false; s_ap_n = 0; xSemaphoreGive(s_lock);
    }
}
static void collect_scan(void) {
    uint16_t n = 0; esp_wifi_scan_get_ap_num(&n);
    EXT_RAM_BSS_ATTR static wifi_ap_record_t rec[32]; uint16_t m = 32;
    if (esp_wifi_scan_get_ap_records(&m, rec) != ESP_OK) m = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_ap_n = 0;
    for (int i = 0; i < m && s_ap_n < NET_SCAN_MAX; i++) {
        char ss[33] = {0}; memcpy(ss, rec[i].ssid, 32);
        if (!ss[0]) continue;                                     // hidden network
        bool dup = false;
        for (int k = 0; k < s_ap_n; k++) if (!strcmp(s_aps[k].ssid, ss)) { dup = true; break; }
        if (dup) continue;
        net_ap_t *a = &s_aps[s_ap_n++];
        for (int k = 0; k < 33; k++) { unsigned char c = (unsigned char)ss[k]; a->ssid[k] = (c && (c < 0x20 || c == 0x7F)) ? '?' : (char)c; }
        a->rssi = rec[i].rssi < 0 ? rec[i].rssi : 0;               // 0 = unknown (older host reports 0)
        a->auth = (uint8_t)rec[i].authmode; a->secure_ok = auth_ok(rec[i].authmode);
    }
    s_st.scanning = false;
    xSemaphoreGive(s_lock);
    s_scan_until = 0;
}
static void set_enabled(bool on) { xSemaphoreTake(s_lock, portMAX_DELAY); s_st.enabled = on; xSemaphoreGive(s_lock); save(); }

static void net_task(void *) {
    if (s_st.enabled) do_enable(true);
    for (;;) {
        ncmd_t c;
        if (xQueueReceive(s_q, &c, pdMS_TO_TICKS(250)) == pdTRUE) {
            switch (c.op) {
            case N_ENABLE:
                set_enabled(c.flag); do_enable(c.flag); break;
            case N_SCAN:
                if (!s_started) { set_enabled(true); do_enable(true); }
                if (s_started) {
                    s_scan_done = false;
                    xSemaphoreTake(s_lock, portMAX_DELAY); s_st.scanning = true; xSemaphoreGive(s_lock);
                    if (esp_wifi_scan_start(NULL, false) != ESP_OK) { xSemaphoreTake(s_lock, portMAX_DELAY); s_st.scanning = false; s_ap_n = 0; xSemaphoreGive(s_lock); }
                    else s_scan_until = esp_timer_get_time() + 15000000;
                } else { xSemaphoreTake(s_lock, portMAX_DELAY); s_st.scanning = false; s_ap_n = 0; xSemaphoreGive(s_lock); }
                break;
            case N_CONNECT:
                xSemaphoreTake(s_lock, portMAX_DELAY);
                memcpy(s_st.ssid, c.ssid, sizeof s_st.ssid); s_st.have_creds = true;
                xSemaphoreGive(s_lock);
                memcpy(s_pass, c.pass, sizeof s_pass);
                set_enabled(true);
                if (!s_started) do_enable(true); else { s_backoff_s = 2; do_connect(); }
                break;
            case N_REJOIN:
                if (s_started && s_st.have_creds) {
                    xSemaphoreTake(s_lock, portMAX_DELAY); s_st.rejoins++; xSemaphoreGive(s_lock);
                    s_backoff_s = 2; s_retry_at = 0; do_connect();     // do_connect leaves and joins again
                }
                break;
            case N_FORGET:
                esp_wifi_disconnect(); s_retry_at = 0;
                xSemaphoreTake(s_lock, portMAX_DELAY); s_st.have_creds = false; s_st.ssid[0] = 0; s_st.connected = false; s_st.ip[0] = 0; xSemaphoreGive(s_lock);
                memset(s_pass, 0, sizeof s_pass); save();
                break;
            }
            memset(&c, 0, sizeof c);
        }
        if (s_scan_done) { s_scan_done = false; collect_scan(); }
        else if (s_scan_until && esp_timer_get_time() > s_scan_until) {   // no SCAN_DONE (C6 link hiccup): show what we have
            ESP_LOGW(TAG, "scan did not finish, stopping it");
            esp_wifi_scan_stop(); collect_scan();
        }
        if (s_need_retry) {
            s_need_retry = false;
            if (s_st.enabled && s_started && s_st.have_creds) { s_retry_at = esp_timer_get_time() + (int64_t)s_backoff_s * 1000000; if (s_backoff_s < 60) s_backoff_s *= 2; }
        }
        if (s_got_ip) {
            s_got_ip = false; s_backoff_s = 2; s_retry_at = 0; web_start(); s_web_try = esp_timer_get_time();
            static bool sntp_on = false;                  // internet time (GPS also sets it); used for MQTT logins
            if (!sntp_on) {
                esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
                sc.sync_cb = [](struct timeval *tv) { if (tv) hx_node_set_time_ntp((uint32_t)tv->tv_sec); };
                sntp_on = esp_netif_sntp_init(&sc) == ESP_OK;
            }
        }
        if (s_retry_at && esp_timer_get_time() >= s_retry_at) { s_retry_at = 0; do_connect(); }
        // Wi-Fi is on but the driver didn't start (the C6 didn't answer at boot): try again by itself, 15 s then
        // longer waits up to 2 min, so a slow chip after a power cut doesn't leave the panel offline until someone taps.
        static int64_t start_at; static int start_wait_s = 15;
        if (s_started) { start_at = 0; start_wait_s = 15; }
        else if (s_st.enabled) {
            int64_t t = esp_timer_get_time();
            if (!start_at) start_at = t + (int64_t)start_wait_s * 1000000;
            else if (t >= start_at) {
                start_at = 0; if (start_wait_s < 120) start_wait_s *= 2;
                ESP_LOGW(TAG, "Wi-Fi driver not running, starting it again"); do_enable(true);
            }
        }
        // Joined but the dashboard isn't up (its start failed, e.g. short of memory): retry every 30 s
        if (s_st.connected && !web_running() && esp_timer_get_time() - s_web_try > 30000000) { s_web_try = esp_timer_get_time(); web_start(); }
        // ==== [C] signal strength for the status bar: one small RPC to the C6 every 10 s while connected ====
        static int64_t rssi_at;
        int64_t tnow = esp_timer_get_time();
        if (tnow - rssi_at >= 10000000) {
            rssi_at = tnow;
            wifi_ap_record_t ap; int8_t r = 0;
            if (s_started && s_st.connected && !s_st.scanning && esp_wifi_sta_get_ap_info(&ap) == ESP_OK && ap.rssi < 0) r = ap.rssi;
            xSemaphoreTake(s_lock, portMAX_DELAY); s_st.rssi = r; xSemaphoreGive(s_lock);
        }
        // ==== [/C] ====
    }
}

// ---- API ----
static bool post(ncmd_t *c) { bool ok = s_q && xQueueSend(s_q, c, pdMS_TO_TICKS(100)) == pdTRUE; memset(c, 0, sizeof *c); return ok; }
extern "C" void net_start(void) {
    if (s_q) return;
    s_lock = xSemaphoreCreateMutex();
    s_q = xQueueCreate(4, sizeof(ncmd_t));
    load();
    xTaskCreatePinnedToCore(net_task, "net", 8192, NULL, 3, NULL, 0);
}
extern "C" void net_set_enabled(bool on) { ncmd_t c = {}; c.op = N_ENABLE; c.flag = on; post(&c); }
extern "C" void net_scan(void) {
    // "scanning" from the moment it is asked for: starting Wi-Fi first can take a while, and the screen would
    // otherwise read the old (empty) result as "no networks found"
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY); s_st.scanning = true; xSemaphoreGive(s_lock);
    ncmd_t c = {}; c.op = N_SCAN;
    if (!post(&c)) { xSemaphoreTake(s_lock, portMAX_DELAY); s_st.scanning = false; xSemaphoreGive(s_lock); }
}
extern "C" void net_forget(void) { ncmd_t c = {}; c.op = N_FORGET; post(&c); }
extern "C" void net_rejoin(void) { ncmd_t c = {}; c.op = N_REJOIN; post(&c); }
extern "C" void net_connect(const char *ssid, const char *pass) {
    if (!ssid || !ssid[0] || !pass) return;
    ncmd_t c = {}; c.op = N_CONNECT;
    strlcpy(c.ssid, ssid, sizeof c.ssid); strlcpy(c.pass, pass, sizeof c.pass);
    post(&c);
}
extern "C" int net_scan_results(net_ap_t *out, int max) {
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_st.scanning ? -1 : (s_ap_n < max ? s_ap_n : max);
    if (n > 0) memcpy(out, s_aps, n * sizeof *out);
    xSemaphoreGive(s_lock);
    return n;
}
extern "C" void net_get_status(net_status_t *out) {
    if (!s_lock) { memset(out, 0, sizeof *out); return; }
    xSemaphoreTake(s_lock, portMAX_DELAY); *out = s_st; xSemaphoreGive(s_lock);
}
