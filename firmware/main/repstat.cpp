// Repeater stats, mesh-task side: one guest login + status request at a time, results kept per repeater in PSRAM.
// Security / RF notes:
//  - Only two packet kinds ever leave here: MeshCore's login (ANON_REQ with the password) and REQ_TYPE_GET_STATUS.
//    No CLI text, no admin requests, nothing that changes a repeater.
//  - Rate limits live here, on the mesh task (the UI only mirrors them): one exchange per 30 s, the same repeater at
//    most once per 60 s, and at most 20 exchanges in any hour (about 40 short packets: well under 1 % airtime).
//  - The password is never logged. It sits in one RAM slot from the tap until the mesh task sends it, and is wiped
//    then; if "remember" is ticked it is kept until the login answer and written to NVS only if the login worked and
//    gave guest or read-only rights (never read-write or admin). The NVS write happens in repstat_tick, never inside
//    MeshCore's receive callback. Stored passwords are capped (15 chars, 32 repeaters) and can be forgotten.
//  - Replies are authenticated by MeshCore (shared-secret MAC) and matched to the repeater we asked; a status reply
//    must also echo our request tag, and a login answer must be login-sized, so a late reply to an earlier exchange
//    is never taken for this one. A login answer has no tag: while an earlier unanswered login to the same repeater
//    could still answer (RS_LATE_MS), the answer still gives stats but the password is not remembered.
//    The bytes are still parsed with strict length checks (repstat_parse.h).
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "nvs.h"
#include "node.h"
#include "repstat.h"

#define RS_NVS_NS "hxrs"
#define RS_NVS_MAX 32                 // remembered passwords at most

// Login packet: header + path_len + path + dest hash + our 32-byte key + MAC + up to 32 encrypted bytes.
// Its answer rides back on a path return (or a plain datagram): about the same size. Status: a 16-byte request,
// a 64-byte answer. The path bytes are added per route.
#define LOGIN_REQ_B   69
#define LOGIN_RESP_B  56
#define STAT_REQ_B    22
#define STAT_RESP_B   86
#define FLOOD_PATH_B  16              // guess for a flood's path (8 hops of 2-byte codes)

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
#define LOCK()   portENTER_CRITICAL(&s_mux)
#define UNLOCK() portEXIT_CRITICAL(&s_mux)

typedef struct { uint8_t pub[6]; uint32_t t_req_ms, t_use_ms, t_noans_ms; rs_entry_t e; } slot_t;   // t_noans_ms: see rs_login_unsure
EXT_RAM_BSS_ATTR static slot_t s_tab[RS_TABLE_MAX];
static int s_tab_n;                                   // under s_mux
static rs_job_t s_job;                                // under s_mux
static uint32_t s_last_any, s_hour[RS_HOUR_MAX]; static int s_hour_i;   // under s_mux
static struct { bool full, remember, use_saved; uint8_t pub[6]; char pw[RS_PW_MAX + 1]; } s_mb;   // under s_mux
// mesh task only
static char s_keep_pw[RS_PW_MAX + 1]; static bool s_keep, s_send_status, s_unsure; static uint32_t s_tag; static uint8_t s_perms;

static const char *TAG = "REPSTAT";   // logs routes, sizes and tags only: never a password
static uint32_t ms_now(void) { uint32_t t = (uint32_t)(esp_timer_get_time() / 1000); return t ? t : 1; }
static void wipe(void *p, size_t n) { volatile uint8_t *v = (volatile uint8_t *)p; while (n--) *v++ = 0; }
static bool active(uint8_t st) { return st == RS_SENDING || st == RS_LOGIN || st == RS_STATUS; }

// ---- table (call under s_mux) ----
static slot_t *slot_find(const uint8_t pub[6], bool create, uint32_t now) {
    for (int i = 0; i < s_tab_n; i++) if (!memcmp(s_tab[i].pub, pub, 6)) return &s_tab[i];
    if (!create) return NULL;
    int k = s_tab_n;
    if (s_tab_n >= RS_TABLE_MAX) { k = 0; for (int i = 1; i < s_tab_n; i++) if (s_tab[i].t_use_ms < s_tab[k].t_use_ms) k = i; }   // least recently used
    else s_tab_n++;
    memset(&s_tab[k], 0, sizeof s_tab[k]); memcpy(s_tab[k].pub, pub, 6); s_tab[k].t_use_ms = now;
    return &s_tab[k];
}
static void job_set(uint8_t st) { LOCK(); s_job.state = st; s_job.seq++; UNLOCK(); }
static void forget_pw(void) { wipe(s_keep_pw, sizeof s_keep_pw); s_keep = false; }

// ---- remembered passwords (NVS "hxrs", key p + 12 hex digits of the key prefix) ----
static void pw_key(char k[16], const uint8_t pub[6]) { snprintf(k, 16, "p%02x%02x%02x%02x%02x%02x", pub[0], pub[1], pub[2], pub[3], pub[4], pub[5]); }
static bool pw_load(const uint8_t pub[6], char out[RS_PW_MAX + 1]) {
    char k[16]; pw_key(k, pub);
    nvs_handle_t h; size_t n = RS_PW_MAX + 1;
    out[0] = 0;
    if (nvs_open(RS_NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    bool ok = nvs_get_str(h, k, out, &n) == ESP_OK;
    nvs_close(h);
    out[RS_PW_MAX] = 0;
    if (!ok || !rs_pw_ok(out)) { wipe(out, RS_PW_MAX + 1); return false; }
    return true;
}
static int pw_count(void) {
    int n = 0; nvs_iterator_t it = NULL;
    esp_err_t e = nvs_entry_find(NVS_DEFAULT_PART_NAME, RS_NVS_NS, NVS_TYPE_STR, &it);
    while (e == ESP_OK && n < 1000) { n++; e = nvs_entry_next(&it); }
    nvs_release_iterator(it);
    return n;
}
static bool pw_save(const uint8_t pub[6], const char *pw, bool *full) {
    *full = false;
    if (!rs_pw_ok(pw)) return false;
    char k[16]; pw_key(k, pub);
    nvs_handle_t h;
    if (!repstat_pw_saved(pub) && pw_count() >= RS_NVS_MAX) { *full = true; return false; }
    if (nvs_open(RS_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_str(h, k, pw) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}
extern "C" bool repstat_pw_saved(const uint8_t pub6[6]) {
    char k[16]; pw_key(k, pub6);
    nvs_handle_t h; size_t n = 0;
    if (nvs_open(RS_NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    bool ok = nvs_get_str(h, k, NULL, &n) == ESP_OK && n >= 1 && n <= RS_PW_MAX + 1;   // length only: never read out
    nvs_close(h);
    return ok;
}
extern "C" void repstat_pw_forget(const uint8_t pub6[6]) {
    char k[16]; pw_key(k, pub6);
    nvs_handle_t h;
    if (nvs_open(RS_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_erase_key(h, k) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

// ---- UI side ----
extern "C" bool repstat_request(const uint8_t pub6[6], const char *pw, bool remember, bool use_saved) {
    if (!pub6) return false;
    if (!pw) pw = "";
    bool bad = !rs_pw_ok(pw), ok = false;
    hx_status_t st; hx_get_status(&st);                            // no radio = no mesh task to take the request
    LOCK();
    if (!s_mb.full && !active(s_job.state)) {
        uint32_t seq = s_job.seq;
        memset(&s_job, 0, sizeof s_job);                           // keep nothing but the counter
        s_job.seq = seq + 1;
        memcpy(s_job.pub, pub6, 6); s_job.t_start_ms = ms_now();
        if (bad) s_job.state = RS_F_BADPW;
        else if (!st.radio_ok) s_job.state = RS_F_SEND;
        else {
            s_job.state = RS_SENDING;
            memcpy(s_mb.pub, pub6, 6); strlcpy(s_mb.pw, pw, sizeof s_mb.pw);
            s_mb.remember = remember; s_mb.use_saved = use_saved; s_mb.full = true;
            ok = true;
        }
    }
    UNLOCK();
    return ok;
}
extern "C" void repstat_get_job(rs_job_t *o) { LOCK(); *o = s_job; UNLOCK(); }
extern "C" bool repstat_get(const uint8_t pub6[6], rs_entry_t *o) {
    bool ok = false;
    LOCK();
    slot_t *s = slot_find(pub6, false, 0);
    if (s && s->e.have) { *o = s->e; ok = true; }
    UNLOCK();
    return ok;
}
extern "C" uint32_t repstat_wait_ms(const uint8_t pub6[6]) {
    uint32_t now = ms_now(), hour[RS_HOUR_MAX];
    LOCK();
    slot_t *s = slot_find(pub6, false, 0);
    uint32_t last_any = s_last_any, last_this = s ? s->t_req_ms : 0;
    memcpy(hour, s_hour, sizeof hour);
    UNLOCK();
    return rs_wait_ms(now, last_any, last_this, hour, RS_HOUR_MAX);
}

// ---- mesh task ----
static uint32_t timeout_for(uint8_t path_len, int req_b, int resp_b, bool *clock_set) {
    hx_status_t st; hx_get_status(&st);
    if (clock_set) *clock_set = st.clock_set;
    int hops = -1, pb = FLOOD_PATH_B;
    if (path_len != 0xFF) { hops = path_len & 63; pb = hops * ((path_len >> 6) + 1); }
    return rs_timeout_ms(hops, req_b + pb, resp_b + pb, st.sf, st.bw, st.cr);
}
static void start(const uint8_t pub[6], char *pw, bool remember, bool use_saved) {
    uint32_t now = ms_now(), hour[RS_HOUR_MAX];
    LOCK();
    slot_t *s = slot_find(pub, false, 0);
    uint32_t last_any = s_last_any, last_this = s ? s->t_req_ms : 0;
    memcpy(hour, s_hour, sizeof hour);
    UNLOCK();
    if (rs_wait_ms(now, last_any, last_this, hour, RS_HOUR_MAX)) { job_set(RS_F_WAIT); return; }
    if (!pw[0] && use_saved) pw_load(pub, pw);
    if (!rs_pw_ok(pw)) { job_set(RS_F_BADPW); return; }
    uint8_t type = 0, pl = 0xFF;
    int r = hx_mesh_login(pub, pw, &type, &pl);
    if (r < 0) { job_set(RS_F_NOTREPEATER); return; }
    if (r == 0) { job_set(RS_F_SEND); return; }                  // nothing went out: not counted against the limits
    bool clk = true;
    uint32_t to = timeout_for(r == 1 ? 0xFF : pl, LOGIN_REQ_B, LOGIN_RESP_B, &clk);
    ESP_LOGI(TAG, "login sent (%s, path 0x%02X), wait %u ms", r == 1 ? "flood" : "direct", pl, (unsigned)to);
    LOCK();
    s_last_any = now;
    slot_t *e = slot_find(pub, true, now); e->t_req_ms = now; e->t_use_ms = now;
    s_hour[s_hour_i] = now; s_hour_i = (s_hour_i + 1) % RS_HOUR_MAX;
    s_job.state = RS_LOGIN; s_job.flood = r == 1; s_job.hops = (uint8_t)(pl == 0xFF ? 0 : pl & 63);
    s_job.t_start_ms = now; s_job.timeout_ms = to; s_job.clock_unset = !clk; s_job.seq++;
    UNLOCK();
    if (remember && pw[0]) { strlcpy(s_keep_pw, pw, sizeof s_keep_pw); s_keep = true; }   // a blank password needs no saving
}
extern "C" void repstat_tick(void) {
    // 1. a new request from the UI: take it and wipe the slot at once
    struct { bool got, remember, use_saved; uint8_t pub[6]; char pw[RS_PW_MAX + 1]; } m = {};
    LOCK();
    if (s_mb.full) {
        m.got = true; m.remember = s_mb.remember; m.use_saved = s_mb.use_saved;
        memcpy(m.pub, s_mb.pub, 6); memcpy(m.pw, s_mb.pw, sizeof m.pw);
        wipe(&s_mb, sizeof s_mb);
    }
    UNLOCK();
    if (m.got) { forget_pw(); s_send_status = false; m.pw[RS_PW_MAX] = 0; start(m.pub, m.pw, m.remember, m.use_saved); }
    wipe(&m, sizeof m);

    // 2. logged in: remember the password if asked (and allowed), then ask for the status (same exchange, so not
    //    rate-limited again). Both here, outside MeshCore's receive path: an NVS write can take tens of ms.
    if (s_send_status) {
        s_send_status = false;
        uint8_t pub[6], pl = 0xFF; uint32_t tag = 0;
        LOCK(); memcpy(pub, s_job.pub, 6); bool still = s_job.state == RS_LOGIN; UNLOCK();
        if (still && s_keep) {
            bool saved = false, admin = false, full = false;
            if (!rs_pw_storable(s_perms)) admin = true;            // never store a password that opens more than read-only
            else if (!s_unsure) saved = pw_save(pub, s_keep_pw, &full);
            LOCK(); s_job.saved = saved; s_job.not_saved_admin = admin; s_job.not_saved_full = full;
            s_job.not_saved_unsure = !admin && s_unsure; s_job.seq++; UNLOCK();
        }
        forget_pw();
        if (still) {
            int r = hx_mesh_status_req(pub, &tag, &pl);
            if (r <= 0) job_set(r < 0 ? RS_F_NOTREPEATER : RS_F_SEND);
            else {
                uint32_t to = timeout_for(r == 1 ? 0xFF : pl, STAT_REQ_B, STAT_RESP_B, NULL);
                s_tag = tag;
                ESP_LOGI(TAG, "status request sent (%s, path 0x%02X), tag %08lX, wait %u ms", r == 1 ? "flood" : "direct", pl, (unsigned long)tag, (unsigned)to);
                LOCK(); s_job.state = RS_STATUS; s_job.t_start_ms = ms_now(); s_job.timeout_ms = to; s_job.seq++; UNLOCK();
            }
        }
    }

    // 3. timeouts
    uint32_t now = ms_now(); bool failed = false; uint8_t lg_st = 0; uint32_t lg_to = 0;
    LOCK();
    if ((s_job.state == RS_LOGIN || s_job.state == RS_STATUS) && now - s_job.t_start_ms > s_job.timeout_ms) {
        if (s_job.state == RS_LOGIN) { slot_t *e = slot_find(s_job.pub, false, 0); if (e) e->t_noans_ms = s_job.t_start_ms; }
        lg_st = s_job.state; lg_to = s_job.timeout_ms;
        s_job.state = s_job.state == RS_LOGIN ? RS_F_NOANSWER : RS_F_TIMEOUT; s_job.seq++; failed = true;
    }
    UNLOCK();
    if (failed) ESP_LOGW(TAG, "no %s reply after %u ms", lg_st == RS_LOGIN ? "login" : "status", (unsigned)lg_to);
    if (failed) forget_pw();
}
extern "C" void repstat_on_response(const uint8_t *pub, uint8_t type, const uint8_t *data, int len) {
    if (!pub || !data || len <= 0) return;
    LOCK(); uint8_t st = s_job.state; bool ours = !memcmp(s_job.pub, pub, 6); UNLOCK();
    if (!ours) return;
    ESP_LOGI(TAG, "reply in state %u: %d bytes, first 4 = %08lX (want %08lX)", st, len, len >= 4 ? (unsigned long)rs_u32(data) : 0ul, (unsigned long)s_tag);
    uint32_t now = ms_now();
    if (st == RS_LOGIN) {
        uint8_t perms = 0, fw = 0;
        int r = rs_parse_login(data, len, &perms, &fw);
        if (r == RS_L_SHORT || r == RS_L_LONG) return;             // not a login answer (e.g. a late status reply): keep waiting
        if (r == RS_L_DENIED) { forget_pw(); job_set(RS_F_DENIED); return; }
        s_perms = perms;
        LOCK();
        slot_t *e = slot_find(pub, false, 0);
        s_unsure = e && rs_login_unsure(now, e->t_noans_ms);           // maybe the earlier login's answer, not this one's
        if (e) e->t_noans_ms = 0;                                      // that login has answered now (one answer per login)
        s_job.perms = perms; s_job.fw = fw; s_job.seq++;
        UNLOCK();
        s_send_status = true;                                      // saved + sent from repstat_tick, outside MeshCore's receive path
        return;
    }
    // not the answer to our status request: keep waiting. A login-sized reply (a repeated login answer) is never it,
    // even if its server time happens to equal our tag.
    if (st != RS_STATUS || len <= RS_LOGIN_MAX || !rs_tag_ok(data, len, s_tag)) return;
    rs_stats_t s;
    if (rs_parse_status(data, len, type, &s) != RS_P_OK) { job_set(RS_F_BADREPLY); return; }   // ours, but malformed
    LOCK();
    slot_t *e = slot_find(pub, true, now);
    if (e->e.have) { e->e.prev = e->e.cur; e->e.prev_t_ms = e->e.t_ms; e->e.have_prev = true; }
    e->e.cur = s; e->e.t_ms = now; e->e.have = true; e->t_use_ms = now;
    s_job.state = RS_DONE; s_job.seq++;
    UNLOCK();
}
