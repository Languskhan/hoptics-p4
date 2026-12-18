// Firmware updates from the device: look up the newest Hoptics P4 release on GitHub and, when asked, download it
// into the update slot (web_ota_fetch: HTTPS, SHA-256 from the release, the usual image checks). Installing is
// still one tap on the screen. Only runs when the user taps Check or Download.
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "net.h"
#include "web.h"
#include "upd.h"

#define TAG "UPD"
// Releases come from this public GitHub repository; each must carry hoptics_p4.bin and hoptics_p4.bin.sha256.
#define UPD_REPO "Languskhan/hoptics-p4"
#define UPD_BODY (96 * 1024)

static upd_status_t s_st;
static SemaphoreHandle_t s_mx;
static char s_bin[256], s_sha_url[256];
static void set(int state, const char *msg) {
    xSemaphoreTake(s_mx, portMAX_DELAY); s_st.state = state; if (msg) snprintf(s_st.msg, sizeof s_st.msg, "%s", msg); xSemaphoreGive(s_mx);
}
extern "C" void upd_get(upd_status_t *o) {
    if (!s_mx) { memset(o, 0, sizeof *o); return; }
    xSemaphoreTake(s_mx, portMAX_DELAY); *o = s_st; xSemaphoreGive(s_mx);
}
// HTTPS GET into a PSRAM buffer (NUL-terminated). Length, or -1.
static int get(const char *url, char *buf, int cap, const char *accept) {
    esp_http_client_config_t c = {};
    c.url = url; c.timeout_ms = 10000; c.crt_bundle_attach = esp_crt_bundle_attach; c.buffer_size = 4096; c.buffer_size_tx = 1024;
    c.user_agent = "HopticsP4-updater";
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return -1;
    esp_http_client_set_header(h, "Accept", accept);
    int n = -1;
    for (int hop = 0; hop < 5; hop++) {
        if (esp_http_client_open(h, 0) != ESP_OK) break;
        esp_http_client_fetch_headers(h);
        int st = esp_http_client_get_status_code(h);
        if (st == 301 || st == 302 || st == 303 || st == 307 || st == 308) { esp_http_client_set_redirection(h); esp_http_client_close(h); continue; }
        if (st == 200) {
            int got = 0, r;
            while (got < cap - 1 && (r = esp_http_client_read(h, buf + got, cap - 1 - got)) > 0) got += r;
            if (got < cap - 1 && esp_http_client_is_complete_data_received(h)) { buf[got] = 0; n = got; }
            else ESP_LOGW(TAG, "reply too large or cut off");
        } else ESP_LOGW(TAG, "HTTP %d for %s", st, url);
        break;
    }
    esp_http_client_close(h); esp_http_client_cleanup(h);
    return n;
}
static bool safe_url(const char *u) {
    return u && !strncmp(u, "https://github.com/" UPD_REPO "/releases/download/", strlen("https://github.com/" UPD_REPO "/releases/download/")) && strlen(u) < 250;
}
static void check(void) {
    char *buf = (char *)heap_caps_malloc(UPD_BODY, MALLOC_CAP_SPIRAM);
    if (!buf) { set(UPD_ERROR, "Out of memory"); return; }
    int n = get("https://api.github.com/repos/" UPD_REPO "/releases?per_page=5", buf, UPD_BODY, "application/vnd.github+json");
    if (n <= 0) { free(buf); set(UPD_ERROR, "Couldn't reach GitHub (is the release page public?)"); return; }
    cJSON *a = cJSON_ParseWithLength(buf, (size_t)n);
    free(buf);
    bool found = false;
    char tag[32] = "", date[12] = ""; bool pre = false; int64_t size = 0;
    if (cJSON_IsArray(a)) {
        cJSON *r;
        cJSON_ArrayForEach(r, a) {                            // newest first; skip drafts and releases without our files
            if (cJSON_IsTrue(cJSON_GetObjectItem(r, "draft"))) continue;
            cJSON *as = cJSON_GetObjectItem(r, "assets"), *x;
            const char *bin = NULL, *sha = NULL; int64_t sz = 0;
            cJSON_ArrayForEach(x, as) {
                const char *nm = cJSON_GetStringValue(cJSON_GetObjectItem(x, "name"));
                const char *u = cJSON_GetStringValue(cJSON_GetObjectItem(x, "browser_download_url"));
                if (!nm || !safe_url(u)) continue;
                if (!strcmp(nm, "hoptics_p4.bin")) { bin = u; cJSON *s = cJSON_GetObjectItem(x, "size"); sz = cJSON_IsNumber(s) ? (int64_t)s->valuedouble : 0; }
                else if (!strcmp(nm, "hoptics_p4.bin.sha256")) sha = u;
            }
            if (!bin || !sha) continue;
            const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(r, "tag_name"));
            const char *d = cJSON_GetStringValue(cJSON_GetObjectItem(r, "published_at"));
            size_t k = 0; for (const char *p = t ? t : ""; *p && k + 1 < sizeof tag; p++) if (*p > 0x20 && *p < 0x7F) tag[k++] = *p;
            tag[k] = 0;
            if (d) snprintf(date, sizeof date, "%.10s", d);
            pre = cJSON_IsTrue(cJSON_GetObjectItem(r, "prerelease"));
            snprintf(s_bin, sizeof s_bin, "%s", bin); snprintf(s_sha_url, sizeof s_sha_url, "%s", sha);
            size = sz; found = true; break;
        }
    }
    cJSON_Delete(a);
    if (!found) { set(UPD_ERROR, "No release with hoptics_p4.bin and its .sha256 yet"); return; }
    const char *mine = esp_app_get_description()->version;
    const char *tv = tag[0] == 'v' ? tag + 1 : tag;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    snprintf(s_st.latest, sizeof s_st.latest, "%s", tv); snprintf(s_st.date, sizeof s_st.date, "%s", date);
    s_st.pre = pre; s_st.size = size; s_st.newer = strcmp(tv, mine) != 0;
    s_st.state = UPD_FOUND; snprintf(s_st.msg, sizeof s_st.msg, "%s", s_st.newer ? "A different version is available" : "You have this version");
    xSemaphoreGive(s_mx);
}
static void download(void) {
    char *buf = (char *)heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
    if (!buf) { set(UPD_ERROR, "Out of memory"); return; }
    int n = get(s_sha_url, buf, 512, "application/octet-stream");
    char hex[65] = "";
    if (n >= 64) { int k = 0; for (int i = 0; i < n && k < 64; i++) { char c = buf[i]; if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) hex[k++] = c; else if (k) break; } hex[k] = 0; }
    free(buf);
    if (strlen(hex) != 64) { set(UPD_ERROR, "Couldn't read the release checksum"); return; }
    char why[72];
    if (web_ota_fetch(s_bin, hex, why, sizeof why)) set(UPD_READY, "Downloaded and checked. Tap Install to finish.");
    else set(UPD_ERROR, why);
}
static TaskHandle_t s_task; static volatile int s_job;
static void task(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        int j = s_job; s_job = 0;
        if (j == 1) check(); else if (j == 2) download();
    }
}
static bool start(int job, int state, const char *msg) {
    if (!s_mx) { s_mx = xSemaphoreCreateMutex(); if (!s_mx) return false; }
    net_status_t ns; net_get_status(&ns);
    if (!ns.connected) { set(UPD_ERROR, "Connect to Wi-Fi first"); return false; }
    xSemaphoreTake(s_mx, portMAX_DELAY); bool busy = s_st.state == UPD_CHECKING || s_st.state == UPD_DOWNLOADING; xSemaphoreGive(s_mx);
    if (busy) return false;
    if (!s_task && xTaskCreatePinnedToCore(task, "upd", 8192, NULL, 3, &s_task, 1) != pdPASS) { s_task = NULL; set(UPD_ERROR, "Out of memory"); return false; }
    set(state, msg); s_job = job; xTaskNotifyGive(s_task);
    return true;
}
extern "C" bool upd_check(void) { return start(1, UPD_CHECKING, "Checking GitHub..."); }
extern "C" bool upd_download(void) {
    if (!s_bin[0]) return false;
    return start(2, UPD_DOWNLOADING, "Downloading...");
}
