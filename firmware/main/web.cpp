// HTTPS dashboard + Wi-Fi updates.
// Security model:
//  - TLS only (port 443). The device makes its own P-256 key and self-signed certificate on first use.
//  - Sign-in with a random 10-character access code that is only shown on the device screen.
//    Wrong codes lock sign-in out with growing delays. Codes and session tokens are compared in constant time.
//  - Session cookie: 128-bit random, HttpOnly, Secure, SameSite=Strict, 12 h. A new code signs everyone out.
//  - Every POST needs the X-Hoptics header (a cross-site form can't send it) on top of the SameSite cookie.
//  - A request whose body is refused unread gets its connection closed, so nobody can hold the one server task
//    with a huge Content-Length (esp_http_server would otherwise read and discard the whole body).
//  - Updates: the image must be a Hoptics P4 app for this chip; ESP-IDF checks its hash; then a person must
//    tap Install on the touch screen. The bootloader rolls back if the new app never confirms itself.
#include <string.h>
#include <ctype.h>
#include "esp_vfs_fat.h"
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#include <stdio.h>
#include <stdarg.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_ota_ops.h"
#include "esp_https_server.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "nvs.h"
#include "mbedtls/pk.h"
#include "mbedtls/ecp.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/sha256.h"
#include "node.h"
#include "net.h"
#include "web.h"
#include "web_assets.h"
#include "theme.h"
#include "theme_web.h"
#include "mqtt_obs.h"
#include "diag.h"
#include "repstat.h"   // [R]
#include "map.h"
#include "chasqui.h"
#include "reach.h"
#include "reach_path.h"
#include "region.h"
#include "region_parse.h"
#include "cJSON.h"
#include "fieldtest_calc.h"   // [FT]
#include "hw.h"               // [FT] hw_sd_ok

static const char *TAG = "WEB";

static SemaphoreHandle_t s_lock;
static httpd_handle_t s_srv;
static char s_code[12];                 // "XXXXX-XXXXX"

// ---------------- small helpers ----------------
static void lock_init(void) {                 // race-safe one-time create, no FreeRTOS call inside a critical section
    if (__atomic_load_n(&s_lock, __ATOMIC_ACQUIRE)) return;
    SemaphoreHandle_t m = xSemaphoreCreateMutex(), expect = NULL;
    if (!__atomic_compare_exchange_n(&s_lock, &expect, m, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) vSemaphoreDelete(m);
}
static bool ct_equal(const char *a, const char *b, size_t n) {   // constant time for equal-length secrets
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}
static int rng(void *, unsigned char *out, size_t len) { esp_fill_random(out, len); return 0; }

// ---------------- access code ----------------
static const char ALPHA[] = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";   // 31 symbols, no 0/O/1/I/L
static void make_code(char *out) {
    int o = 0;
    while (o < 11) {
        if (o == 5) { out[o++] = '-'; continue; }
        uint8_t b; esp_fill_random(&b, 1);
        if (b >= 248) continue;                                  // 248 = 8*31: unbiased
        out[o++] = ALPHA[b % 31];
    }
    out[11] = 0;
}
static void code_load_locked(void) {
    if (s_code[0]) return;
    nvs_handle_t h;
    if (nvs_open("hxweb", NVS_READWRITE, &h) != ESP_OK) { make_code(s_code); return; }
    size_t n = sizeof s_code;
    if (nvs_get_str(h, "code", s_code, &n) != ESP_OK || strlen(s_code) != 11) {
        make_code(s_code); nvs_set_str(h, "code", s_code); nvs_commit(h);
    }
    nvs_close(h);
}
extern "C" void web_get_code(char *out, size_t n) {
    lock_init(); xSemaphoreTake(s_lock, portMAX_DELAY); code_load_locked(); strlcpy(out, s_code, n); xSemaphoreGive(s_lock);
}

// ---------------- sessions + sign-in limits ----------------
#define SESS_MAX 4
#define SESS_TTL_US (12LL * 3600 * 1000000)
typedef struct { char tok[33]; int64_t exp; } sess_t;
static sess_t s_sess[SESS_MAX];
static int s_fails; static int64_t s_lock_until;

extern "C" void web_new_code(void) {
    lock_init(); xSemaphoreTake(s_lock, portMAX_DELAY);
    make_code(s_code);
    nvs_handle_t h;
    if (nvs_open("hxweb", NVS_READWRITE, &h) == ESP_OK) { nvs_set_str(h, "code", s_code); nvs_commit(h); nvs_close(h); }
    memset(s_sess, 0, sizeof s_sess);
    s_fails = 0; s_lock_until = 0;
    xSemaphoreGive(s_lock);
}
static bool host_ok(httpd_req_t *r);
static bool session_ok(httpd_req_t *r) {
    if (!host_ok(r)) return false;
    char v[40]; size_t n = sizeof v;
    if (httpd_req_get_cookie_val(r, "hx", v, &n) != ESP_OK || strlen(v) != 32) return false;
    int64_t now = esp_timer_get_time(); bool ok = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < SESS_MAX; i++)
        if (s_sess[i].tok[0] && s_sess[i].exp > now && ct_equal(s_sess[i].tok, v, 32)) ok = true;
    xSemaphoreGive(s_lock);
    return ok;
}

// ---------------- responses ----------------
static void sec_headers(httpd_req_t *r) {
    httpd_resp_set_hdr(r, "Content-Security-Policy", "default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
    httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(r, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
}
static esp_err_t send_json(httpd_req_t *r, const char *status, const char *body) {
    sec_headers(r);
    if (status) httpd_resp_set_status(r, status);
    httpd_resp_set_type(r, "application/json");
    return httpd_resp_sendstr(r, body);
}
// Reply, then close the connection if the request carried a body we never read (see the note at the top).
static esp_err_t reply_close(httpd_req_t *r, const char *status, const char *body) {
    esp_err_t e = send_json(r, status, body);
    return r->content_len ? ESP_FAIL : e;
}
// The request must be addressed to this device by its IP (blocks DNS-rebinding style tricks), and a browser
// Origin, when sent, must match it.
static bool host_ok(httpd_req_t *r) {
    net_status_t ns; net_get_status(&ns);
    if (!ns.ip[0]) return false;
    char host[48];
    if (httpd_req_get_hdr_value_str(r, "Host", host, sizeof host) != ESP_OK) return false;
    char *colon = strchr(host, ':');
    if (colon) { if (strcmp(colon, ":443")) return false; *colon = 0; }
    if (strcmp(host, ns.ip)) return false;
    // An Origin too long for the buffer must fail too (a truncated read is not "no Origin")
    if (httpd_req_get_hdr_value_len(r, "Origin")) {
        char origin[64], want[64];
        if (httpd_req_get_hdr_value_str(r, "Origin", origin, sizeof origin) != ESP_OK) return false;
        snprintf(want, sizeof want, "https://%s", ns.ip);
        if (strcmp(origin, want)) return false;
    }
    return true;
}
static bool post_ok(httpd_req_t *r) {           // custom header: blocks cross-site form posts
    char v[4]; return host_ok(r) && httpd_req_get_hdr_value_str(r, "X-Hoptics", v, sizeof v) == ESP_OK && !strcmp(v, "1");
}
static esp_err_t deny(httpd_req_t *r) { return reply_close(r, "401 Unauthorized", "{\"ok\":false}"); }

// JSON builder with escaping (mesh names are untrusted)
typedef struct { char *b; size_t n, o; } jb_t;
static void jp(jb_t *j, const char *fmt, ...) {
    if (j->o >= j->n) return;
    va_list a; va_start(a, fmt); int k = vsnprintf(j->b + j->o, j->n - j->o, fmt, a); va_end(a);
    if (k > 0) j->o += (size_t)k < j->n - j->o ? (size_t)k : j->n - j->o - 1;
}
static void js(jb_t *j, const char *s) {           // quoted, escaped string
    jp(j, "\"");
    for (; *s && j->o + 8 < j->n; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') jp(j, "\\%c", c);
        else if (c < 0x20 || c == 0x7F || c == '<' || c == '>' || c == '&') jp(j, "\\u%04x", c);
        else { j->b[j->o++] = (char)c; j->b[j->o] = 0; }
    }
    jp(j, "\"");
}

// ---------------- OTA state ----------------
static web_ota_t s_ota;
static const esp_partition_t *s_ota_part;
static int64_t s_ota_deadline;
static void ota_set(int st, const char *note) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_ota.state = st; if (note) strlcpy(s_ota.note, note, sizeof s_ota.note);
    xSemaphoreGive(s_lock);
}
extern "C" void web_get_ota(web_ota_t *out) {
    lock_init(); xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_ota.state == OTA_CONFIRM && esp_timer_get_time() > s_ota_deadline) { s_ota.state = OTA_FAILED; strlcpy(s_ota.note, "Not confirmed on the device within 5 minutes", sizeof s_ota.note); }
    *out = s_ota;
    xSemaphoreGive(s_lock);
}
static void restart_task(void *) { vTaskDelay(pdMS_TO_TICKS(1500)); esp_restart(); }
extern "C" void web_ota_confirm(bool install) {
    lock_init(); xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ready = s_ota.state == OTA_CONFIRM && esp_timer_get_time() <= s_ota_deadline && s_ota_part;
    const esp_partition_t *part = s_ota_part;
    char ver[sizeof s_ota.version]; strlcpy(ver, s_ota.version, sizeof ver);
    // Claim the state now, under the lock, so no cancel or new upload can slip in before the restart
    if (ready && install) { s_ota.state = OTA_INSTALLING; s_ota.note[0] = 0; }
    xSemaphoreGive(s_lock);
    if (!ready) return;
    if (!install) { ota_set(OTA_IDLE, ""); return; }
    esp_err_t e = esp_ota_set_boot_partition(part);
    if (e != ESP_OK) { ota_set(OTA_FAILED, "Could not select the new version"); return; }
    ESP_LOGW(TAG, "installing %s, restarting", ver);
    hx_cmd_save_now();                                           // flush contacts/channels first
    xTaskCreate(restart_task, "rst", 2048, NULL, 5, NULL);
}

// ---------------- handlers ----------------
// The page's files are stored gzipped (tools/gz_web.py) and sent as they are: every browser unpacks them.
#define WEB_GZ(name) extern const char name##_s[] asm("_binary_" #name "_gz_start"), name##_e[] asm("_binary_" #name "_gz_end")
WEB_GZ(index_html); WEB_GZ(app_css); WEB_GZ(app_js); WEB_GZ(reach_js);
static esp_err_t send_gz(httpd_req_t *r, const char *type, const char *s, const char *e) {
    sec_headers(r); httpd_resp_set_type(r, type); httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
    return httpd_resp_send(r, s, e - s);
}
static esp_err_t h_index(httpd_req_t *r) { return send_gz(r, "text/html; charset=utf-8", index_html_s, index_html_e); }
static esp_err_t h_css(httpd_req_t *r) { return send_gz(r, "text/css", app_css_s, app_css_e); }
// The themes: the screen's own list and pictures (theme_list.h, themes/), so nothing is stored twice.
static esp_err_t h_theme_js(httpd_req_t *r) {
    uint32_t pics = 0; size_t n;
    for (int i = 0; i < TH_COUNT; i++) if (hx_theme_art(i, &n)) pics |= 1u << i;
    char *b = (char *)malloc(HX_THEME_JS_MAX);
    const int len = b ? hx_theme_js(b, HX_THEME_JS_MAX, pics) : -1;
    if (len < 0) { free(b); return httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "Low on memory"); }
    sec_headers(r); httpd_resp_set_type(r, "text/javascript");
    esp_err_t e = httpd_resp_send_chunk(r, b, len);
    free(b);
    if (e == ESP_OK) e = httpd_resp_send_chunk(r, WEB_THEME_JS, sizeof WEB_THEME_JS - 1);
    return e == ESP_OK ? httpd_resp_send_chunk(r, NULL, 0) : e;
}
static esp_err_t h_theme_jpg(httpd_req_t *r) {   // ?t= the theme's number
    char q[8], v[3]; size_t n = 0; const uint8_t *a = NULL;
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK && httpd_query_key_value(q, "t", v, sizeof v) == ESP_OK &&
        v[0] >= '0' && v[0] <= '9' && (!v[1] || (v[1] >= '0' && v[1] <= '9'))) a = hx_theme_art(atoi(v), &n);
    if (!a) return httpd_resp_send_404(r);
    sec_headers(r); httpd_resp_set_type(r, "image/jpeg");
    return httpd_resp_send(r, (const char *)a, (ssize_t)n);
}
static esp_err_t h_js(httpd_req_t *r) { return send_gz(r, "text/javascript", app_js_s, app_js_e); }

static esp_err_t h_login(httpd_req_t *r) {
    if (!post_ok(r)) return deny(r);
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int64_t wait = s_lock_until > now ? (s_lock_until - now) / 1000000 + 1 : 0;
    xSemaphoreGive(s_lock);
    char body[96];
    if (wait) { snprintf(body, sizeof body, "{\"ok\":false,\"wait\":%lld}", (long long)wait); return reply_close(r, "429 Too Many Requests", body); }
    if (r->content_len == 0 || r->content_len > 32) return deny(r);
    char in[33] = {0}; int got = 0;
    while (got < (int)r->content_len) { int k = httpd_req_recv(r, in + got, r->content_len - got); if (k <= 0) return ESP_FAIL; got += k; }
    // normalise: keep the code's alphabet, upper-case, put the dash back
    char norm[12] = {0}; int o = 0;
    for (int i = 0; in[i]; i++) {
        char c = in[i]; if (c >= 'a' && c <= 'z') c -= 32;
        if (c == '-' || c == ' ') continue;
        if (!strchr(ALPHA, c) || o >= 10) { o = -1; break; }      // anything else, or too long: reject
        norm[o < 5 ? o : o + 1] = c; o++;
    }
    norm[5] = '-';
    xSemaphoreTake(s_lock, portMAX_DELAY);
    code_load_locked();
    bool ok = o == 10 && ct_equal(norm, s_code, 11);
    char tok[33] = {0};
    if (ok) {
        s_fails = 0; s_lock_until = 0;
        uint8_t rb[16]; esp_fill_random(rb, sizeof rb);
        for (int i = 0; i < 16; i++) snprintf(tok + 2 * i, 3, "%02x", rb[i]);
        int slot = 0;                                            // reuse an expired slot, else the oldest
        for (int i = 0; i < SESS_MAX; i++) { if (s_sess[i].exp < s_sess[slot].exp) slot = i; }
        memcpy(s_sess[slot].tok, tok, 33); s_sess[slot].exp = now + SESS_TTL_US;
    } else {
        s_fails++;
        if (s_fails >= 5) { int64_t d = 30LL << (s_fails - 5 < 5 ? s_fails - 5 : 5); s_lock_until = now + d * 1000000; }  // 30 s .. 16 min
    }
    xSemaphoreGive(s_lock);
    memset(in, 0, sizeof in); memset(norm, 0, sizeof norm);
    if (!ok) { ESP_LOGW(TAG, "wrong access code"); vTaskDelay(pdMS_TO_TICKS(400)); return deny(r); }
    char cookie[96];
    snprintf(cookie, sizeof cookie, "hx=%s; Path=/; Max-Age=43200; Secure; HttpOnly; SameSite=Strict", tok);
    httpd_resp_set_hdr(r, "Set-Cookie", cookie);
    esp_err_t e = send_json(r, NULL, "{\"ok\":true}");
    memset(tok, 0, sizeof tok); memset(cookie, 0, sizeof cookie);
    return e;
}
static esp_err_t h_logout(httpd_req_t *r) {
    if (!post_ok(r)) return deny(r);
    char v[40]; size_t n = sizeof v;
    if (httpd_req_get_cookie_val(r, "hx", v, &n) == ESP_OK && strlen(v) == 32) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int i = 0; i < SESS_MAX; i++) if (s_sess[i].tok[0] && ct_equal(s_sess[i].tok, v, 32)) memset(&s_sess[i], 0, sizeof s_sess[i]);
        xSemaphoreGive(s_lock);
    }
    httpd_resp_set_hdr(r, "Set-Cookie", "hx=; Path=/; Max-Age=0; Secure; HttpOnly; SameSite=Strict");
    return send_json(r, NULL, "{\"ok\":true}");
}

static const char *ptype(uint8_t t) {
    static const char *n[16] = {"REQ", "RESP", "TXT", "ACK", "ADVERT", "GRP TXT", "GRP DATA", "ANON", "PATH", "TRACE", "MULTI", "CTRL", "?", "?", "?", "RAW"};
    return n[t & 15];
}
static const char *ctype(uint8_t t) { static const char *n[] = {"?", "Chat", "Repeater", "Room", "Sensor"}; return t <= 4 ? n[t] : "?"; }

static inline double F(double x) { return isfinite(x) ? x : 0; }   // JSON has no NaN/Inf
static esp_err_t h_status(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    // Worst case is about 21 KB: 40 contacts whose (hostile) names escape 6x, each with repeater stats, + 20 packets.
    const size_t CAP = 32768;
    char *b = (char *)heap_caps_malloc(CAP, MALLOC_CAP_SPIRAM);
    hx_pkt_t *pk = (hx_pkt_t *)heap_caps_malloc(sizeof(hx_pkt_t) * 20, MALLOC_CAP_SPIRAM);
    hx_contact_t *ct = (hx_contact_t *)heap_caps_malloc(sizeof(hx_contact_t) * 40, MALLOC_CAP_SPIRAM);
    if (!b || !pk || !ct) { free(b); free(pk); free(ct); return send_json(r, "503 Service Unavailable", "{}"); }
    jb_t j = {b, CAP, 0}; b[0] = 0;
    hx_status_t st; hx_get_status(&st);
    net_status_t ns; net_get_status(&ns);
    web_ota_t ota; web_get_ota(&ota);
    const esp_partition_t *run = esp_ota_get_running_partition(), *nxt = esp_ota_get_next_update_partition(NULL);
    float air = st.uptime_s ? 100.0f * st.airtime_ms / (st.uptime_s * 1000.0f) : 0;
    jp(&j, "{\"ver\":"); js(&j, esp_app_get_description()->version);
    jp(&j, ",\"name\":"); js(&j, st.named ? st.name : "");
    jp(&j, ",\"id\":\"%s\",\"up\":%lu", st.pub_hex, (unsigned long)st.uptime_s);
    jp(&j, ",\"radio\":{\"tag\":\"%s\",\"ok\":%s,\"freq\":%.3f,\"bw\":%.1f,\"sf\":%u,\"cr\":%u,\"pwr\":%d,\"rx\":%lu,\"tx\":%lu,\"err\":%lu,\"err_weak\":%lu,\"err_strong\":%lu,\"noise\":%d,\"air\":%.3f}",
       st.preset < HX_PRESET_N ? HX_PRESETS[st.preset].tag : "CUSTOM", st.radio_ok ? "true" : "false", F(st.freq), F(st.bw), st.sf, st.cr, st.tx_power, (unsigned long)st.rx, (unsigned long)st.tx, (unsigned long)st.rx_err, (unsigned long)st.rx_err_weak, (unsigned long)st.rx_err_strong, st.noise_floor, F(air));
    jp(&j, ",\"gps\":{\"data\":%s,\"view\":%u,\"fix\":%s,\"sats\":%u,\"hdop\":%.1f,\"lat\":%.6f,\"lon\":%.6f,\"share\":%s}", st.gps_data ? "true" : "false", st.gps_view, st.gps_fix ? "true" : "false", st.sats, F(st.hdop), st.gps_fix ? F(st.lat) : 0.0, st.gps_fix ? F(st.lon) : 0.0, hx_get_share_pos() ? "true" : "false");
    jp(&j, ",\"wifi\":{\"ssid\":"); js(&j, ns.ssid); jp(&j, ",\"ip\":"); js(&j, ns.ip); jp(&j, ",\"rssi\":%d}", ns.rssi);
    jp(&j, ",\"heap\":{\"int\":%u,\"ps\":%u,\"int_min\":%u,\"int_big\":%u}", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
       (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
       (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    { uint8_t rs[DIAG_RESETS]; int rn = diag_resets(rs, DIAG_RESETS);
      jp(&j, ",\"diag\":{\"boots\":%lu,\"wifi_drops\":%lu,\"rejoins\":%lu,\"resets\":[", (unsigned long)diag_boot_count(), (unsigned long)ns.drops, (unsigned long)ns.rejoins);
      for (int i = 0; i < rn; i++) { jp(&j, "%s", i ? "," : ""); js(&j, diag_reason_name(rs[i])); }
      jp(&j, "]}"); }
    jp(&j, ",\"app\":{\"run\":"); js(&j, run ? run->label : "?"); jp(&j, ",\"next\":"); js(&j, nxt ? nxt->label : "?");
    { esp_ota_img_states_t ps; bool pend = run && esp_ota_get_state_partition(run, &ps) == ESP_OK && ps == ESP_OTA_IMG_PENDING_VERIFY;
      jp(&j, ",\"pend\":%s}", pend ? "true" : "false"); }   // new version still proving itself (rolls back if it fails)
    jp(&j, ",\"ota\":{\"state\":%d,\"pct\":%d,\"ver\":", ota.state, ota.pct); js(&j, ota.version); jp(&j, ",\"note\":"); js(&j, ota.note); jp(&j, "}");
    { mqtt_slot_state_t ms[MQTT_SLOTS]; uint32_t drop = 0; mqtt_obs_get_state(ms, &drop);
      jp(&j, ",\"mqtt\":{\"dropped\":%lu,\"slots\":[", (unsigned long)drop);
      for (int i = 0; i < MQTT_SLOTS; i++) { jp(&j, "%s{\"on\":%s,\"up\":%s,\"sent\":%lu,\"drops\":%lu,\"down\":%lu,\"note\":", i ? "," : "", ms[i].enabled ? "true" : "false", ms[i].connected ? "true" : "false", (unsigned long)ms[i].sent, (unsigned long)ms[i].drops, (unsigned long)ms[i].down_s); js(&j, ms[i].note); jp(&j, "}"); }
      jp(&j, "]}"); }
    uint64_t now_ms = esp_timer_get_time() / 1000;
    int pn = hx_get_packets(pk, 20);
    jp(&j, ",\"packets\":[");
    for (int i = 0; i < pn; i++) {
        const hx_pkt_t *p = &pk[i];
        jp(&j, "%s{\"age\":%lu,\"tx\":%s,\"type\":\"%s\",\"hops\":%u,\"via\":", i ? "," : "", (unsigned long)(((uint32_t)now_ms - p->t_ms) / 1000), p->tx ? "true" : "false", ptype(p->ptype), p->hops);
        js(&j, p->via); jp(&j, ",\"rssi\":%.1f,\"snr\":%.2f,\"len\":%u}", F(p->rssi), F(p->snr), p->len);
    }
    int cn = hx_get_contacts(ct, 40);
    jp(&j, "],\"contacts\":[");
    for (int i = 0; i < cn; i++) {
        long age = (st.clock_set && ct[i].last_heard && ct[i].last_heard <= st.clock) ? (long)(st.clock - ct[i].last_heard) : -1;
        jp(&j, "%s{\"name\":", i ? "," : ""); js(&j, ct[i].name);
        jp(&j, ",\"type\":\"%s\",\"hops\":%u,\"heard\":%ld", ctype(ct[i].type), ct[i].path_len == 0xFF ? 255u : (unsigned)(ct[i].path_len & 63), age);   // low 6 bits = hops; top bits = hash size
        rs_entry_t re;                                                    // [R] last repeater stats (numbers only)
        if (ct[i].type == 2 && repstat_get(ct[i].pub, &re))
            jp(&j, ",\"rs\":{\"age\":%lu,\"mv\":%u,\"up\":%lu,\"noise\":%d,\"rx\":%lu,\"tx\":%lu,\"air\":%lu,\"dups\":%lu,\"q\":%u}",
               (unsigned long)(((uint32_t)now_ms - re.t_ms) / 1000), re.cur.batt_mv, (unsigned long)re.cur.up_s, re.cur.noise_ok ? re.cur.noise : 0,
               (unsigned long)re.cur.recv, (unsigned long)re.cur.sent, (unsigned long)re.cur.air_tx_s,
               (unsigned long)((uint32_t)re.cur.dup_flood + re.cur.dup_direct), re.cur.queue);
        jp(&j, "}");
    }
    jp(&j, "]}");
    // never send cut-off JSON (it would break the whole page): a full buffer means it didn't fit
    esp_err_t e = j.o + 1 < CAP ? send_json(r, NULL, b) : send_json(r, "503 Service Unavailable", "{}");
    if (j.o + 1 >= CAP) ESP_LOGW(TAG, "status did not fit in %u bytes", (unsigned)CAP);
    free(b); free(pk); free(ct);
    return e;
}

static esp_err_t h_ota_cancel(httpd_req_t *r) {
    if (!session_ok(r) || !post_ok(r)) return deny(r);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_ota.state == OTA_CONFIRM || s_ota.state == OTA_FAILED) { s_ota.state = OTA_IDLE; s_ota.note[0] = 0; }
    xSemaphoreGive(s_lock);
    return send_json(r, NULL, "{\"ok\":true}");
}

static esp_err_t h_mqtt_get(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    mqtt_cfg_t c; mqtt_obs_get_cfg(&c);
    char b[1024]; jb_t j = {b, sizeof b, 0}; b[0] = 0;      // worst case ~700 B: a 63-character username of "<" escapes 6x
    jp(&j, "{\"on\":%s,\"lm_on\":%s,\"c_on\":%s,\"iata\":", c.on ? "true" : "false", c.lm_on ? "true" : "false", c.c_on ? "true" : "false");
    js(&j, c.iata); jp(&j, ",\"c_url\":"); js(&j, c.c_url); jp(&j, ",\"c_auth\":%u,\"c_user\":", c.c_auth); js(&j, c.c_user);
    jp(&j, ",\"c_pass_set\":%s}", c.c_pass_set ? "true" : "false");
    return j.o + 1 < sizeof b ? send_json(r, NULL, b) : send_json(r, "503 Service Unavailable", "{}");
}
static bool jbool(const cJSON *o, const char *k, bool d) { const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k); return cJSON_IsBool(v) ? cJSON_IsTrue(v) : d; }
// A text field: missing = keep 'out' as it is; anything but a string, or too long, is refused with its own message.
static bool jstr(const cJSON *o, const char *k, const char *what, char *out, size_t n, char *err, size_t en) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!v) return true;
    if (!cJSON_IsString(v) || !v->valuestring) { snprintf(err, en, "%s must be text", what); return false; }
    if (strlen(v->valuestring) >= n) { snprintf(err, en, "%s is too long (at most %u characters)", what, (unsigned)(n - 1)); return false; }
    strlcpy(out, v->valuestring, n); return true;
}
static esp_err_t h_mqtt_post(httpd_req_t *r) {
    if (!session_ok(r) || !post_ok(r)) return deny(r);
    if (r->content_len == 0 || r->content_len > 1024) return reply_close(r, "400 Bad Request", "{\"ok\":false,\"msg\":\"Bad request\"}");
    char *body = (char *)calloc(1, r->content_len + 1);
    if (!body) return reply_close(r, "503 Service Unavailable", "{}");
    int got = 0;
    while (got < (int)r->content_len) { int k = httpd_req_recv(r, body + got, r->content_len - got); if (k <= 0) { free(body); return ESP_FAIL; } got += k; }
    cJSON *o = cJSON_ParseWithLength(body, r->content_len);
    memset(body, 0, r->content_len); free(body);
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return send_json(r, "400 Bad Request", "{\"ok\":false,\"msg\":\"Bad request\"}"); }
    mqtt_cfg_t c; mqtt_obs_get_cfg(&c);
    c.on = jbool(o, "on", c.on); c.lm_on = jbool(o, "lm_on", c.lm_on); c.c_on = jbool(o, "c_on", c.c_on);
    char err[96] = "Bad request";
    bool ok = jstr(o, "iata", "Region code", c.iata, sizeof c.iata, err, sizeof err) &&
              jstr(o, "c_url", "Server address", c.c_url, sizeof c.c_url, err, sizeof err) &&
              jstr(o, "c_user", "Username", c.c_user, sizeof c.c_user, err, sizeof err);
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(o, "c_auth");
    if (ok && a) {
        if (cJSON_IsNumber(a) && a->valuedouble >= 0 && a->valuedouble <= (double)MQTT_AUTH_USERPASS && a->valuedouble == (double)a->valueint) c.c_auth = (uint8_t)a->valueint;
        else { ok = false; snprintf(err, sizeof err, "Bad sign-in type"); }
    }
    char pw[96] = ""; const char *newpw = NULL;
    if (ok && jbool(o, "c_pass_clear", false)) newpw = pw;
    else if (ok && jstr(o, "c_pass", "Password", pw, sizeof pw, err, sizeof err)) { if (pw[0]) newpw = pw; }
    else ok = false;
    if (ok) ok = mqtt_obs_set_cfg(&c, newpw, err, sizeof err);
    memset(pw, 0, sizeof pw);
    { cJSON *pv = cJSON_GetObjectItemCaseSensitive(o, "c_pass"); if (cJSON_IsString(pv) && pv->valuestring) memset(pv->valuestring, 0, strlen(pv->valuestring)); }
    cJSON_Delete(o);
    char out[160]; jb_t j = {out, sizeof out, 0}; out[0] = 0;
    jp(&j, "{\"ok\":%s,\"msg\":", ok ? "true" : "false"); js(&j, ok ? "Saved" : err); jp(&j, "}");
    return send_json(r, ok ? NULL : "400 Bad Request", out);
}

// Radio settings: GET = in use + the preset and band lists; POST = change (preset index, or -1 with custom values)
static esp_err_t h_radio_get(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    hx_radio_cfg_t c; hx_radio_get(&c);
    char *b = (char *)malloc(3072); if (!b) return send_json(r, "503 Service Unavailable", "{}");
    jb_t j = {b, 3072, 0}; b[0] = 0;
    jp(&j, "{\"cur\":{\"preset\":%d,\"freq\":%.3f,\"bw\":%.1f,\"sf\":%u,\"cr\":%u,\"tx\":%d,\"ph\":%u,\"band\":%u},\"presets\":[",
       c.preset < HX_PRESET_N ? (int)c.preset : -1, F(c.freq), F(c.bw), c.sf, c.cr, c.tx, c.path_hash, c.band);
    for (int i = 0; i < HX_PRESET_N; i++) {
        const hx_preset_t *p = &HX_PRESETS[i];
        jp(&j, "%s{\"name\":", i ? "," : ""); js(&j, p->name);
        jp(&j, ",\"freq\":%.3f,\"bw\":%.1f,\"sf\":%u,\"cr\":%u,\"band\":%u}", F(p->freq), F(p->bw), p->sf, p->cr, p->band);
    }
    jp(&j, "],\"bands\":[");
    for (int i = 0; i < HX_BAND_N; i++) { jp(&j, i ? "," : ""); js(&j, HX_BANDS[i].name); }
    jp(&j, "],\"tx_min\":%d,\"tx_max\":%d}", HX_TX_MIN, HX_TX_MAX);
    esp_err_t e = j.o + 1 < 3072 ? send_json(r, NULL, b) : send_json(r, "503 Service Unavailable", "{}");
    free(b); return e;
}
// A whole number in [lo, hi] (a missing key keeps *out).
static bool jint(const cJSON *o, const char *k, int lo, int hi, int *out) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!v) return true;
    if (!cJSON_IsNumber(v) || v->valuedouble != (double)v->valueint || v->valueint < lo || v->valueint > hi) return false;
    *out = v->valueint; return true;
}
static esp_err_t h_radio_post(httpd_req_t *r) {
    if (!session_ok(r) || !post_ok(r)) return deny(r);
    if (r->content_len == 0 || r->content_len > 512) return reply_close(r, "400 Bad Request", "{\"ok\":false,\"msg\":\"Bad request\"}");
    char body[513] = {};
    int got = 0;
    while (got < (int)r->content_len) { int k = httpd_req_recv(r, body + got, r->content_len - got); if (k <= 0) return ESP_FAIL; got += k; }
    cJSON *o = cJSON_ParseWithLength(body, r->content_len);
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return send_json(r, "400 Bad Request", "{\"ok\":false,\"msg\":\"Bad request\"}"); }
    hx_radio_cfg_t c; hx_radio_get(&c);
    int preset = -1, sf = c.sf, cr = c.cr, tx = c.tx, ph = c.path_hash, band = c.band;
    char err[96] = "Bad request";
    bool ok = jint(o, "preset", -1, HX_PRESET_N - 1, &preset) && jint(o, "sf", 0, 255, &sf) && jint(o, "cr", 0, 255, &cr) &&
              jint(o, "tx", -128, 127, &tx) && jint(o, "ph", 0, 255, &ph) && jint(o, "band", 0, 255, &band);
    if (ok) {
        if (preset >= 0) c = hx_radio_from_preset(preset, (int8_t)tx, (uint8_t)ph);
        else {
            const cJSON *f = cJSON_GetObjectItemCaseSensitive(o, "freq"), *w = cJSON_GetObjectItemCaseSensitive(o, "bw");
            if (!cJSON_IsNumber(f) || !cJSON_IsNumber(w)) { ok = false; snprintf(err, sizeof err, "Custom needs freq and bw"); }
            else { c.preset = HX_PRESET_CUSTOM; c.freq = (float)f->valuedouble; c.bw = (float)w->valuedouble; c.sf = (uint8_t)sf; c.cr = (uint8_t)cr; c.band = (uint8_t)band; }
            c.tx = (int8_t)tx; c.path_hash = (uint8_t)ph; c.ver = HX_RADIO_VER;
        }
        if (ok) ok = hx_radio_set(&c, err, sizeof err);
    }
    cJSON_Delete(o);
    char out[160]; jb_t j = {out, sizeof out, 0}; out[0] = 0;
    jp(&j, "{\"ok\":%s,\"msg\":", ok ? "true" : "false"); js(&j, ok ? "Retuning now. Saved." : err); jp(&j, "}");
    return send_json(r, ok ? NULL : "400 Bad Request", out);
}

// Reach (web/reach.js): GET /api/reach/data is what this console has heard, sent and knows; POST /api/reach asks the Region
// page's server one question, GET /api/reach?id= hands over its reply once; POST /api/trace and GET /api/trace. The page
// never gives an address: it names a lookup, and the path is built from checked values (reach_path.h). The server's reply
// goes on as it came, as JSON with nosniff; the page checks every field.
static esp_err_t h_reach_js(httpd_req_t *r) { return send_gz(r, "text/javascript", reach_js_s, reach_js_e); }
static void jhex(jb_t *j, const uint8_t *b, int n) { for (int i = 0; i < n; i++) jp(j, "%02x", b[i]); }
static esp_err_t h_reach_data(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    const size_t CAP = 160 * 1024;                          // 350 contacts whose names all escape 6x, 64 packets, 24 sent
    char *b = (char *)heap_caps_malloc(CAP, MALLOC_CAP_SPIRAM);
    hx_pkt_t *pk = (hx_pkt_t *)heap_caps_malloc(sizeof(hx_pkt_t) * HX_PKT_HIST, MALLOC_CAP_SPIRAM);
    hx_contact_t *ct = (hx_contact_t *)heap_caps_malloc(sizeof(hx_contact_t) * HX_UI_CONTACTS, MALLOC_CAP_SPIRAM);
    rx_sent_t *sn = (rx_sent_t *)heap_caps_malloc(sizeof(rx_sent_t) * RX_SENT_MAX, MALLOC_CAP_SPIRAM);
    if (!b || !pk || !ct || !sn) { free(b); free(pk); free(ct); free(sn); return send_json(r, "503 Service Unavailable", "{}"); }
    jb_t j = {b, CAP, 0}; b[0] = 0;
    hx_status_t st; hx_get_status(&st);
    uint8_t me[32]; hx_node_pubkey(me);
    char url[RG_URL_MAX + 1], code[RG_CODE_MAX + 1], host[64] = "";
    region_get_cfg(url, sizeof url, code, sizeof code);
    if (url[0]) rg_host(url, host, sizeof host);
    jp(&j, "{\"name\":"); js(&j, st.named ? st.name : ""); jp(&j, ",\"key\":\""); jhex(&j, me, 32);
    jp(&j, "\",\"sf\":%u,\"server\":", st.sf); js(&j, host);
    if (st.gps_fix) jp(&j, ",\"lat\":%.6f,\"lon\":%.6f", F(st.lat), F(st.lon));
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    jp(&j, ",\"sent\":[");
    int n = hx_get_sent(sn, RX_SENT_MAX);
    for (int i = 0; i < n; i++) {
        jp(&j, "%s{\"id\":%lu,\"age\":%lu,\"ty\":%u,\"rt\":%u,\"h\":\"", i ? "," : "", (unsigned long)sn[i].id, (unsigned long)((now - sn[i].t_ms) / 1000), sn[i].ptype, sn[i].route);
        jhex(&j, sn[i].hash, 8); jp(&j, "\",\"by\":[");
        for (int k = 0; k < sn[i].n_by && k < RX_BY_MAX; k++) {
            jp(&j, "%s[\"", k ? "," : ""); jhex(&j, sn[i].by[k].code, sn[i].by[k].hs == 1 ? 1 : 2); jp(&j, "\",%.2f]", sn[i].by[k].snr4 / 4.0);
        }
        jp(&j, "]}");
    }
    jp(&j, "],\"packets\":[");
    n = hx_get_packets(pk, HX_PKT_HIST); bool first = true;
    for (int i = 0; i < n; i++) {
        const hx_pkt_t *p = &pk[i];
        if (p->tx) continue;                                // the sent log has those
        int hs = p->hash_size < 1 ? 1 : p->hash_size > 3 ? 3 : p->hash_size, len = p->path_len > sizeof p->path ? (int)sizeof p->path : p->path_len;
        jp(&j, "%s{\"age\":%lu,\"ty\":%u,\"rt\":%u,\"snr\":%.2f,\"n\":%u,\"h\":\"", first ? "" : ",", (unsigned long)((now - p->t_ms) / 1000), p->ptype, p->route, F(p->snr), p->hops);
        first = false; jhex(&j, p->hash, 8); jp(&j, "\",\"p\":[");
        for (int k = 0; (k + 1) * hs <= len; k++) { jp(&j, "%s\"", k ? "," : ""); jhex(&j, p->path + k * hs, hs); jp(&j, "\""); }
        jp(&j, "]}");
    }
    jp(&j, "],\"nodes\":[");
    n = hx_get_contacts(ct, HX_UI_CONTACTS);
    for (int i = 0; i < n; i++) {
        jp(&j, "%s{\"k\":\"", i ? "," : ""); jhex(&j, ct[i].pub, 6); jp(&j, "\",\"n\":"); js(&j, ct[i].name);
        jp(&j, ",\"t\":%u,\"heard\":%s", ct[i].type, ct[i].last_heard ? "true" : "false");
        if (ct[i].lat || ct[i].lon) jp(&j, ",\"lat\":%.6f,\"lon\":%.6f", ct[i].lat / 1e6, ct[i].lon / 1e6);
        jp(&j, "}");
    }
    jp(&j, "]}");
    esp_err_t e = j.o + 1 < CAP ? send_json(r, NULL, b) : send_json(r, "503 Service Unavailable", "{}");   // never cut-off JSON
    free(b); free(pk); free(ct); free(sn); return e;
}
// a small JSON object body; NULL (answered already) when it isn't one
static cJSON *small_body(httpd_req_t *r, esp_err_t *e) {
    if (r->content_len == 0 || r->content_len > 640) { *e = reply_close(r, "400 Bad Request", "{\"error\":\"Bad request\"}"); return NULL; }
    char body[641] = {}; int got = 0;
    while (got < (int)r->content_len) { int k = httpd_req_recv(r, body + got, r->content_len - got); if (k <= 0) { *e = ESP_FAIL; return NULL; } got += k; }
    cJSON *o = cJSON_ParseWithLength(body, r->content_len);
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); *e = send_json(r, "400 Bad Request", "{\"error\":\"Bad request\"}"); return NULL; }
    return o;
}
static esp_err_t h_reach_ask(httpd_req_t *r) {
    if (!session_ok(r) || !post_ok(r)) return deny(r);
    esp_err_t e; cJSON *o = small_body(r, &e);
    if (!o) return e;
    const cJSON *k = cJSON_GetObjectItemCaseSensitive(o, "k"), *a = cJSON_GetObjectItemCaseSensitive(o, "a"), *d = cJSON_GetObjectItemCaseSensitive(o, "d");
    int days = cJSON_IsNumber(d) && d->valuedouble >= 0 && d->valuedouble <= 7 ? (int)d->valuedouble : 0;
    char path[hxreach::kReachPath], err[72] = "Bad request"; uint32_t id = 0;
    if (cJSON_IsString(k) && cJSON_IsString(a) && hxreach::reachPath(k->valuestring, a->valuestring, days, path, sizeof path)) id = reach_web_ask(path, err, sizeof err);
    cJSON_Delete(o);
    char out[110];
    if (id) snprintf(out, sizeof out, "{\"id\":%lu}", (unsigned long)id); else snprintf(out, sizeof out, "{\"error\":\"%s\"}", err);   // one of our own texts
    return send_json(r, id ? NULL : !strcmp(err, "busy") ? "429 Too Many Requests" : "400 Bad Request", out);
}
static esp_err_t h_reach_get(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    char q[24], v[12] = "", err[72] = ""; char *b = NULL; size_t n = 0;
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) httpd_query_key_value(q, "id", v, sizeof v);
    int s = reach_web_take((uint32_t)strtoul(v, NULL, 10), &b, &n, err, sizeof err);
    if (!s) return send_json(r, "202 Accepted", "{\"busy\":true}");
    if (s < 0) { char out[110]; snprintf(out, sizeof out, "{\"error\":\"%s\"}", err); return send_json(r, "502 Bad Gateway", out); }   // our own texts
    sec_headers(r); httpd_resp_set_type(r, "application/json");
    esp_err_t e = httpd_resp_send(r, b, n);
    heap_caps_free(b); return e;
}
static uint32_t s_tr_seq;                                    // the trace result's number when the page's trace was asked for
static int64_t s_tr_at;
static esp_err_t h_trace_post(httpd_req_t *r) {              // {"p":"a451a4"}: 1-byte codes, there and back
    if (!session_ok(r) || !post_ok(r)) return deny(r);
    esp_err_t e; cJSON *o = small_body(r, &e);
    if (!o) return e;
    const cJSON *p = cJSON_GetObjectItemCaseSensitive(o, "p");
    uint8_t path[16]; int n = 0; const char *s = cJSON_IsString(p) ? p->valuestring : ""; size_t L = strnlen(s, 33);
    bool ok = L >= 2 && L <= 32 && L % 2 == 0;
    for (size_t i = 0; ok && i < L; i += 2) { int a = hxreach::hexVal(s[i]), c = hxreach::hexVal(s[i + 1]); if (a < 0 || c < 0) ok = false; else path[n++] = (uint8_t)(a << 4 | c); }
    cJSON_Delete(o);
    if (!ok) return send_json(r, "400 Bad Request", "{\"error\":\"Bad request\"}");
    hx_trace_t t; hx_get_trace(&t);
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    if (t.state == HX_TR_WAIT || (t.t_start_ms && now - t.t_start_ms < HX_TRACE_GAP_MS)) return send_json(r, "429 Too Many Requests", "{\"error\":\"Traces are spaced 15 s apart: try again shortly\"}");
    s_tr_seq = t.seq; s_tr_at = esp_timer_get_time();
    hx_cmd_trace(path, n, 1);
    return send_json(r, NULL, "{\"ok\":true}");
}
static esp_err_t h_trace_get(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    hx_trace_t t; hx_get_trace(&t);
    bool fresh = t.seq != s_tr_seq, done = fresh && t.state == HX_TR_DONE && t.snr_n == t.n + 1;
    bool wait = (!fresh && esp_timer_get_time() - s_tr_at < 5000000) || (fresh && t.state == HX_TR_WAIT);   // the command is on its way, or the packet is
    char out[400]; jb_t j = {out, sizeof out, 0}; out[0] = 0;
    jp(&j, "{\"busy\":%s,\"done\":%s", wait ? "true" : "false", done ? "true" : "false");
    if (done) { jp(&j, ",\"snr\":["); for (int i = 0; i < t.n && i < HX_TRACE_MAX; i++) jp(&j, "%s%.2f", i ? "," : "", t.snr4[i] / 4.0); jp(&j, "],\"back\":%.2f", t.snr4[t.n] / 4.0); }
    jp(&j, "}");
    return send_json(r, NULL, out);
}
static esp_err_t h_advert(httpd_req_t *r) {                  // one flood advert, at most one a minute
    if (!session_ok(r) || !post_ok(r)) return deny(r);
    static int64_t last; int64_t now = esp_timer_get_time();
    if (last && now - last < 60 * 1000000LL) {
        char out[96]; snprintf(out, sizeof out, "{\"error\":\"Wait %d s: adverts are spaced out to keep the channel clear\"}", (int)((60 * 1000000LL - (now - last)) / 1000000) + 1);
        return send_json(r, "429 Too Many Requests", out);
    }
    last = now; hx_cmd_advert(true);
    return send_json(r, NULL, "{\"ok\":true}");
}

// Chasqui: the team picture (GET) and the command post's actions (POST). The team code and key are never in either:
// creating, joining and leaving a team, and showing its code, stay on the touch screen.
static esp_err_t h_chq_get(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    const size_t CAP = 40960;
    char *b = (char *)heap_caps_malloc(CAP, MALLOC_CAP_SPIRAM);
    if (!b) return send_json(r, "503 Service Unavailable", "{}");
    size_t n = chq_web_json(b, CAP);
    esp_err_t e = n ? send_json(r, NULL, b) : send_json(r, "503 Service Unavailable", "{}");
    free(b); return e;
}
static bool jstr(const cJSON *o, const char *k, char *out, size_t n) {     // a string under n bytes (a missing key: "")
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    out[0] = 0;
    if (!v) return true;
    if (!cJSON_IsString(v) || !v->valuestring || strlen(v->valuestring) >= n) return false;
    strlcpy(out, v->valuestring, n); return true;
}
static esp_err_t h_chq_post(httpd_req_t *r) {
    if (!session_ok(r) || !post_ok(r)) return deny(r);
    if (r->content_len == 0 || r->content_len > 1024) return reply_close(r, "400 Bad Request", "{\"ok\":false,\"msg\":\"Bad request\"}");
    char body[1025] = {};
    int got = 0;
    while (got < (int)r->content_len) { int k = httpd_req_recv(r, body + got, r->content_len - got); if (k <= 0) return ESP_FAIL; got += k; }
    cJSON *o = cJSON_ParseWithLength(body, r->content_len);
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return send_json(r, "400 Bad Request", "{\"ok\":false,\"msg\":\"Bad request\"}"); }
    static const struct { const char *name; uint8_t op; } OPS[] = {
        {"status", CW_STATUS}, {"help", CW_HELP}, {"pos", CW_POS}, {"roll", CW_ROLL}, {"reroll", CW_REROLL}, {"ack", CW_ACK},
        {"mark", CW_MARK}, {"unmark", CW_UNMARK}, {"role", CW_ROLE}, {"labels", CW_LABELS}, {"quicks", CW_QUICKS}};
    chq_wcmd_t c; memset(&c, 0, sizeof c);
    char op[12]; bool ok = jstr(o, "op", op, sizeof op);
    for (size_t i = 0; ok && i < sizeof OPS / sizeof OPS[0]; i++) if (!strcmp(op, OPS[i].name)) c.op = OPS[i].op;
    ok = ok && c.op && jint(o, "n", 0, 31, &c.n) && jstr(o, "a", c.a, sizeof c.a) && jstr(o, "s", c.s, sizeof c.s);
    if (ok && c.op == CW_MARK) {
        const cJSON *la = cJSON_GetObjectItemCaseSensitive(o, "lat"), *lo = cJSON_GetObjectItemCaseSensitive(o, "lon");
        ok = cJSON_IsNumber(la) && cJSON_IsNumber(lo) && la->valuedouble >= -90 && la->valuedouble <= 90 && lo->valuedouble >= -180 && lo->valuedouble <= 180;
        if (ok) { c.lat = la->valuedouble; c.lon = lo->valuedouble; }
    }
    cJSON_Delete(o);
    if (!ok) return send_json(r, "400 Bad Request", "{\"ok\":false,\"msg\":\"Bad request\"}");
    if (!chq_web_post(&c)) return send_json(r, "503 Service Unavailable", "{\"ok\":false,\"msg\":\"The console is busy: try again\"}");
    return send_json(r, NULL, "{\"ok\":true,\"msg\":\"Sent to the console\"}");
}

// Diagnostics: /api/tile?src=mem -> raw RGB565 of the centre tile; ?src=sd -> its saved PNG
static esp_err_t h_tile(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    char q[32] = "", src[8] = "mem";
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) httpd_query_key_value(q, "src", src, sizeof src);
    uint16_t *px = (uint16_t *)heap_caps_malloc(256 * 256 * 2, MALLOC_CAP_SPIRAM);
    if (!px) return send_json(r, "503 Service Unavailable", "{}");
    int z, x, y; bool ok = map_debug_center(px, &z, &x, &y);
    if (!ok) { free(px); return send_json(r, "404 Not Found", "{\"msg\":\"open the Map tab first\"}"); }
    char hdr[32]; snprintf(hdr, sizeof hdr, "%d/%d/%d", z, x, y);
    sec_headers(r); httpd_resp_set_hdr(r, "X-Tile", hdr);
    esp_err_t e;
    if (!strcmp(src, "sd")) {
        char path[48]; snprintf(path, sizeof path, "/sd/tiles/%d/%d/%d.png", z, x, y);
        FILE *f = fopen(path, "rb"); int n = f ? (int)fread(px, 1, 256 * 256 * 2, f) : 0; if (f) fclose(f);
        if (n <= 0) { free(px); return send_json(r, "404 Not Found", "{\"msg\":\"not on SD\"}"); }
        httpd_resp_set_type(r, "image/png"); e = httpd_resp_send(r, (const char *)px, n);
    } else { httpd_resp_set_type(r, "application/octet-stream"); e = httpd_resp_send(r, (const char *)px, 256 * 256 * 2); }
    free(px);
    return e;
}

// ==== [FT] field test CSVs on the SD card: list, and download one (GET only: neither changes anything) ====
static esp_err_t h_ft_list(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    const int MAXF = 64;
    ft_file_t *f = (ft_file_t *)heap_caps_malloc(sizeof(ft_file_t) * MAXF, MALLOC_CAP_SPIRAM);
    char *b = (char *)heap_caps_malloc(6144, MALLOC_CAP_SPIRAM);
    if (!f || !b) { free(f); free(b); return send_json(r, "503 Service Unavailable", "{}"); }
    int n = ft_list_files(f, MAXF);
    jb_t j = {b, 6144, 0}; b[0] = 0;
    jp(&j, "{\"sd\":%s,\"files\":[", hw_sd_ok() ? "true" : "false");
    for (int i = 0; i < n; i++) { jp(&j, "%s{\"name\":", i ? "," : ""); js(&j, f[i].name); jp(&j, ",\"size\":%lu}", (unsigned long)f[i].size); }
    jp(&j, "]}");
    esp_err_t e = j.o + 1 < 6144 ? send_json(r, NULL, b) : send_json(r, "503 Service Unavailable", "{}");   // 64 x ~50 B fits
    free(f); free(b);
    return e;
}
static esp_err_t h_ft_file(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    char q[64], name[40];
    // whole query and name must fit (truncation is an error), and the name must match the strict whitelist:
    // ft_YYYYMMDD_HHMMSS.csv or ft_nodate_NNNNNN.csv, so no path, dots or separators can get through
    if (httpd_req_get_url_query_str(r, q, sizeof q) != ESP_OK || httpd_query_key_value(q, "name", name, sizeof name) != ESP_OK || !ft_name_ok(name))
        return send_json(r, "400 Bad Request", "{\"ok\":false}");
    char path[64]; snprintf(path, sizeof path, FT_DIR "/%s", name);
    FILE *fp = hw_sd_ok() ? fopen(path, "rb") : NULL;
    if (!fp) return send_json(r, "404 Not Found", "{\"ok\":false}");
    char *buf = (char *)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM);
    if (!buf) { fclose(fp); return send_json(r, "503 Service Unavailable", "{}"); }
    sec_headers(r);
    httpd_resp_set_type(r, "text/csv; charset=utf-8");
    char cd[80]; snprintf(cd, sizeof cd, "attachment; filename=\"%s\"", name);
    httpd_resp_set_hdr(r, "Content-Disposition", cd);
    esp_err_t e = ESP_OK; size_t k; uint32_t total = 0;
    while ((k = fread(buf, 1, 4096, fp)) > 0 && total < 4u * 1024 * 1024) {     // streamed in 4 KB chunks; cap as a backstop
        total += (uint32_t)k;
        if ((e = httpd_resp_send_chunk(r, buf, (ssize_t)k)) != ESP_OK) break;
    }
    if (e == ESP_OK && ferror(fp)) e = ESP_FAIL;      // card pulled mid-file: drop the connection, so the browser
    fclose(fp); free(buf);                            // reports a failed download instead of saving a cut-off CSV
    if (e == ESP_OK) e = httpd_resp_send_chunk(r, NULL, 0);
    return e;
}
// ==== [/FT] ====

// Is this the start of a Hoptics P4 app image for this chip? (ESP-IDF re-checks everything incl. the hash at the end.)
#define HDR_NEED (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t))
static const char *check_header(const uint8_t *buf, char *ver, size_t vn) {
    const esp_image_header_t *ih = (const esp_image_header_t *)buf;
    if (ih->magic != ESP_IMAGE_HEADER_MAGIC) return "Not an ESP32 app image (use hoptics_p4.bin, not the merged file)";
    if (ih->chip_id != ESP_CHIP_ID_ESP32P4) return "Image is for a different chip";
    esp_chip_info_t ci; esp_chip_info(&ci);
    if (ci.revision < ih->min_chip_rev_full || ci.revision > ih->max_chip_rev_full) return "Image is for a different chip revision (V1.x vs V2.0 board)";
    const esp_app_desc_t *d = (const esp_app_desc_t *)(buf + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t));
    if (d->magic_word != ESP_APP_DESC_MAGIC_WORD) return "Image has no app description";
    if (strncmp(d->project_name, "hoptics_p4", sizeof d->project_name) != 0) return "Not a Hoptics P4 firmware image";
    size_t k = 0;
    for (size_t i = 0; i < sizeof d->version && d->version[i] && k + 1 < vn; i++) { char c = d->version[i]; if (c >= 0x20 && c < 0x7F) ver[k++] = c; }
    ver[k] = 0;
    return NULL;
}

static esp_err_t h_ota(httpd_req_t *r) {
    if (!session_ok(r) || !post_ok(r)) return deny(r);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool busy = s_ota.state == OTA_RECEIVING || s_ota.state == OTA_CONFIRM || s_ota.state == OTA_INSTALLING;
    if (!busy) { memset(&s_ota, 0, sizeof s_ota); s_ota.state = OTA_RECEIVING; }
    xSemaphoreGive(s_lock);
    if (busy) return reply_close(r, "409 Conflict", "{\"ok\":false,\"msg\":\"An update is already in progress\"}");

    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    size_t total = r->content_len;
    const char *fail = NULL;
    esp_ota_img_states_t ps; const esp_partition_t *run = esp_ota_get_running_partition();
    if (!part) fail = "No update slot";
    // esp_ota_begin refuses while this version is still proving itself after its own update (rollback window)
    else if (run && esp_ota_get_state_partition(run, &ps) == ESP_OK && ps == ESP_OTA_IMG_PENDING_VERIFY) fail = "New version still being checked: try again in 2 minutes";
    else if (total < HDR_NEED || total > part->size) fail = "File size is wrong for a Hoptics P4 app";
    const size_t CAP = 16384;
    uint8_t *buf = fail ? NULL : (uint8_t *)heap_caps_malloc(CAP, MALLOC_CAP_SPIRAM);
    if (!fail && !buf) fail = "Out of memory";

    esp_ota_handle_t h = 0; bool begun = false;
    size_t done = 0, have = 0; int64_t stall = 0;
    char ver[32] = "";
    while (!fail && done < total) {
        size_t want = CAP - have; if (want > total - done) want = total - done;
        int k = httpd_req_recv(r, (char *)buf + have, want);
        if (k < 0 && k != HTTPD_SOCK_ERR_TIMEOUT) { fail = "Upload connection failed"; break; }   // dead socket: don't spin
        if (k < 0) {                           // timeout: Wi-Fi pauses are normal, allow up to 30 s
            int64_t now = esp_timer_get_time();
            if (!stall) stall = now;
            if (now - stall < 30000000) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
            ESP_LOGW(TAG, "upload stalled at %u of %u bytes (last code %d)", (unsigned)done, (unsigned)total, k);
            fail = "Upload stalled for 30 s"; break;
        }
        if (k == 0) { ESP_LOGW(TAG, "browser closed the upload at %u of %u bytes", (unsigned)done, (unsigned)total); fail = "Upload interrupted"; break; }
        stall = 0; have += k; done += k;
        if (!begun) {
            if (have < HDR_NEED && done < total) continue;
            if ((fail = check_header(buf, ver, sizeof ver))) break;
            if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK) { fail = "Could not start the update"; break; }
            begun = true;
            xSemaphoreTake(s_lock, portMAX_DELAY); strlcpy(s_ota.version, ver, sizeof s_ota.version); xSemaphoreGive(s_lock);
        }
        if (have == CAP || done == total) {
            if (esp_ota_write(h, buf, have) != ESP_OK) { fail = "Flash write failed"; break; }
            have = 0;
            xSemaphoreTake(s_lock, portMAX_DELAY); s_ota.pct = (int)(100.0 * done / total); xSemaphoreGive(s_lock);
        }
    }
    if (!fail && begun) {
        esp_err_t e = esp_ota_end(h); begun = false;
        if (e == ESP_ERR_OTA_VALIDATE_FAILED) fail = "Image check failed (corrupt or wrong file)";
        else if (e != ESP_OK) fail = "Could not finish the update";
    }
    if (begun) esp_ota_abort(h);
    free(buf);
    char out[160];
    if (fail) {
        ota_set(OTA_FAILED, fail);
        ESP_LOGW(TAG, "update rejected: %s", fail);
        jb_t j = {out, sizeof out, 0}; out[0] = 0;
        jp(&j, "{\"ok\":false,\"msg\":"); js(&j, fail); jp(&j, "}");
        esp_err_t e = send_json(r, "400 Bad Request", out);
        return done < total ? ESP_FAIL : e;            // rest of the upload unread: close instead of reading it all
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_ota_part = part; s_ota.pct = 100; s_ota.state = OTA_CONFIRM; s_ota_deadline = esp_timer_get_time() + 5LL * 60 * 1000000;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "update %s received, waiting for on-screen confirmation", ver);
    return send_json(r, NULL, "{\"ok\":true,\"msg\":\"Uploaded and checked. Tap Install on the device screen to finish.\"}");
}

// ==== SD card files: one folder (/sd/files), listed, downloaded, uploaded and deleted from the dashboard ====
// Names: 1-48 of A-Z a-z 0-9 . _ -, not starting with a dot, no "..": no path can get through. Uploads land in a
// temporary file and replace the target only once complete. Upload and delete need the session and the
// dashboard's own header (no cross-site posts), like every other change.
#define SD_DIR "/sd/files"
#define SD_PART SD_DIR "/.upload.part"
#define SD_MAX (32u * 1024 * 1024)
static bool sd_name_ok(const char *n) {
    size_t k = strlen(n);
    if (k < 1 || k > 48 || n[0] == '.' || strstr(n, "..")) return false;
    for (const char *p = n; *p; p++) if (!(isalnum((unsigned char)*p) || *p == '.' || *p == '_' || *p == '-')) return false;
    return true;
}
static bool sd_query_name(httpd_req_t *r, char *name, size_t n) {
    char q[96];
    return httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK && httpd_query_key_value(q, "name", name, n) == ESP_OK && sd_name_ok(name);
}
static void sd_dir(void) { struct stat st; if (stat(SD_DIR, &st) != 0) mkdir(SD_DIR, 0775); }
static esp_err_t h_sd_list(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    char *b = (char *)heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
    if (!b) return send_json(r, "503 Service Unavailable", "{}");
    jb_t j = {b, 8192, 0}; b[0] = 0;
    bool sd = hw_sd_ok();
    uint64_t tot = 0, fr = 0; if (sd) esp_vfs_fat_info("/sd", &tot, &fr);
    jp(&j, "{\"sd\":%s,\"free\":%llu,\"files\":[", sd ? "true" : "false", (unsigned long long)fr);
    if (sd) {
        sd_dir();
        DIR *d = opendir(SD_DIR); int n = 0;
        for (struct dirent *e; d && (e = readdir(d)) && n < 100;) {
            if (e->d_type == DT_DIR || !sd_name_ok(e->d_name)) continue;
            char path[300]; snprintf(path, sizeof path, SD_DIR "/%s", e->d_name);
            struct stat st; if (stat(path, &st) != 0) continue;
            jp(&j, "%s{\"name\":", n++ ? "," : ""); js(&j, e->d_name); jp(&j, ",\"size\":%lu}", (unsigned long)st.st_size);
        }
        if (d) closedir(d);
    }
    jp(&j, "]}");
    esp_err_t e = j.o + 1 < 8192 ? send_json(r, NULL, b) : send_json(r, "503 Service Unavailable", "{}");
    free(b); return e;
}
static esp_err_t h_sd_get(httpd_req_t *r) {
    if (!session_ok(r)) return deny(r);
    char name[52]; if (!sd_query_name(r, name, sizeof name)) return send_json(r, "400 Bad Request", "{\"ok\":false}");
    char path[80]; snprintf(path, sizeof path, SD_DIR "/%s", name);
    FILE *fp = hw_sd_ok() ? fopen(path, "rb") : NULL;
    if (!fp) return send_json(r, "404 Not Found", "{\"ok\":false}");
    char *buf = (char *)heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
    if (!buf) { fclose(fp); return send_json(r, "503 Service Unavailable", "{}"); }
    sec_headers(r); httpd_resp_set_type(r, "application/octet-stream");
    char cd[96]; snprintf(cd, sizeof cd, "attachment; filename=\"%s\"", name); httpd_resp_set_hdr(r, "Content-Disposition", cd);
    esp_err_t e = ESP_OK; size_t k;
    while ((k = fread(buf, 1, 8192, fp)) > 0) if ((e = httpd_resp_send_chunk(r, buf, (ssize_t)k)) != ESP_OK) break;
    if (e == ESP_OK && ferror(fp)) e = ESP_FAIL;
    fclose(fp); free(buf);
    if (e == ESP_OK) e = httpd_resp_send_chunk(r, NULL, 0);
    return e;
}
static volatile bool s_sd_busy;
static esp_err_t h_sd_up(httpd_req_t *r) {
    if (!session_ok(r) || !post_ok(r)) return deny(r);
    char name[52]; if (!sd_query_name(r, name, sizeof name)) return reply_close(r, "400 Bad Request", "{\"ok\":false,\"msg\":\"Use a plain file name: letters, digits, dot, dash, underscore\"}");
    if (!hw_sd_ok()) return reply_close(r, "409 Conflict", "{\"ok\":false,\"msg\":\"No SD card in the device\"}");
    size_t total = r->content_len;
    uint64_t tot = 0, fr = 0; esp_vfs_fat_info("/sd", &tot, &fr);
    if (total < 1 || total > SD_MAX) return reply_close(r, "413 Payload Too Large", "{\"ok\":false,\"msg\":\"Files up to 32 MB\"}");
    if (total + 1024 * 1024 > fr) return reply_close(r, "507 Insufficient Storage", "{\"ok\":false,\"msg\":\"Not enough free space on the SD card\"}");
    xSemaphoreTake(s_lock, portMAX_DELAY); bool busy = s_sd_busy; s_sd_busy = true; xSemaphoreGive(s_lock);
    if (busy) return reply_close(r, "409 Conflict", "{\"ok\":false,\"msg\":\"Another upload is running\"}");
    sd_dir();
    const char *fail = NULL;
    FILE *fp = fopen(SD_PART, "wb");
    char *buf = (char *)heap_caps_malloc(16384, MALLOC_CAP_SPIRAM);
    if (!fp || !buf) fail = "Could not write to the SD card";
    size_t done = 0; int64_t stall = 0;
    while (!fail && done < total) {
        size_t w = total - done < 16384 ? total - done : 16384;
        int k = httpd_req_recv(r, buf, w);
        if (k == HTTPD_SOCK_ERR_TIMEOUT) {
            int64_t now = esp_timer_get_time(); if (!stall) stall = now;
            if (now - stall < 30000000) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
            fail = "Upload stalled for 30 s"; break;
        }
        if (k <= 0) { fail = "Upload interrupted"; break; }
        stall = 0;
        if (fwrite(buf, 1, (size_t)k, fp) != (size_t)k) { fail = "SD card write failed"; break; }
        done += k;
    }
    if (fp && fclose(fp) != 0 && !fail) fail = "SD card write failed";
    free(buf);
    char path[80]; snprintf(path, sizeof path, SD_DIR "/%s", name);
    if (!fail) { unlink(path); if (rename(SD_PART, path) != 0) fail = "Could not save the file"; }   // FAT: rename can't replace
    if (fail) unlink(SD_PART);
    s_sd_busy = false;
    if (fail) {
        char out[120]; jb_t j = {out, sizeof out, 0}; out[0] = 0; jp(&j, "{\"ok\":false,\"msg\":"); js(&j, fail); jp(&j, "}");
        esp_err_t e = send_json(r, "400 Bad Request", out); return done < total ? ESP_FAIL : e;
    }
    ESP_LOGI(TAG, "SD upload %s (%u bytes)", name, (unsigned)total);
    return send_json(r, NULL, "{\"ok\":true,\"msg\":\"Saved to the SD card\"}");
}
static esp_err_t h_sd_del(httpd_req_t *r) {
    if (!session_ok(r) || !post_ok(r)) return deny(r);
    char name[52]; if (!sd_query_name(r, name, sizeof name)) return send_json(r, "400 Bad Request", "{\"ok\":false}");
    char path[80]; snprintf(path, sizeof path, SD_DIR "/%s", name);
    if (!hw_sd_ok() || unlink(path) != 0) return send_json(r, "404 Not Found", "{\"ok\":false,\"msg\":\"Not found\"}");
    return send_json(r, NULL, "{\"ok\":true}");
}

// ---------------- update fetched by the device itself (Settings > Updates) ----------------
// Same slot, same checks and same on-screen Install as an upload, plus: HTTPS with the certificate bundle, and the
// whole image must match the SHA-256 published beside it in the release. Runs in the caller's (background) task.
extern "C" bool web_ota_fetch(const char *url, const char *sha_hex, char *why, size_t wn) {
    lock_init();
    uint8_t want[32];
    if (!sha_hex || strlen(sha_hex) < 64) { snprintf(why, wn, "No checksum in the release"); return false; }
    for (int i = 0; i < 32; i++) {
        unsigned v; char b[3] = {sha_hex[2 * i], sha_hex[2 * i + 1], 0};
        if (!isxdigit((unsigned char)b[0]) || !isxdigit((unsigned char)b[1]) || sscanf(b, "%2x", &v) != 1) { snprintf(why, wn, "Bad checksum in the release"); return false; }
        want[i] = (uint8_t)v;
    }
    if (strncmp(url, "https://", 8)) { snprintf(why, wn, "Not an HTTPS link"); return false; }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool busy = s_ota.state == OTA_RECEIVING || s_ota.state == OTA_CONFIRM || s_ota.state == OTA_INSTALLING;
    if (!busy) { memset(&s_ota, 0, sizeof s_ota); s_ota.state = OTA_RECEIVING; }
    xSemaphoreGive(s_lock);
    if (busy) { snprintf(why, wn, "An update is already in progress"); return false; }

    const char *fail = NULL;
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    esp_ota_img_states_t ps; const esp_partition_t *run = esp_ota_get_running_partition();
    if (!part) fail = "No update slot";
    else if (run && esp_ota_get_state_partition(run, &ps) == ESP_OK && ps == ESP_OTA_IMG_PENDING_VERIFY) fail = "New version still being checked: try again in 2 minutes";
    const size_t CAP = 16384;
    uint8_t *buf = fail ? NULL : (uint8_t *)heap_caps_malloc(CAP, MALLOC_CAP_SPIRAM);
    if (!fail && !buf) fail = "Out of memory";
    esp_http_client_handle_t h = NULL;
    if (!fail) {
        esp_http_client_config_t c = {};
        c.url = url; c.timeout_ms = 15000; c.crt_bundle_attach = esp_crt_bundle_attach; c.buffer_size = 4096; c.buffer_size_tx = 1024;
        c.max_redirection_count = 4;                         // GitHub sends release files from its download host
        c.user_agent = "HopticsP4-updater";
        h = esp_http_client_init(&c);
        if (!h) fail = "Out of memory";
    }
    int64_t total = 0;
    if (!fail) {
        int st = 0;
        for (int hop = 0; hop < 5; hop++) {                  // follow redirects ourselves (streaming read)
            if (esp_http_client_open(h, 0) != ESP_OK) { fail = "Could not reach the download"; break; }
            total = esp_http_client_fetch_headers(h); st = esp_http_client_get_status_code(h);
            if (st == 301 || st == 302 || st == 303 || st == 307 || st == 308) { esp_http_client_set_redirection(h); esp_http_client_close(h); continue; }
            break;
        }
        if (!fail && st != 200) fail = "Download refused by the server";
        else if (!fail && (total < (int64_t)HDR_NEED || total > (int64_t)part->size)) fail = "File size is wrong for a Hoptics P4 app";
    }
    esp_ota_handle_t oh = 0; bool begun = false;
    mbedtls_sha256_context sc; mbedtls_sha256_init(&sc); mbedtls_sha256_starts(&sc, 0);
    size_t done = 0, have = 0; char ver[32] = "";
    while (!fail && done < (size_t)total) {
        size_t w = CAP - have; if (w > (size_t)total - done) w = (size_t)total - done;
        int k = esp_http_client_read(h, (char *)buf + have, (int)w);
        if (k <= 0) { fail = "Download interrupted"; break; }
        mbedtls_sha256_update(&sc, buf + have, (size_t)k);
        have += k; done += k;
        if (!begun) {
            if (have < HDR_NEED && done < (size_t)total) continue;
            if ((fail = check_header(buf, ver, sizeof ver))) break;
            if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &oh) != ESP_OK) { fail = "Could not start the update"; break; }
            begun = true;
            xSemaphoreTake(s_lock, portMAX_DELAY); strlcpy(s_ota.version, ver, sizeof s_ota.version); xSemaphoreGive(s_lock);
        }
        if (have == CAP || done == (size_t)total) {
            if (esp_ota_write(oh, buf, have) != ESP_OK) { fail = "Flash write failed"; break; }
            have = 0;
            xSemaphoreTake(s_lock, portMAX_DELAY); s_ota.pct = (int)(100.0 * done / total); xSemaphoreGive(s_lock);
        }
    }
    uint8_t got[32]; mbedtls_sha256_finish(&sc, got); mbedtls_sha256_free(&sc);
    if (!fail && memcmp(got, want, 32)) fail = "Checksum doesn't match the release";
    if (!fail && begun) {
        esp_err_t e = esp_ota_end(oh); begun = false;
        if (e == ESP_ERR_OTA_VALIDATE_FAILED) fail = "Image check failed (corrupt or wrong file)";
        else if (e != ESP_OK) fail = "Could not finish the update";
    }
    if (begun) esp_ota_abort(oh);
    if (h) { esp_http_client_close(h); esp_http_client_cleanup(h); }
    free(buf);
    if (fail) { ota_set(OTA_FAILED, fail); snprintf(why, wn, "%s", fail); ESP_LOGW(TAG, "device update rejected: %s", fail); return false; }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_ota_part = part; s_ota.pct = 100; s_ota.state = OTA_CONFIRM; s_ota_deadline = esp_timer_get_time() + 5LL * 60 * 1000000;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "update %s downloaded and checked, waiting for on-screen confirmation", ver);
    return true;
}

// ---------------- TLS identity ----------------
static bool make_cert(char *crt, size_t crt_n, char *key, size_t key_n) {
    mbedtls_pk_context pk; mbedtls_pk_init(&pk);
    mbedtls_x509write_cert c; mbedtls_x509write_crt_init(&c);
    bool ok = false;
    hx_status_t st; hx_get_status(&st);
    char subj[64]; snprintf(subj, sizeof subj, "CN=hoptics-%.8s,O=Hoptics", st.pub_hex);
    uint8_t serial[16]; esp_fill_random(serial, sizeof serial); serial[0] = (serial[0] & 0x7F) | 0x01;   // positive, non-zero
    if (mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) == 0 &&
        mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(pk), rng, NULL) == 0) {
        mbedtls_x509write_crt_set_version(&c, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&c, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&c, &pk);
        mbedtls_x509write_crt_set_issuer_key(&c, &pk);
        if (mbedtls_x509write_crt_set_subject_name(&c, subj) == 0 && mbedtls_x509write_crt_set_issuer_name(&c, subj) == 0 &&
            mbedtls_x509write_crt_set_serial_raw(&c, serial, sizeof serial) == 0 &&
            mbedtls_x509write_crt_set_validity(&c, "20250101000000", "20491231235959") == 0 &&
            mbedtls_x509write_crt_set_basic_constraints(&c, 0, -1) == 0 &&
            mbedtls_x509write_crt_pem(&c, (unsigned char *)crt, crt_n, rng, NULL) == 0 &&
            mbedtls_pk_write_key_pem(&pk, (unsigned char *)key, key_n) == 0) ok = true;
    }
    mbedtls_x509write_crt_free(&c); mbedtls_pk_free(&pk);
    return ok;
}
static char s_fp[64];                    // start of the certificate's SHA-256 fingerprint, shown on the device
static void cert_fingerprint(const char *pem) {
    mbedtls_x509_crt c; mbedtls_x509_crt_init(&c);
    if (mbedtls_x509_crt_parse(&c, (const unsigned char *)pem, strlen(pem) + 1) == 0) {
        uint8_t h[32]; mbedtls_sha256(c.raw.p, c.raw.len, h, 0);
        size_t o = 0;
        for (int i = 0; i < 8 && o + 4 < sizeof s_fp; i++) o += snprintf(s_fp + o, sizeof s_fp - o, "%s%02X", i ? ":" : "", h[i]);
    }
    mbedtls_x509_crt_free(&c);
}
extern "C" void web_get_fingerprint(char *out, size_t n) { lock_init(); xSemaphoreTake(s_lock, portMAX_DELAY); strlcpy(out, s_fp, n); xSemaphoreGive(s_lock); }
static bool tls_identity(char **crt, char **key) {
    const size_t CN = 1536, KN = 512;
    *crt = (char *)calloc(1, CN); *key = (char *)calloc(1, KN);
    if (!*crt || !*key) return false;
    nvs_handle_t h;
    if (nvs_open("hxweb", NVS_READWRITE, &h) != ESP_OK) return false;
    size_t a = CN, b = KN;
    bool have = nvs_get_blob(h, "crt", *crt, &a) == ESP_OK && nvs_get_blob(h, "key", *key, &b) == ESP_OK && a > 64 && b > 64 &&
                memchr(*crt, 0, a) && memchr(*key, 0, b);         // PEM text must end inside what was read
    if (!have) {
        ESP_LOGI(TAG, "making TLS key and certificate");
        if (make_cert(*crt, CN, *key, KN)) {
            nvs_set_blob(h, "crt", *crt, strlen(*crt) + 1); nvs_set_blob(h, "key", *key, strlen(*key) + 1); nvs_commit(h);
            have = true;
        }
    }
    nvs_close(h);
    if (have) { xSemaphoreTake(s_lock, portMAX_DELAY); cert_fingerprint(*crt); xSemaphoreGive(s_lock); }
    return have;
}

// ---------------- server ----------------
// Handlers that never read a body go through here: a request to one that claims a body is refused and closed.
typedef esp_err_t (*handler_t)(httpd_req_t *);
static esp_err_t no_body(httpd_req_t *r) {
    if (r->content_len) return reply_close(r, "400 Bad Request", "{}");
    return ((handler_t)r->user_ctx)(r);
}
// "Serving" = started and every page and API registered (the OTA keep check in main.cpp reads this)
static volatile bool s_serving;
extern "C" bool web_running(void) { return s_serving; }
extern "C" void web_start(void) {
    lock_init();
    if (s_srv) return;
    { char c[12]; web_get_code(c, sizeof c); memset(c, 0, sizeof c); }
    char *crt = NULL, *key = NULL;
    if (!tls_identity(&crt, &key)) { ESP_LOGE(TAG, "no TLS identity"); free(crt); free(key); return; }
    httpd_ssl_config_t cf = HTTPD_SSL_CONFIG_DEFAULT();
    cf.servercert = (const uint8_t *)crt; cf.servercert_len = strlen(crt) + 1;
    cf.prvtkey_pem = (const uint8_t *)key; cf.prvtkey_len = strlen(key) + 1;
    cf.httpd.max_uri_handlers = 30;     // [FT] +2, radio +2, SD files +4, Chasqui +2, Reach +7
    cf.httpd.max_open_sockets = 4;
    cf.httpd.lru_purge_enable = true;    // idle connections can't hold every slot; an upload is always the most recent activity
    cf.httpd.stack_size = 12288;
    cf.httpd.recv_wait_timeout = 10;
    cf.httpd.send_wait_timeout = 10;
    cf.httpd.core_id = 0;
    esp_err_t e = httpd_ssl_start(&s_srv, &cf);
    // esp_https_server keeps its own copies of the cert and key
    memset(key, 0, strlen(key)); free(key); free(crt);
    if (e != ESP_OK) { ESP_LOGE(TAG, "HTTPS start: %s", esp_err_to_name(e)); s_srv = NULL; return; }
    static const struct { const char *uri; httpd_method_t m; handler_t h; bool body; } U[] = {   // body: reads (and bounds) one
        {"/", HTTP_GET, h_index, false}, {"/app.css", HTTP_GET, h_css, false}, {"/app.js", HTTP_GET, h_js, false},
        {"/theme.js", HTTP_GET, h_theme_js, false}, {"/theme.jpg", HTTP_GET, h_theme_jpg, false},
        {"/api/login", HTTP_POST, h_login, true}, {"/api/logout", HTTP_POST, h_logout, false},
        {"/api/status", HTTP_GET, h_status, false}, {"/api/ota", HTTP_POST, h_ota, true}, {"/api/ota/cancel", HTTP_POST, h_ota_cancel, false},
        {"/api/mqtt", HTTP_GET, h_mqtt_get, false}, {"/api/tile", HTTP_GET, h_tile, false}, {"/api/mqtt", HTTP_POST, h_mqtt_post, true},
        {"/api/ft", HTTP_GET, h_ft_list, false}, {"/api/ft/file", HTTP_GET, h_ft_file, false},   // [FT]
        {"/api/radio", HTTP_GET, h_radio_get, false}, {"/api/radio", HTTP_POST, h_radio_post, true},
        {"/api/sd", HTTP_GET, h_sd_list, false}, {"/api/sd/file", HTTP_GET, h_sd_get, false},
        {"/api/sd/up", HTTP_POST, h_sd_up, true}, {"/api/sd/del", HTTP_POST, h_sd_del, false},
        {"/api/chq", HTTP_GET, h_chq_get, false}, {"/api/chq", HTTP_POST, h_chq_post, true},
        {"/reach.js", HTTP_GET, h_reach_js, false}, {"/api/reach/data", HTTP_GET, h_reach_data, false}, {"/api/reach", HTTP_GET, h_reach_get, false},
        {"/api/reach", HTTP_POST, h_reach_ask, true}, {"/api/trace", HTTP_GET, h_trace_get, false}, {"/api/trace", HTTP_POST, h_trace_post, true},
        {"/api/advert", HTTP_POST, h_advert, false},
    };
    static_assert(sizeof U / sizeof U[0] <= 30, "raise max_uri_handlers");
    bool all = true;
    for (size_t i = 0; i < sizeof U / sizeof U[0]; i++) {
        httpd_uri_t u = {}; u.uri = U[i].uri; u.method = U[i].m;
        if (U[i].body) u.handler = U[i].h; else { u.handler = no_body; u.user_ctx = (void *)U[i].h; }
        if (httpd_register_uri_handler(s_srv, &u) != ESP_OK) { ESP_LOGE(TAG, "handler %s not registered", U[i].uri); all = false; }
    }
    s_serving = all;
    ESP_LOGI(TAG, "dashboard on https port 443");
}
