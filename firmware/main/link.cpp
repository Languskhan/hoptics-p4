// Hoptics Link (see link.h, link_fmt.h, docs/hoptics-link.md).
//
// One low-priority task does all the network work: the search (UDP broadcast on the local network, when you
// tap Find, plus a quiet re-search to follow a board whose address changed), and the status polls (HTTP GET,
// a few seconds timeout, one board at a time, every 30 s while Wi-Fi is up). Replies are only believed when
// their HMAC matches the board's pairing key and our fresh nonce, so another device on the network can't fake
// one or replay an old one. Only private (LAN) addresses are contacted. Nothing is ever sent to a board but the
// status request, and nothing is transmitted on the radio.
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <fcntl.h>
#include <errno.h>
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_log.h"
#include "nvs.h"
#include "mbedtls/platform_util.h"
#include "net.h"
#include "node.h"
#include "link.h"

#define TAG "LINK"
#define POLL_S 30
#define HTTP_CAP (LINK_BODY_MAX + 1536)
#define REC_VER 1

typedef struct { char id[13], name[LINK_NAME], kind[16], fw[32], ip[16]; uint16_t port; uint8_t key[32]; } rec_t;   // NVS "hxlink"/"peers"

static SemaphoreHandle_t s_mx;
static TaskHandle_t s_task;
static rec_t s_rec[LINK_PEERS]; static int s_n;
static link_view_t s_v[LINK_PEERS];
static int64_t s_ok_us[LINK_PEERS]; static uint8_t s_fail[LINK_PEERS];
static link_hello_t s_found[LINK_FOUND]; static char s_found_ip[LINK_FOUND][16]; static int s_nf;
static volatile bool s_find_req, s_finding;
static uint32_t s_ver = 1;
static char *s_http;

static void L(void) { xSemaphoreTake(s_mx, portMAX_DELAY); }
static void U(void) { xSemaphoreGive(s_mx); }

// ---------------- storage ----------------
static void save(void) {                                         // caller holds the lock
    nvs_handle_t h; if (nvs_open("hxlink", NVS_READWRITE, &h) != ESP_OK) return;
    static uint8_t b[1 + sizeof s_rec]; b[0] = REC_VER; memcpy(b + 1, s_rec, sizeof(rec_t) * s_n);
    nvs_set_blob(h, "peers", b, 1 + sizeof(rec_t) * s_n); nvs_commit(h); nvs_close(h);
    mbedtls_platform_zeroize(b, sizeof b);
}
static bool rec_ok(rec_t *r) {
    r->id[12] = 0; r->name[LINK_NAME - 1] = 0; r->kind[15] = 0; r->fw[31] = 0; r->ip[15] = 0;
    return link_id_ok(r->id) && r->port && r->name[0];
}
static void load(void) {
    nvs_handle_t h; if (nvs_open("hxlink", NVS_READONLY, &h) != ESP_OK) return;
    static uint8_t b[1 + sizeof s_rec]; size_t n = sizeof b;
    if (nvs_get_blob(h, "peers", b, &n) == ESP_OK && n >= 1 && b[0] == REC_VER && (n - 1) % sizeof(rec_t) == 0) {
        int k = (int)((n - 1) / sizeof(rec_t));
        for (int i = 0; i < k && s_n < LINK_PEERS; i++) { rec_t r; memcpy(&r, b + 1 + i * sizeof(rec_t), sizeof r); if (rec_ok(&r)) s_rec[s_n++] = r; mbedtls_platform_zeroize(&r, sizeof r); }
    }
    mbedtls_platform_zeroize(b, sizeof b);
    nvs_close(h);
}
static void view_reset(int i) {                                  // caller holds the lock
    memset(&s_v[i], 0, sizeof s_v[i]);
    strlcpy(s_v[i].h.id, s_rec[i].id, sizeof s_v[i].h.id); strlcpy(s_v[i].h.name, s_rec[i].name, sizeof s_v[i].h.name);
    strlcpy(s_v[i].h.kind, s_rec[i].kind, sizeof s_v[i].h.kind); strlcpy(s_v[i].h.fw, s_rec[i].fw, sizeof s_v[i].h.fw);
    strlcpy(s_v[i].ip, s_rec[i].ip, sizeof s_v[i].ip); s_v[i].h.port = s_rec[i].port;
    s_v[i].state = LK_WAIT; s_ok_us[i] = 0; s_fail[i] = 0;
    strlcpy(s_v[i].err, "Waiting for the code to be typed on the board", sizeof s_v[i].err);
}

// ---------------- network helpers ----------------
static bool ip_private(uint32_t a) {                             // host order
    return (a >> 24) == 10 || (a >> 20) == 0xAC1 || (a >> 16) == 0xC0A8 || (a >> 16) == 0xA9FE;
}
static bool ip_ok(const char *s) { struct in_addr a; return inet_aton(s, &a) && ip_private(ntohl(a.s_addr)); }

// GET over plain HTTP/1.1 (Connection: close). Returns the status code or -1; body and the X-HXL-Mac header out.
static int http_get(const char *ip, uint16_t port, const char *path, const char **body, size_t *blen, char mac[65]) {
    *body = NULL; *blen = 0; mac[0] = 0;
    struct sockaddr_in sa = {}; sa.sin_family = AF_INET; sa.sin_port = htons(port);
    if (!inet_aton(ip, &sa.sin_addr) || !ip_private(ntohl(sa.sin_addr.s_addr))) return -1;
    int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) return -1;
    struct timeval tv = {3, 0}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    int fl = fcntl(s, F_GETFL, 0); fcntl(s, F_SETFL, fl | O_NONBLOCK);
    int r = connect(s, (struct sockaddr *)&sa, sizeof sa);
    if (r < 0 && errno == EINPROGRESS) {
        fd_set w; FD_ZERO(&w); FD_SET(s, &w); struct timeval ct = {3, 0};
        int e = 0; socklen_t el = sizeof e;
        r = select(s + 1, NULL, &w, NULL, &ct) == 1 && getsockopt(s, SOL_SOCKET, SO_ERROR, &e, &el) == 0 && e == 0 ? 0 : -1;
    }
    fcntl(s, F_SETFL, fl);
    if (r < 0) { close(s); return -1; }
    char req[256];
    int n = snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: %s:%u\r\nUser-Agent: Hoptics-P4\r\nAccept: application/json\r\nConnection: close\r\n\r\n", path, ip, (unsigned)port);
    if (n <= 0 || n >= (int)sizeof req || send(s, req, n, 0) != n) { close(s); return -1; }
    size_t got = 0; int64_t until = esp_timer_get_time() + 5000000;
    while (got < HTTP_CAP - 1 && esp_timer_get_time() < until) {
        int k = recv(s, s_http + got, HTTP_CAP - 1 - got, 0);
        if (k <= 0) break;
        got += (size_t)k;
    }
    close(s);
    if (got == HTTP_CAP - 1) return -1;                         // too big: not a Link reply
    s_http[got] = 0;
    return link_http_parse(s_http, got, body, blen, mac);
}

static void poll_one(int i) {
    char id[13], ip[16], cid[13]; uint16_t port; uint8_t key[32];
    L(); strlcpy(id, s_rec[i].id, sizeof id); strlcpy(ip, s_rec[i].ip, sizeof ip); port = s_rec[i].port; memcpy(key, s_rec[i].key, 32); U();
    hx_status_t st; hx_get_status(&st);
    for (int k = 0; k < 12; k++) { char c = st.pub_hex[k]; cid[k] = (char)(c >= 'A' && c <= 'F' ? c + 32 : c); } cid[12] = 0;
    uint8_t nb[16], mac[32]; char nh[33], mh[65], path[200], msg[64];
    esp_fill_random(nb, sizeof nb); link_hex(nb, 16, nh);
    snprintf(msg, sizeof msg, "req|%s|%s", cid, nh);
    link_hmac(key, 32, msg, strlen(msg), mac); link_hex(mac, 32, mh);
    snprintf(path, sizeof path, "/hxlink/v1/status?c=%s&n=%s&m=%s", cid, nh, mh);
    const char *body; size_t bl; char rmac[65];
    int code = ip[0] && link_id_ok(cid) ? http_get(ip, port, path, &body, &bl, rmac) : -1;
    uint8_t state; char err[60] = ""; link_stat_t ls; bool good = false;
    if (code == 200) {
        // the reply MAC covers our nonce and the exact body: "rsp|<nonce>|<body>"
        mbedtls_md_context_t c; mbedtls_md_init(&c);
        bool ok = mbedtls_md_setup(&c, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1) == 0 && mbedtls_md_hmac_starts(&c, key, 32) == 0 &&
                  mbedtls_md_hmac_update(&c, (const unsigned char *)"rsp|", 4) == 0 && mbedtls_md_hmac_update(&c, (const unsigned char *)nh, 32) == 0 &&
                  mbedtls_md_hmac_update(&c, (const unsigned char *)"|", 1) == 0 && mbedtls_md_hmac_update(&c, (const unsigned char *)body, bl) == 0 &&
                  mbedtls_md_hmac_finish(&c, mac) == 0;
        mbedtls_md_free(&c);
        if (ok && link_mac_eq(rmac, mac) && link_parse_status(body, bl, &ls)) { good = true; state = LK_ONLINE; }
        else { state = LK_BADKEY; strlcpy(err, "Reply not signed with this pairing: pair again", sizeof err); }
    } else if (code == 401 || code == 403) { state = LK_WAIT; strlcpy(err, "Waiting for the code to be typed on the board", sizeof err); }
    else {
        state = LK_OFFLINE;
        if (code < 0) snprintf(err, sizeof err, "No answer from %s", ip[0] ? ip : "(no address)");
        else snprintf(err, sizeof err, "Board answered HTTP %d", code);
    }
    mbedtls_platform_zeroize(key, sizeof key);
    L();
    if (i < s_n && !strcmp(s_rec[i].id, id)) {                    // not forgotten meanwhile
        link_view_t *v = &s_v[i];
        if (good) {
            v->st = ls; s_ok_us[i] = esp_timer_get_time(); s_fail[i] = 0; v->err[0] = 0;
            if (ls.name[0] && strcmp(ls.name, s_rec[i].name)) { strlcpy(s_rec[i].name, ls.name, sizeof s_rec[i].name); strlcpy(v->h.name, ls.name, sizeof v->h.name); save(); }
            if (ls.fw[0]) strlcpy(v->h.fw, ls.fw, sizeof v->h.fw);
        } else {
            if (s_fail[i] < 255) s_fail[i]++;
            strlcpy(v->err, err, sizeof v->err);
        }
        // a board that answered before stays "online" through one missed poll
        v->state = good ? (uint8_t)LK_ONLINE : (state == LK_OFFLINE && v->state == LK_ONLINE && s_fail[i] < 2) ? (uint8_t)LK_ONLINE : state;
        s_ver++;
    }
    U();
}

static void discover(bool user) {
    int s = socket(AF_INET, SOCK_DGRAM, 0); if (s < 0) return;
    int on = 1; setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof on);
    struct timeval tv = {0, 300000}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct sockaddr_in to = {}; to.sin_family = AF_INET; to.sin_port = htons(LINK_PORT); to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    if (user) { L(); s_nf = 0; s_ver++; U(); }
    int64_t t0 = esp_timer_get_time(); int sent = 0;
    while (esp_timer_get_time() - t0 < 3000000) {
        if (sent < 3 && esp_timer_get_time() - t0 >= sent * 500000LL) { sendto(s, "HXL1?", 5, 0, (struct sockaddr *)&to, sizeof to); sent++; }
        char b[600]; struct sockaddr_in from; socklen_t fl = sizeof from;
        int n = recvfrom(s, b, sizeof b, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0 || n >= (int)sizeof b || !ip_private(ntohl(from.sin_addr.s_addr))) continue;
        link_hello_t h; if (!link_parse_hello(b, (size_t)n, &h)) continue;
        char ip[16]; inet_ntoa_r(from.sin_addr, ip, sizeof ip);
        L();
        bool paired = false;
        for (int i = 0; i < s_n; i++) if (!strcmp(s_rec[i].id, h.id)) {                 // a paired board moved: follow it
            paired = true;
            if (strcmp(s_rec[i].ip, ip) || s_rec[i].port != h.port) { strlcpy(s_rec[i].ip, ip, 16); s_rec[i].port = h.port; strlcpy(s_v[i].ip, ip, 16); s_v[i].h.port = h.port; save(); s_ver++; }
        }
        if (!paired && user) {
            int k = -1; for (int i = 0; i < s_nf; i++) if (!strcmp(s_found[i].id, h.id)) k = i;
            if (k < 0 && s_nf < LINK_FOUND) k = s_nf++;
            if (k >= 0) { s_found[k] = h; strlcpy(s_found_ip[k], ip, 16); s_ver++; }
        }
        U();
    }
    close(s);
}

static void task_fn(void *) {
    int64_t last_poll = 0, last_re = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        net_status_t ns; net_get_status(&ns);
        if (s_find_req) {
            s_find_req = false;
            if (ns.connected) discover(true);
            s_finding = false; L(); s_ver++; U();
        }
        if (!ns.connected) continue;
        int64_t now = esp_timer_get_time();
        if (now - last_poll >= POLL_S * 1000000LL || !last_poll) {
            last_poll = now;
            L(); int n = s_n; U();
            bool lost = false;
            for (int i = 0; i < n; i++) { poll_one(i); L(); if (i < s_n && s_fail[i] >= 3) lost = true; U(); }
            if (lost && now - last_re > 300000000LL) { last_re = now; discover(false); }   // maybe its address changed
        }
    }
}

// ---------------- API (UI task) ----------------
extern "C" void link_start(void) {
    if (s_mx) return;
    s_http = (char *)heap_caps_malloc(HTTP_CAP, MALLOC_CAP_SPIRAM);
    s_mx = xSemaphoreCreateMutex();
    if (!s_http || !s_mx) { ESP_LOGE(TAG, "no memory: Link off"); return; }
    load();
    for (int i = 0; i < s_n; i++) view_reset(i);
    if (xTaskCreatePinnedToCore(task_fn, "link", 6144, NULL, 1, &s_task, 0) != pdPASS) ESP_LOGE(TAG, "task not started");
}
extern "C" bool link_find(void) {
    if (!s_task || s_finding) return false;
    s_finding = true; s_find_req = true; xTaskNotifyGive(s_task);
    return true;
}
extern "C" bool link_finding(void) { return s_finding; }
extern "C" int link_found(link_hello_t *out, char ips[][16], int max) {
    if (!s_mx) return 0;
    L(); int n = 0;
    for (int i = 0; i < s_nf && n < max; i++) {
        bool paired = false; for (int k = 0; k < s_n; k++) if (!strcmp(s_rec[k].id, s_found[i].id)) paired = true;
        if (!paired) { out[n] = s_found[i]; strlcpy(ips[n], s_found_ip[i], 16); n++; }
    }
    U(); return n;
}
extern "C" bool link_pair(const char *id, char code_out[20], char *err, size_t en) {
    if (!s_mx) { strlcpy(err, "Link isn't running", en); return false; }
    L();
    int f = -1; for (int i = 0; i < s_nf; i++) if (!strcmp(s_found[i].id, id)) f = i;
    bool ok = f >= 0 && s_n < LINK_PEERS && ip_ok(s_found_ip[f]);
    if (!ok) { U(); strlcpy(err, f < 0 ? "Search again: that board is gone" : s_n >= LINK_PEERS ? "8 boards linked already: forget one first" : "Not a local address", en); return false; }
    for (int i = 0; i < s_n; i++) if (!strcmp(s_rec[i].id, id)) { U(); strlcpy(err, "Already linked", en); return false; }
    uint8_t r[10]; esp_fill_random(r, sizeof r);
    char code[20], norm[17]; link_code_make(r, code); mbedtls_platform_zeroize(r, sizeof r);
    rec_t *p = &s_rec[s_n]; memset(p, 0, sizeof *p);
    strlcpy(p->id, s_found[f].id, sizeof p->id); strlcpy(p->name, s_found[f].name, sizeof p->name);
    strlcpy(p->kind, s_found[f].kind, sizeof p->kind); strlcpy(p->fw, s_found[f].fw, sizeof p->fw);
    strlcpy(p->ip, s_found_ip[f], sizeof p->ip); p->port = s_found[f].port;
    ok = link_code_norm(code, norm) && link_key(norm, p->key);
    mbedtls_platform_zeroize(norm, sizeof norm);
    if (ok) { s_n++; view_reset(s_n - 1); save(); s_ver++; strlcpy(code_out, code, 20); }
    else { memset(p, 0, sizeof *p); strlcpy(err, "Could not make a key", en); }
    mbedtls_platform_zeroize(code, sizeof code);
    U();
    if (ok && s_task) xTaskNotifyGive(s_task);
    return ok;
}
extern "C" void link_forget(const char *id) {
    if (!s_mx) return;
    L();
    for (int i = 0; i < s_n; i++) if (!strcmp(s_rec[i].id, id)) {
        mbedtls_platform_zeroize(&s_rec[i], sizeof s_rec[i]);
        for (int k = i; k < s_n - 1; k++) { s_rec[k] = s_rec[k + 1]; s_v[k] = s_v[k + 1]; s_ok_us[k] = s_ok_us[k + 1]; s_fail[k] = s_fail[k + 1]; }
        s_n--; mbedtls_platform_zeroize(&s_rec[s_n], sizeof s_rec[s_n]); save(); s_ver++; break;
    }
    U();
}
extern "C" int link_get(link_view_t *out, int max) {
    if (!s_mx) return 0;
    L();
    int n = s_n < max ? s_n : max; int64_t now = esp_timer_get_time();
    for (int i = 0; i < n; i++) { out[i] = s_v[i]; out[i].seen_s = s_ok_us[i] ? (uint32_t)((now - s_ok_us[i]) / 1000000) : UINT32_MAX; }
    U(); return n;
}
extern "C" uint32_t link_version(void) { return s_ver; }
