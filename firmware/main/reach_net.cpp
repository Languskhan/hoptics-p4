// Reach, server side: asks the CoreScope server set on the Region page where a packet went, who hears a node,
// finds nodes and a node's adverts. There is no default server: with none set nothing is asked (RX_ST_NOSERVER).
// Every request runs on the Region feed's task through region_fetch() (same HTTPS client settings, CA check, no
// redirects, reply deadline, size cap, low-memory check), so there is never a second TLS connection. One ask at a
// time and only while the Reach page is open (the Verified mark's small checks run only while it is closed); a newer ask replaces a queued or running one. At least RX_GAP_US
// between asks, doubling back-off after failures (10 s up to 2 min, shown as wait_s). Replies are parsed by
// reach_parse.h. Nothing here transmits on the mesh.
//
// Memory: the page's result (rx_result_t, ~14 KB) lives in PSRAM from reach_set_open(true) to (false). The task
// works in its own PSRAM block made per ask and copies into the result under the mutex only if the page is still
// open and the ask is still the newest (generation check), so closing the page mid-request never leaves it
// writing to freed memory.
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "net.h"
#include "region.h"
#include "reach.h"
#include "reach_parse.h"
#include "reach_calc.h"
#include "node.h"
#include "prefs.h"

static const char *TAG = "REACH";

#define RX_GAP_US   (2 * 1000000LL)    // between asks: the server isn't asked more often than this
#define RX_STEP_MS  300                // between the requests that make up one ask
#define RX_BODY_MAX (128 * 1024)       // traces of a busy packet are the largest (~300 reports); fits the RG_MAX_BODY buffer

typedef struct { uint8_t kind; uint8_t hash[8]; char key[RX_KEY_HEX + 1]; char q[32]; } rx_ask_t;
typedef struct {                       // the task's own scratch for one ask (PSRAM): keeps the feed task's stack small
    rx_result_t r;
    rg_snap_t snap;
    char url[RG_URL_MAX + 1];
    char u[RG_URL_MAX + 720];          // request URL: room for RX_BATCH codes of 6 hex + "%2C"
    char err[72];
} rx_work_t;

static SemaphoreHandle_t s_mx;
static rx_result_t *s_res;             // PSRAM, only while open; only under s_mx
static rx_ask_t s_q; static bool s_qhave;
static uint32_t s_gen;                 // bumps on open, close and every new ask: a running ask with an older one is dropped
static uint32_t s_seq, s_fails;
static int64_t s_next_us;              // no ask starts before this (gap or back-off)

#define LOCK() xSemaphoreTake(s_mx, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s_mx)

static void set_state(uint8_t st) {    // under s_mx, s_res set
    if (s_res->state != st) { s_res->state = st; s_seq++; }
}
// The server set and the Wi-Fi as they are now (under s_mx, s_res set). false: nothing can be asked (NOSERVER/NOWIFI).
static bool set_link(const char *url, bool wifi) {
    char host[64] = ""; if (url[0]) rg_host(url, host, sizeof host);
    if (strcmp(host, s_res->host)) { strlcpy(s_res->host, host, sizeof s_res->host); s_seq++; }
    if (!url[0]) { s_qhave = false; set_state(RX_ST_NOSERVER); return false; }
    if (!wifi) { set_state(RX_ST_NOWIFI); return false; }   // a waiting ask runs once Wi-Fi is back
    if (s_res->state == RX_ST_NOSERVER || s_res->state == RX_ST_NOWIFI) set_state(s_qhave ? RX_ST_BUSY : RX_ST_IDLE);
    return true;
}

extern "C" void reach_init(void) {
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
}

extern "C" void reach_set_open(bool on) {
    if (!s_mx) return;
    rx_result_t *p = NULL;
    if (on) {
        LOCK(); bool have = s_res != NULL; UNLOCK();
        if (have) return;
        p = (rx_result_t *)heap_caps_calloc(1, sizeof *p, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) { ESP_LOGW(TAG, "no memory for results"); return; }
        // the server and Wi-Fi are known from the first copy: the feed task (lower priority than the UI) runs only
        // after the page has drawn, and a page that first saw no server would never ask about the packet it opened on
        char url[RG_URL_MAX + 1], code[RG_CODE_MAX + 1];
        region_get_cfg(url, sizeof url, code, sizeof code);
        net_status_t ns; net_get_status(&ns);
        LOCK();
        if (!s_res) { s_res = p; p = NULL; s_res->state = RX_ST_IDLE; s_gen++; s_seq++; set_link(url, ns.connected); }
        UNLOCK();
    } else {
        LOCK(); p = s_res; s_res = NULL; s_qhave = false; s_gen++; s_seq++; UNLOCK();
    }
    heap_caps_free(p);                 // close: the old result; open: the copy that lost a race (NULL is fine)
}

static bool ask(const rx_ask_t *a) {
    if (!s_mx) return false;
    char url[RG_URL_MAX + 1], code[RG_CODE_MAX + 1];
    region_get_cfg(url, sizeof url, code, sizeof code);
    int64_t now = esp_timer_get_time();
    LOCK();
    if (!s_res || !url[0] || (s_fails && now < s_next_us)) { UNLOCK(); return false; }
    s_q = *a; s_qhave = true; s_gen++;
    s_res->kind = a->kind; s_res->err[0] = 0; s_res->state = RX_ST_BUSY; s_seq++;
    UNLOCK();
    if (!region_wake()) {              // the feed task never started (out of memory at boot)
        LOCK();
        if (s_res) { s_qhave = false; snprintf(s_res->err, sizeof s_res->err, "Not enough memory for server requests"); s_res->state = RX_ST_ERROR; s_seq++; }
        UNLOCK();
        return false;
    }
    return true;
}
extern "C" bool reach_ask_packet(const uint8_t hash[8]) {
    if (!hash) return false;
    rx_ask_t a = {}; a.kind = RX_Q_PACKET; memcpy(a.hash, hash, 8);
    return ask(&a);
}
extern "C" bool reach_ask_links(const char *key_hex64) {
    rx_ask_t a = {}; a.kind = RX_Q_LINKS;
    return rx_key64(key_hex64, a.key) && ask(&a);
}
extern "C" bool reach_ask_find(const char *q) {
    rx_ask_t a = {}; a.kind = RX_Q_FIND;
    return rx_query_ok(q, a.q) && ask(&a);
}
extern "C" bool reach_ask_adverts(const char *key_hex64) {
    rx_ask_t a = {}; a.kind = RX_Q_ADVERTS;
    return rx_key64(key_hex64, a.key) && ask(&a);
}
extern "C" uint32_t reach_seq(void) {
    if (!s_mx) return 0;
    LOCK(); uint32_t v = s_seq; UNLOCK();
    return v;
}
extern "C" bool reach_get(rx_result_t *out) {
    if (!s_mx || !out) return false;
    int64_t now = esp_timer_get_time();
    LOCK();
    bool ok = s_res != NULL;
    if (ok) {
        *out = *s_res;
        out->seq = s_seq;
        out->wait_s = s_fails && s_next_us > now ? (uint32_t)((s_next_us - now) / 1000000) + 1 : 0;
    }
    UNLOCK();
    return ok;
}

// ---------------- Verified mark ----------------
typedef struct { uint8_t hash[8]; int64_t t0; int64_t next; uint8_t tries, n, need; bool used; } vfy_t;   // next 0 = done
static vfy_t s_v[RX_VFY_MAX]; static uint32_t s_vver; static uint8_t s_vm[16][6]; static int s_vmn;   // under s_mx
static vfy_t *vfy_find(const uint8_t *h) { for (auto &v : s_v) if (v.used && !memcmp(v.hash, h, 8)) return &v; return NULL; }
extern "C" void reach_verify_track(const uint8_t hash[8], uint32_t age_ms, int need) {
    if (!s_mx || age_ms >= RX_VFY_WINDOW_MS) return;
    LOCK();
    vfy_t *v = vfy_find(hash);
    if (!v) {
        v = &s_v[0];
        for (auto &x : s_v) { if (!x.used) { v = &x; break; } if (x.t0 < v->t0) v = &x; }        // a free slot, else the oldest
        memset(v, 0, sizeof *v); v->used = true; memcpy(v->hash, hash, 8);
        v->t0 = esp_timer_get_time() - (int64_t)age_ms * 1000; v->next = v->t0 + (int64_t)rx_vfy_due_ms(0) * 1000;
    }
    v->need = (uint8_t)need;
    UNLOCK();
}
extern "C" void reach_verify_mine(const uint8_t (*keys)[6], int n) {
    if (!s_mx) return;
    LOCK(); s_vmn = n < 0 ? 0 : n > 16 ? 16 : n; if (s_vmn) memcpy(s_vm, keys, (size_t)s_vmn * 6); UNLOCK();
}
extern "C" int reach_verify_count(const uint8_t hash[8]) { if (!s_mx) return 0; LOCK(); vfy_t *v = vfy_find(hash); int n = v ? v->n : 0; UNLOCK(); return n; }
extern "C" uint32_t reach_verify_version(void) { if (!s_mx) return 0; LOCK(); uint32_t v = s_vver; UNLOCK(); return v; }

// ---------------- the web dashboard's lookups (reach.h) ----------------
static int get(rx_work_t *w, char *buf, int cap);
enum { W_IDLE = 0, W_QUEUED, W_BUSY, W_DONE, W_FAILED };
static struct { uint8_t state; uint32_t id; int64_t at; char *path, *body; size_t len; char err[72]; } s_w;   // under s_mx
#define W_KEEP_US (60 * 1000000LL)     // a reply nobody fetched
extern "C" uint32_t reach_web_ask(const char *path, char *err, size_t en) {
    if (!s_mx || !path || strncmp(path, "/api/", 5) || strlen(path) > 600) { snprintf(err, en, "Bad request"); return 0; }
    char url[RG_URL_MAX + 1], code[RG_CODE_MAX + 1];
    region_get_cfg(url, sizeof url, code, sizeof code);
    if (!url[0]) { snprintf(err, en, "No server is set"); return 0; }
    size_t n = strlen(path) + 1;
    char *p = (char *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), *old = NULL, *body = NULL;
    if (!p) { snprintf(err, en, "Not enough memory"); return 0; }
    memcpy(p, path, n);
    uint32_t id = 0;
    LOCK();
    if (s_w.state != W_QUEUED && s_w.state != W_BUSY) {
        old = s_w.path; body = s_w.body;
        s_w.path = p; s_w.body = NULL; s_w.len = 0; s_w.err[0] = 0; p = NULL;
        if (!++s_w.id) s_w.id = 1;
        id = s_w.id; s_w.state = W_QUEUED;
    }
    UNLOCK();
    heap_caps_free(p); heap_caps_free(old); heap_caps_free(body);
    if (!id) snprintf(err, en, "busy");
    else if (!region_wake()) {         // the feed task never started
        LOCK(); if (s_w.id == id) s_w.state = W_IDLE; UNLOCK();
        snprintf(err, en, "Not enough memory"); return 0;
    }
    return id;
}
extern "C" int reach_web_take(uint32_t id, char **body, size_t *len, char *err, size_t en) {
    *body = NULL; *len = 0;
    if (!s_mx) { snprintf(err, en, "gone"); return -1; }
    int r = -1;
    LOCK();
    if (!id || id != s_w.id || s_w.state == W_IDLE) snprintf(err, en, "gone");
    else if (s_w.state == W_QUEUED || s_w.state == W_BUSY) r = 0;
    else {
        if (s_w.state == W_DONE && s_w.body) { *body = s_w.body; *len = s_w.len; s_w.body = NULL; r = 1; }
        else snprintf(err, en, "%s", s_w.err[0] ? s_w.err : "failed");
        s_w.state = W_IDLE;
    }
    UNLOCK();
    return r;
}
// Region task: run the waiting one. Kept out of line, like the steps below (stack)
static __attribute__((noinline)) void web_service(char *buf, int cap) {
    char *path = NULL, *old = NULL; uint32_t id = 0;
    LOCK();
    if ((s_w.state == W_DONE || s_w.state == W_FAILED) && esp_timer_get_time() - s_w.at > W_KEEP_US) { old = s_w.body; s_w.body = NULL; s_w.state = W_IDLE; }
    if (s_w.state == W_QUEUED) { s_w.state = W_BUSY; path = s_w.path; s_w.path = NULL; id = s_w.id; }
    UNLOCK();
    heap_caps_free(old);
    if (!path) return;
    char url[RG_URL_MAX + 1], code[RG_CODE_MAX + 1], err[72] = "";
    region_get_cfg(url, sizeof url, code, sizeof code);
    net_status_t ns; net_get_status(&ns);
    char *body = NULL; int n = -1;
    if (!url[0]) snprintf(err, sizeof err, "No server is set");
    else if (!ns.connected) snprintf(err, sizeof err, "No Wi-Fi");
    else {
        rx_work_t *w = (rx_work_t *)heap_caps_calloc(1, sizeof *w, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!w) snprintf(err, sizeof err, "Not enough memory");
        else {
            snprintf(w->u, sizeof w->u, "%s%s", url, path);
            n = get(w, buf, cap > RX_BODY_MAX ? RX_BODY_MAX : cap);
            if (n == 0) { snprintf(err, sizeof err, "not found"); n = -1; }
            else if (n < 0) snprintf(err, sizeof err, "%s", w->err);
            heap_caps_free(w);
        }
        if (n > 0) {
            body = (char *)heap_caps_malloc((size_t)n + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (body) { memcpy(body, buf, (size_t)n); body[n] = 0; }
            else snprintf(err, sizeof err, "Not enough memory");
        }
    }
    heap_caps_free(path);
    LOCK();
    if (s_w.id == id && s_w.state == W_BUSY) {
        s_w.at = esp_timer_get_time();
        s_w.body = body; s_w.len = body ? (size_t)n : 0; s_w.state = body ? W_DONE : W_FAILED; body = NULL;
        snprintf(s_w.err, sizeof s_w.err, "%s", err);
    }
    UNLOCK();
    heap_caps_free(body);
}

// ---------------- the feed task's side ----------------
static bool still(uint32_t gen) {      // page open and this ask still the newest
    LOCK(); bool ok = s_res && s_gen == gen; UNLOCK();
    return ok;
}
// One GET of w->u. > 0: body length; 0: the server doesn't have it (HTTP 404: Scope treats it as nothing there);
// -1: failed (w->err in plain words).
static int get(rx_work_t *w, char *buf, int cap) {
    char ua[64]; snprintf(ua, sizeof ua, "HopticsP4/%.20s (reach)", esp_app_get_description()->version);
    int st = 0;
    int n = region_fetch(w->u, ua, buf, cap, &st, w->err, sizeof w->err);
    if (st == 404) return 0;
    // (Scope adds "Try again in a few seconds": here the page shows the real back-off, 10 s to 2 min)
    if (st == 429 || st == 503) { snprintf(w->err, sizeof w->err, "The server is busy."); return -1; }
    if (st && st != 200) { snprintf(w->err, sizeof w->err, "The server answered with an error (%d).", st); return -1; }
    return n;
}
static int odd(rx_work_t *w) { snprintf(w->err, sizeof w->err, "The server's reply wasn't understood."); return -1; }
static void step_gap(void) { vTaskDelay(pdMS_TO_TICKS(RX_STEP_MS)); }

// Each returns 1 done, 0 answered "not there" (w->err in plain words), -1 failed (w->err), -2 dropped (page closed
// or a newer ask came in). Kept out of line: inlined, every parser's locals sat in reach_service's frame under the
// TLS handshake (1.2 KB, -fstack-usage); now only the running step's frame is there (~0.4 KB).
static __attribute__((noinline)) int do_packet(const rx_ask_t *a, rx_work_t *w, char *buf, int cap, uint32_t gen) {
    char h[17]; rx_hash_hex(a->hash, h);
    rx_follow_t *f = &w->r.pk;
    snprintf(w->u, sizeof w->u, "%s/api/packets?hash=%s&limit=1", w->url, h);
    int n = get(w, buf, cap);
    if (n < 0) return -1;
    int rc = n ? rx_parse_packet(buf, (size_t)n, a->hash, f) : 0;
    if (rc < 0) return odd(w);
    if (rc == 0) { snprintf(w->err, sizeof w->err, "This server hasn't seen that packet."); return 0; }
    step_gap(); if (!still(gen)) return -2;
    snprintf(w->u, sizeof w->u, "%s/api/traces/%s", w->url, h);
    n = get(w, buf, cap);
    if (n < 0) return -1;
    if (n > 0 && !rx_parse_traces(buf, (size_t)n, f)) return odd(w);
    for (int i = 0; i < f->nh; i += RX_BATCH) {        // names and places for the path codes
        step_gap(); if (!still(gen)) return -2;
        int at = snprintf(w->u, sizeof w->u, "%s/api/resolve-hops?hops=", w->url);
        if (at <= 0 || at >= (int)sizeof w->u || !rx_hops_query(f, i, w->u + at, sizeof w->u - (size_t)at)) break;
        n = get(w, buf, cap);
        if (n < 0) return -1;
        if (n > 0 && !rx_parse_places(buf, (size_t)n, f)) return odd(w);
    }
    rx_place_reports(f, region_get(&w->snap) ? &w->snap : NULL);
    return 1;
}
static __attribute__((noinline)) int do_links(const rx_ask_t *a, rx_work_t *w, char *buf, int cap, uint32_t gen) {
    static const uint8_t days[2] = {3, 1};             // a busy server can be slow adding up 3 days; 1 will do
    int n = -1; uint8_t d = 3;
    for (int i = 0; i < 2; i++) {
        if (i) { step_gap(); if (!still(gen)) return -2; }
        d = days[i];
        snprintf(w->u, sizeof w->u, "%s/api/nodes/%s/reach?days=%u", w->url, a->key, (unsigned)d);
        n = get(w, buf, cap);
        if (n >= 0) break;
    }
    if (n < 0) return -1;
    if (n == 0) { snprintf(w->err, sizeof w->err, "This server doesn't know that node yet."); return 0; }
    if (!rx_parse_links(buf, (size_t)n, d, &w->r.links)) return odd(w);
    rx_mark_links(&w->r.links, region_get(&w->snap) ? &w->snap : NULL);
    return 1;
}
static __attribute__((noinline)) int do_find(const rx_ask_t *a, rx_work_t *w, char *buf, int cap) {
    char q[32 * 3 + 1];
    if (!rx_pct(a->q, q, sizeof q)) return odd(w);
    snprintf(w->u, sizeof w->u, "%s/api/nodes/search?q=%s", w->url, q);
    int n = get(w, buf, cap);
    if (n < 0) return -1;
    int k = n ? rx_parse_find(buf, (size_t)n, a->q, w->r.nodes, RX_FIND_MAX) : 0;
    if (k < 0) return odd(w);
    w->r.nn = (uint8_t)k;
    return 1;
}
static __attribute__((noinline)) int do_adverts(const rx_ask_t *a, rx_work_t *w, char *buf, int cap) {
    snprintf(w->u, sizeof w->u, "%s/api/packets?node=%s&type=4&limit=%d", w->url, a->key, RX_ADV_MAX);
    int n = get(w, buf, cap);
    if (n < 0) return -1;
    int k = n ? rx_parse_adverts(buf, (size_t)n, a->key, w->r.adv, RX_ADV_MAX) : 0;
    if (k < 0) return odd(w);
    w->r.nadv = (uint8_t)k;
    return 1;
}

// One waiting check, if any is due. Runs on the feed task, only while the Reach page is closed.
static __attribute__((noinline)) void verify_service(char *buf, int cap) {
    if (!prefs()->verify) return;
    int64_t now = esp_timer_get_time(); uint8_t hash[8]; bool have = false;
    static int64_t s_vnext;                                          // task only: gap between checks, longer after a failure
    if (now < s_vnext) return;
    LOCK();
    for (auto &v : s_v) if (v.used && v.next && now >= v.next && !have) { memcpy(hash, v.hash, 8); have = true; }
    UNLOCK();
    if (!have) return;
    char url[RG_URL_MAX + 1], code[RG_CODE_MAX + 1];
    region_get_cfg(url, sizeof url, code, sizeof code);
    net_status_t ns; net_get_status(&ns);
    if (!url[0] || !ns.connected) return;
    s_vnext = now + 5 * 1000000LL;
    rx_work_t *w = (rx_work_t *)heap_caps_calloc(1, sizeof *w, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!w) return;
    char h[17]; rx_hash_hex(hash, h);
    snprintf(w->u, sizeof w->u, "%s/api/traces/%s", url, h);
    int n = get(w, buf, cap > RX_BODY_MAX ? RX_BODY_MAX : cap), cnt = 0;
    bool ok = n >= 0;
    if (n > 0) {
        ok = rx_parse_traces(buf, (size_t)n, &w->r.pk);
        char skip[17][13]; uint8_t me[32]; hx_node_pubkey(me);
        LOCK(); int ns2 = s_vmn; for (int i = 0; i <= ns2; i++) { const uint8_t *k = i ? s_vm[i - 1] : me; for (int b = 0; b < 6; b++) snprintf(skip[i] + 2 * b, 3, "%02X", k[b]); } UNLOCK();
        if (ok) cnt = rx_vfy_count(w->r.pk.r, w->r.pk.nr, skip, ns2 + 1);
    }
    heap_caps_free(w);
    if (!ok) s_vnext = esp_timer_get_time() + 60 * 1000000LL;
    LOCK();
    vfy_t *v = vfy_find(hash);
    if (v) {
        if (cnt > v->n) { v->n = (uint8_t)(cnt > 255 ? 255 : cnt); s_vver++; }
        v->tries++;                                                  // a failed one counts too: never more than five asks a message
        uint32_t due = v->n >= v->need ? 0 : rx_vfy_due_ms(v->tries);
        v->next = due ? v->t0 + (int64_t)due * 1000 : 0;
    }
    UNLOCK();
}

// Called by the Region feed task every loop (about once a second, sooner when woken). Returns at once while the
// page is closed; otherwise keeps the NOSERVER / NOWIFI state current and runs the waiting ask when it's due.
extern "C" void reach_service(char *buf, int cap) {
    if (!s_mx || !buf) return;
    web_service(buf, cap);
    LOCK(); bool open = s_res != NULL; UNLOCK();
    if (!open) { verify_service(buf, cap); return; }
    char url[RG_URL_MAX + 1], code[RG_CODE_MAX + 1];
    region_get_cfg(url, sizeof url, code, sizeof code);
    net_status_t ns; net_get_status(&ns);
    int64_t now = esp_timer_get_time();
    LOCK();
    if (!s_res) { UNLOCK(); return; }
    if (!set_link(url, ns.connected) || !s_qhave || now < s_next_us) { UNLOCK(); return; }
    rx_ask_t a = s_q; s_qhave = false; uint32_t gen = s_gen;
    UNLOCK();

    if (cap > RX_BODY_MAX) cap = RX_BODY_MAX;
    rx_work_t *w = (rx_work_t *)heap_caps_calloc(1, sizeof *w, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int rc;
    if (!w) rc = -3;
    else {
        strlcpy(w->url, url, sizeof w->url);
        rc = a.kind == RX_Q_PACKET ? do_packet(&a, w, buf, cap, gen)
           : a.kind == RX_Q_LINKS ? do_links(&a, w, buf, cap, gen)
           : a.kind == RX_Q_FIND ? do_find(&a, w, buf, cap)
           : a.kind == RX_Q_ADVERTS ? do_adverts(&a, w, buf, cap) : -2;
    }
    if (rc == -1 && w) ESP_LOGW(TAG, "ask %u: %s", (unsigned)a.kind, w->err);
    char now_url[RG_URL_MAX + 1];
    region_get_cfg(now_url, sizeof now_url, code, sizeof code);
    LOCK();
    rx_after(rc, &s_fails, esp_timer_get_time(), RX_GAP_US, &s_next_us);
    // publish only to the page that asked, for the ask it made, from the server still set
    if (rc != -2 && s_res && s_gen == gen && !strcmp(url, now_url)) {
        if (!w) {
            snprintf(s_res->err, sizeof s_res->err, "Not enough memory");
        } else {
            if (a.kind == RX_Q_PACKET) s_res->pk = w->r.pk;
            else if (a.kind == RX_Q_LINKS) s_res->links = w->r.links;
            else if (a.kind == RX_Q_FIND) { s_res->nn = w->r.nn; memcpy(s_res->nodes, w->r.nodes, sizeof s_res->nodes); }
            else { s_res->nadv = w->r.nadv; memcpy(s_res->adv, w->r.adv, sizeof s_res->adv); }
            snprintf(s_res->err, sizeof s_res->err, "%s", rc == 1 ? "" : w->err);
        }
        s_res->kind = a.kind;
        s_res->state = rc == 1 ? RX_ST_DONE : RX_ST_ERROR;
        s_seq++;
    } else if (rc != -2 && s_res && s_gen == gen) {     // the server was changed meanwhile: its answer isn't shown
        s_res->state = RX_ST_IDLE; s_res->err[0] = 0; s_seq++;
    }
    UNLOCK();
    heap_caps_free(w);
}
