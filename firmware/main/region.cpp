// Region feed task: fetches the CoreScope API for our region and publishes a snapshot for the UI.
// Security: https only (validated base URL, CA-checked with the certificate bundle, no redirects followed), plain
// GETs with no credentials, 8 s network timeout and 20 s per reply, replies capped at RG_MAX_BODY in one PSRAM
// buffer, nesting depth checked before parsing, every field validated in region_parse.h. Nothing here transmits
// on the mesh. Server load: three small requests every 5 min while the page is open, every 30 min otherwise,
// manual refresh at most every 30 s, and doubling back-off (1 min up to 30 min) after failures.
#include <string.h>
#include <stdio.h>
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
#include "cJSON.h"
#include "net.h"
#include "node.h"
#include "region.h"
#include "reach.h"

static const char *TAG = "REGION";

static SemaphoreHandle_t s_lock;
static TaskHandle_t s_task;
static rg_snap_t *s_pub, *s_work;          // PSRAM; s_pub only under s_lock, s_work only on the task
static bool s_have;
static rg_status_t s_st;
static char s_url[RG_URL_MAX + 1], s_code[RG_CODE_MAX + 1];   // both "" until the owner sets a source
static bool s_visible, s_manual, s_cfg_new;
static int64_t s_manual_us;                // last manual refresh (esp_timer us)

#define LOCK() xSemaphoreTake(s_lock, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s_lock)
static uint32_t up_s(void) { return (uint32_t)(esp_timer_get_time() / 1000000); }

// cJSON trees go to PSRAM: one reply makes thousands of small items, and below CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL
// plain malloc would take them from internal RAM (needed by Wi-Fi, TLS and DMA). Applies to every cJSON user;
// heap_caps_free frees memory from either heap, so it is safe for trees made before or after.
static void *js_malloc(size_t n) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}
static void js_free(void *p) { heap_caps_free(p); }

// ---- settings (NVS "hxrgn") ----
// One blob "cfg" holds the address and the region code together (rg_cfg_blob_t). Builds before 0.4.8 saved them as
// two strings "url" and "code"; those are read once if no blob exists (both must be valid) and erased on the next
// save. Anything that fails a check leaves both empty (feed off).
static void cfg_load(void) {
    nvs_handle_t h;
    if (nvs_open("hxrgn", NVS_READONLY, &h) != ESP_OK) return;
    char u[RG_URL_MAX + 1], c[RG_CODE_MAX + 1];
    rg_cfg_blob_t b; size_t n = sizeof b;
    esp_err_t e = nvs_get_blob(h, "cfg", &b, &n);
    bool ok = false;
    if (e == ESP_OK) ok = rg_cfg_unpack(&b, n, u, sizeof u, c, sizeof c);
    else if (e == ESP_ERR_NVS_NOT_FOUND) {
        char ou[RG_URL_MAX + 1], oc[RG_CODE_MAX + 1]; size_t un = sizeof ou, cn = sizeof oc;
        ok = nvs_get_str(h, "url", ou, &un) == ESP_OK && nvs_get_str(h, "code", oc, &cn) == ESP_OK &&
             rg_url_ok(ou, u, sizeof u) && rg_code_ok(oc, c, sizeof c);
        e = ok ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
    }
    nvs_close(h);
    if (ok) { strlcpy(s_url, u, sizeof s_url); strlcpy(s_code, c, sizeof s_code); }
    else if (e != ESP_ERR_NVS_NOT_FOUND) ESP_LOGW(TAG, "saved source not valid: feed off until it is set again");
}

// ---- reply deadline ----
// esp_http_client_read() keeps reading until its buffer is full, and mbedTLS keeps reading until a whole record is
// in, so a server that drips a byte every few seconds never trips the per-recv timeout (no read size fixes that).
// A one-shot timer shuts the socket down at the deadline instead: lwIP (full-duplex netconns) then wakes the
// blocked select/recv, the TLS read fails, and the normal close path frees everything. Safety:
//  - the fd is set only while our request owns it and cleared under the mutex BEFORE the socket is closed, so the
//    timer can never shut down a closed fd whose number was reused (MQTT, web server);
//  - a callback that was already running when we disarmed and only gets the mutex after the next request armed
//    sees that request's deadline still ahead and does nothing;
//  - the mutex is only ever held for a few stores, or for the shutdown() call itself (a short tcpip-thread call).
#define RG_REPLY_US (20 * 1000000LL)
static SemaphoreHandle_t s_dl_mx;
static esp_timer_handle_t s_dl_t;
static int s_dl_fd = -1;
static int64_t s_dl_at;                           // deadline of the armed request (esp_timer us)
static bool s_dl_hit;
static void dl_fire(void *) {                     // esp_timer task
    xSemaphoreTake(s_dl_mx, portMAX_DELAY);
    if (s_dl_fd >= 0 && esp_timer_get_time() >= s_dl_at) { shutdown(s_dl_fd, SHUT_RDWR); s_dl_hit = true; s_dl_fd = -1; }
    xSemaphoreGive(s_dl_mx);
}
static void dl_arm(int fd) {
    xSemaphoreTake(s_dl_mx, portMAX_DELAY);
    s_dl_fd = fd; s_dl_hit = false; s_dl_at = esp_timer_get_time() + RG_REPLY_US;   // set before the timer starts
    xSemaphoreGive(s_dl_mx);
    if (fd >= 0 && esp_timer_start_once(s_dl_t, RG_REPLY_US) != ESP_OK) ESP_LOGW(TAG, "reply deadline not armed");
}
static bool dl_disarm(void) {                     // true if the deadline cut the reply; call before closing the socket
    esp_timer_stop(s_dl_t);                       // may already have fired: the fd handover below settles it
    xSemaphoreTake(s_dl_mx, portMAX_DELAY); s_dl_fd = -1; bool hit = s_dl_hit; xSemaphoreGive(s_dl_mx);
    return hit;
}

// ---- one HTTPS GET into buf; returns the body length or -1 with a plain-words reason ----
// Bounds: TCP connect and each TLS handshake read within timeout_ms (esp-tls; the socket isn't ours to cut until
// open() returns), then headers + body within RG_REPLY_US in total.
// Content-Length over cap is refused before reading; a chunked or lying reply stops at cap and is refused if more
// follows; a reply that ends before its declared length or final chunk is refused as cut off.
static int http_get(esp_http_client_handle_t h, const char *url, char *buf, int cap, char *err, size_t en, int *status = NULL) {
    if (status) *status = 0;
    if (esp_http_client_set_url(h, url) != ESP_OK) { snprintf(err, en, "Bad address"); return -1; }
    esp_err_t e = esp_http_client_open(h, 0);
    if (e != ESP_OK) {                            // the error name goes to the log: it made the status line 4 lines
        ESP_LOGW(TAG, "open: %s", esp_err_to_name(e));
        snprintf(err, en, "Can't reach the server"); esp_http_client_close(h); return -1;
    }
    dl_arm(esp_http_client_get_socket(h));
    int64_t cl = esp_http_client_fetch_headers(h);
    int st = esp_http_client_get_status_code(h), n = -1;
    if (status && cl >= 0) *status = st;
    if (cl < 0) snprintf(err, en, "No reply from the server");
    else if (st != 200) snprintf(err, en, st == 429 ? "Server is busy (HTTP 429)" : st == 404 ? "Not a CoreScope server (HTTP 404)" : "Server answered HTTP %d", st);
    else if (cl > cap) snprintf(err, en, "Reply too large (over %d KB)", cap / 1024);
    else {
        int got = 0;
        while (got < cap) {
            int r = esp_http_client_read(h, buf + got, cap - got);
            if (r <= 0) break;
            got += r;
        }
        char x;
        if (got >= cap && esp_http_client_read(h, &x, 1) > 0) snprintf(err, en, "Reply too large (over %d KB)", cap / 1024);
        else if (!esp_http_client_is_complete_data_received(h)) snprintf(err, en, "Reply was cut off");
        else if (got == 0) snprintf(err, en, "Empty reply");
        else n = got;
    }
    if (dl_disarm()) { snprintf(err, en, "Reply took too long"); n = -1; }
    esp_http_client_close(h);
    return n;
}

// The feed's HTTPS client: CA-checked, no redirects, 8 s network timeout, no keep-alive, plain JSON only.
static esp_http_client_handle_t client_new(const char *url, const char *ua) {
    esp_http_client_config_t c = {};
    c.url = url; c.user_agent = ua; c.timeout_ms = 8000; c.crt_bundle_attach = esp_crt_bundle_attach;
    c.disable_auto_redirect = true; c.max_redirection_count = 0; c.buffer_size = 4096; c.buffer_size_tx = 1024;
    c.keep_alive_enable = false;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (h) {
        esp_http_client_set_header(h, "Accept", "application/json");
        esp_http_client_set_header(h, "Accept-Encoding", "identity");
    }
    return h;
}
// TLS needs internal RAM even with mbedTLS buffers in PSRAM: skip a request rather than starve Wi-Fi
static bool tls_room(void) { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= 16 * 1024; }

// ---- one refresh: three requests; a section that fails keeps its previous values ----
static void cycle(char *buf, bool fresh_source) {
    char url[RG_URL_MAX + 1], code[RG_CODE_MAX + 1];
    LOCK();
    strlcpy(url, s_url, sizeof url); strlcpy(code, s_code, sizeof code);
    if (fresh_source || !s_have) memset(s_work, 0, sizeof *s_work); else *s_work = *s_pub;
    s_st.state = RG_ST_LOADING;
    UNLOCK();
    rg_host(url, s_work->host, sizeof s_work->host);
    strlcpy(s_work->code, code, sizeof s_work->code);

    char err[72] = "";
    int ok = 0;
    if (!tls_room()) snprintf(err, sizeof err, "Low on memory, will retry");
    else {
        char ua[64]; snprintf(ua, sizeof ua, "HopticsP4/%.20s (region view)", esp_app_get_description()->version);
        char u[RG_URL_MAX + 96];
        snprintf(u, sizeof u, "%s/api/nodes/bulk-health?region=%s&limit=%d", url, code, RG_LIST_LIMIT);
        esp_http_client_handle_t h = client_new(u, ua);
        if (!h) snprintf(err, sizeof err, "Could not start HTTPS");
        else {
            hx_status_t hs; hx_get_status(&hs);
            int64_t now = hs.clock_set ? (int64_t)hs.clock : 0;      // 0: parsers use the server's newest time
            for (int step = 0; step < 3; step++) {
                char e1[72] = "";
                if (step == 1) snprintf(u, sizeof u, "%s/api/observers/metrics/summary?region=%s&window=1h", url, code);
                if (step == 2) snprintf(u, sizeof u, "%s/api/analytics/rf?region=%s", url, code);
                int n = http_get(h, u, buf, RG_MAX_BODY, e1, sizeof e1);
                bool good = false;
                if (n > 0) {
                    good = step == 0 ? rg_parse_nodes(buf, (size_t)n, now, s_work)
                         : step == 1 ? rg_parse_observers(buf, (size_t)n, s_work)
                                     : rg_parse_rf(buf, (size_t)n, now, s_work);
                    if (!good) snprintf(e1, sizeof e1, "Unexpected reply (not CoreScope data?)");
                }
                if (good) { ok++; if (step == 0) s_work->list_ok = true; else if (step == 1) s_work->obs_ok = true; else s_work->rf_ok = true; }
                else {
                    static const char *what[3] = {"Repeaters", "Observers", "Packets"};
                    if (!err[0]) snprintf(err, sizeof err, "%s: %s", what[step], e1);
                    ESP_LOGW(TAG, "%s: %s", what[step], e1);
                    if (n < 0 && step == 0 && strstr(e1, "reach")) break;        // server unreachable: don't try the rest
                }
                vTaskDelay(pdMS_TO_TICKS(200));                                  // spread the requests a little
            }
            esp_http_client_cleanup(h);
        }
    }
    hx_status_t hs; hx_get_status(&hs);
    LOCK();
    if (strcmp(url, s_url) || strcmp(code, s_code)) { UNLOCK(); return; }   // source changed meanwhile: drop these numbers
    if (ok) {
        *s_pub = *s_work; s_have = true; s_st.version++;
        s_st.fails = 0; s_st.state = RG_ST_OK;
        s_st.updated = hs.clock_set ? (int64_t)hs.clock : 0; s_st.updated_up_s = up_s() ? up_s() : 1;
        snprintf(s_st.err, sizeof s_st.err, "%s", ok < 3 ? err : "");   // partial: say which part failed
    } else {
        if (fresh_source) { s_have = false; s_st.version++; s_st.updated = 0; s_st.updated_up_s = 0; }
        s_st.fails++; s_st.state = RG_ST_ERROR;
        snprintf(s_st.err, sizeof s_st.err, "%s", err[0] ? err : "Refresh failed");
    }
    UNLOCK();
}

// Stack: region_task's own frame (cycle() and the parsers inlined) is about 2.2 KB (objdump, Dec 2026), and below it
// esp_http_client + esp-tls + the mbedTLS handshake with the certificate-bundle check (TLS 1.2, HW MPI/ECDSA) need
// about the 8 KB ESP-IDF's HTTPS examples give a whole task. 12 KB kept ~2 KB spare; Reach's requests run here too
// (reach_service + one request step + region_fetch, buffers in PSRAM: about 1.1 KB more frame under the handshake,
// -fstack-usage), so 1 KB more. The low-water mark is logged.
#define RG_STACK 13312

static char *s_buf;                         // RG_MAX_BODY reply buffer (PSRAM), made before the task starts

// ---- shared with Reach (reach_net.cpp) ----
// Reach's requests run on this task, between refreshes, so there is only ever one TLS connection. Refused on any
// other task. Returns the body length in buf, or -1 with err set; *status is the HTTP status (0 = no reply).
extern "C" int region_fetch(const char *url, const char *ua, char *buf, int cap, int *status, char *err, size_t en) {
    *status = 0;
    if (!s_task || xTaskGetCurrentTaskHandle() != s_task) { snprintf(err, en, "Not on the feed task"); return -1; }
    if (!tls_room()) { snprintf(err, en, "Low on memory"); return -1; }   // Reach retries on a tap or its next poll
    esp_http_client_handle_t h = client_new(url, ua);
    if (!h) { snprintf(err, en, "Could not start HTTPS"); return -1; }
    int n = http_get(h, url, buf, cap, err, en, status);
    esp_http_client_cleanup(h);
    return n;
}
extern "C" bool region_wake(void) { if (!s_task) return false; xTaskNotifyGive(s_task); return true; }

static void region_task(void *) {
    int64_t last_try = 0, wifi_since = 0;                    // esp_timer us
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        reach_service(s_buf, RG_MAX_BODY);                   // Reach page's request, if one is waiting (quick when not)
        int64_t now = esp_timer_get_time();
        net_status_t ns; net_get_status(&ns);
        LOCK();
        bool vis = s_visible, manual = s_manual, fresh = s_cfg_new; uint32_t fails = s_st.fails;
        s_manual = false;
        if (!s_url[0]) { s_cfg_new = false; s_st.state = RG_ST_UNSET; s_st.next_s = 0; UNLOCK(); last_try = 0; continue; }
        if (s_st.state == RG_ST_UNSET) s_st.state = RG_ST_IDLE;
        if (!ns.connected) { s_st.state = RG_ST_NO_WIFI; s_st.next_s = 0; UNLOCK(); wifi_since = 0; continue; }
        // Wi-Fi is back: a refresh that failed before stays an error (not "partly updated") until one works
        if (s_st.state == RG_ST_NO_WIFI) s_st.state = fails ? RG_ST_ERROR : s_have ? RG_ST_OK : RG_ST_IDLE;
        UNLOCK();
        if (!wifi_since) wifi_since = now;
        int64_t due = rg_due(last_try, wifi_since, fails, vis);
        if (!manual && !fresh && now < due) {
            LOCK(); s_st.next_s = (uint32_t)((due - now) / 1000000) + 1; UNLOCK();
            continue;
        }
        LOCK(); s_cfg_new = false; s_st.next_s = 0; UNLOCK();
        last_try = now;
        cycle(s_buf, fresh);
        static UBaseType_t low = UINT32_MAX;
        UBaseType_t hw = uxTaskGetStackHighWaterMark(NULL);
        if (hw < low) { low = hw; ESP_LOGI(TAG, "stack low-water %u of %u bytes free", (unsigned)hw, (unsigned)RG_STACK); }
    }
}

// ---- API ----
extern "C" void region_start(void) {
    static bool started;                                    // once, even if a step below failed
    if (started) return;
    started = true;
    cJSON_Hooks hk = { js_malloc, js_free };
    cJSON_InitHooks(&hk);
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) { ESP_LOGE(TAG, "no memory"); return; }       // every API call then answers "not running"
    reach_init();
    // Any later failure leaves the page saying so (an error, not "first refresh in a moment" for ever).
    // The reply buffer is made here, not in the task: a task that ended for lack of memory would leave s_task
    // pointing at a deleted task, and region_refresh() / region_set_visible() would notify freed memory.
    esp_timer_create_args_t ta = {}; ta.callback = dl_fire; ta.name = "rg_dl";
    s_dl_mx = xSemaphoreCreateMutex();
    s_pub = (rg_snap_t *)heap_caps_calloc(1, sizeof(rg_snap_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_work = (rg_snap_t *)heap_caps_calloc(1, sizeof(rg_snap_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_buf = (char *)heap_caps_malloc(RG_MAX_BODY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    cfg_load();
    if (!s_url[0]) s_st.state = RG_ST_UNSET;                   // the page says so at once, not after the first tick
    if (!s_dl_mx || !s_pub || !s_work || !s_buf || esp_timer_create(&ta, &s_dl_t) != ESP_OK ||
        xTaskCreatePinnedToCore(region_task, "region", RG_STACK, NULL, 2, &s_task, 0) != pdPASS) {
        s_task = NULL;
        ESP_LOGE(TAG, "not started: out of memory");
        LOCK(); s_st.state = RG_ST_ERROR; snprintf(s_st.err, sizeof s_st.err, "Not enough memory for the region feed"); UNLOCK();
    }
}
extern "C" void region_set_visible(bool on) {
    if (!s_lock) return;
    LOCK(); bool ch = s_visible != on; s_visible = on; UNLOCK();
    if (ch && on && s_task) xTaskNotifyGive(s_task);
}
extern "C" int region_refresh(void) {
    if (!s_lock || !s_task) return -1;
    int64_t now = esp_timer_get_time();
    LOCK();
    if (!s_url[0]) { UNLOCK(); return -2; }
    int64_t left = s_manual_us ? s_manual_us + (int64_t)RG_MANUAL_S * 1000000 - now : 0;
    if (left > 0) { UNLOCK(); return (int)(left / 1000000) + 1; }
    s_manual_us = now; s_manual = true;
    UNLOCK();
    xTaskNotifyGive(s_task);
    return 0;
}
extern "C" void region_get_status(rg_status_t *out) {
    if (!s_lock) { memset(out, 0, sizeof *out); return; }
    int64_t now = esp_timer_get_time();
    LOCK(); *out = s_st;
    int64_t left = s_manual_us ? s_manual_us + (int64_t)RG_MANUAL_S * 1000000 - now : 0;
    out->wait_s = left > 0 ? (uint32_t)(left / 1000000) + 1 : 0;
    UNLOCK();
}
extern "C" uint32_t region_version(void) { if (!s_lock) return 0; LOCK(); uint32_t v = s_st.version; UNLOCK(); return v; }
extern "C" bool region_get(rg_snap_t *out) {
    if (!s_lock) return false;
    LOCK(); bool h = s_have; if (h) *out = *s_pub; UNLOCK();
    return h;
}
extern "C" void region_get_cfg(char *url, size_t un, char *code, size_t cn) {
    if (!s_lock) { if (un) url[0] = 0; if (cn) code[0] = 0; return; }
    LOCK(); snprintf(url, un, "%s", s_url); snprintf(code, cn, "%s", s_code); UNLOCK();
}
extern "C" bool region_set_cfg(const char *url, const char *code, char *err, size_t errn) {
    char u[RG_URL_MAX + 1] = "", c[RG_CODE_MAX + 1] = "";
    bool off = (!url || !url[0]) && (!code || !code[0]);      // both cleared: no source, nothing fetched
    if (off) ;
    else if (!rg_url_ok(url, u, sizeof u)) { snprintf(err, errn, "Address must be https://host.name (no login, query or ..)"); return false; }
    else if (!rg_code_ok(code, c, sizeof c)) { snprintf(err, errn, "Region code: 2-12 letters or digits, like SMF"); return false; }
    if (!s_lock) { snprintf(err, errn, "Region feed not running"); return false; }
    nvs_handle_t h;
    if (nvs_open("hxrgn", NVS_READWRITE, &h) != ESP_OK) { snprintf(err, errn, "Could not save"); return false; }
    bool w;
    if (off) {
        esp_err_t e = nvs_erase_key(h, "cfg");
        w = (e == ESP_OK || e == ESP_ERR_NVS_NOT_FOUND) && nvs_commit(h) == ESP_OK;
    } else {
        rg_cfg_blob_t b; rg_cfg_pack(u, c, &b);
        w = nvs_set_blob(h, "cfg", &b, sizeof b) == ESP_OK && nvs_commit(h) == ESP_OK;   // one record: atomic
    }
    if (w) { nvs_erase_key(h, "url"); nvs_erase_key(h, "code"); nvs_commit(h); }        // old format, best effort
    nvs_close(h);
    if (!w) { snprintf(err, errn, "Could not save"); return false; }
    LOCK();
    bool changed = strcmp(s_url, u) || strcmp(s_code, c);
    strlcpy(s_url, u, sizeof s_url); strlcpy(s_code, c, sizeof s_code);
    if (changed) {                                     // never show one server's numbers under another's name
        s_have = false; s_st.version++; s_st.updated = 0; s_st.updated_up_s = 0;
        if (s_task) { s_st.fails = 0; s_st.err[0] = 0; s_cfg_new = true; }   // no task: keep its "not enough memory"
    }
    UNLOCK();
    if (changed && s_task) xTaskNotifyGive(s_task);
    if (err && errn) err[0] = 0;
    return true;
}
