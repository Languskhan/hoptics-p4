// Hoptics Chasqui engine (see chasqui.h, chq_fmt.h). Runs on the UI task, so it needs no locks.
//
// In: every new channel message on the team channel is parsed; what isn't Chasqui stays ordinary chat.
// Out: hx_cmd_send_chan, so the mesh task's chat limits (1 s apart, 10 a minute) still apply; on top of that
// Chasqui keeps its own gaps (3 s between its messages, roll call 60 s, position 20 s). The team key lives in
// NVS ("hxchq"/"key") and in the channel table; it is never logged. Names in messages are claims made inside the
// team (anyone with the team code can send as any name), so the log shows them as given.
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <stdarg.h>
#include <math.h>
#include <sys/stat.h>
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "mbedtls/platform_util.h"
#include "node.h"
#include "area.h"
#include "hw.h"
#include "tones.h"
#include "chasqui.h"

#define TAG "CHASQUI"
#define GAP_MS 3000
#define ROLL_GAP_MS 60000
#define POS_GAP_MS 20000
#define MSG_BATCH 24
#define ALARM_GAP_MS 60000                                 // the same call for help sounds again a minute on, not with each repeat
#define MY_MARKS 16

static chq_state_t s;
static uint8_t s_key[16];
static chq_runner_t *s_r; static int s_nr;
static chq_mark_t s_m[CHQ_MARKS]; static int s_nm;
static chq_log_t *s_lg; static int s_lh, s_ln;
static uint32_t s_last_id, s_last_send_ms, s_last_roll_ms, s_last_pos_ms, s_last_beacon_ms;
static bool s_marks_dirty;
static char s_left[24];                                    // a team left since the restart (its channel is still there)
static hx_msg_t *s_mb;
// This console's own call for help: tried until it goes (tries 0), then again 30, 60 and 90 s on, until someone answers or
// the status changes. After it, the new status goes twice more: nobody confirms it, and a lost one leaves us red.
static bool s_help_on, s_help_ans; static int s_help_tries, s_ok_left; static uint32_t s_help_at, s_ok_at, s_ok_wait;
static char s_help_note[CHQ_NOTE];
// v2: the team's status button names and quick reports (this console sets them for the team), roles, the runners
// already told HEARD, and lines waiting for the 3 s gap (HEARD, and the team's settings after it)
static char s_lbl[CHQ_LABELS][CHQ_LABEL + 1];
static chq_quick_t s_q[CHQ_QUICKS]; static int s_nq;
static chq_quick_t s_qp[CHQ_QUICKS]; static uint8_t s_qp_total, s_qp_mask;   // a ^U list coming in (joined consoles)
typedef struct { char name[32]; uint8_t role; } chq_role_t;
static chq_role_t s_roles[CHQ_RUNNERS]; static int s_nroles;
static char s_greet[CHQ_RUNNERS][32]; static int s_ngreet;
#define OUTQ 32                                             // a whole team joining at once, and the team's settings
EXT_RAM_BSS_ATTR static char s_oq[OUTQ][150]; static int s_oqh, s_oqn;
static uint32_t s_last_auto_ms; static bool s_last_was_auto;   // queued lines go 10 s apart (6 of the 10 a minute), and a
#define AUTO_GAP_MS 10000                                   // tap needn't wait out their 3 s gap: NEED HELP goes first
static uint32_t s_last_cfg_ms, s_last_reroll_ms;
#define CFG_GAP_MS 600000                                   // the team's settings again for a newcomer: 10 minutes apart
#define REROLL_GAP_MS 30000
// the web dashboard's copy and queue (shared with the web server's task: s_wlock)
#define WJSON_CAP 40960
#define WQ 6
static SemaphoreHandle_t s_wlock;
static char *s_wjson, *s_wbuild; static size_t s_wlen; static uint32_t s_wver, s_wat;
static chq_wcmd_t s_wq[WQ]; static int s_wqh, s_wqn;
static char s_wmsg[96]; static uint32_t s_wmsg_n;

static uint32_t ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static uint32_t now_unix(void) { hx_status_t st; hx_get_status(&st); return st.clock_set ? st.clock : 0; }
static void bump(void) { s.ver++; }
static void say(char *err, size_t en, const char *m) { if (err && en) snprintf(err, en, "%s", m); }

// ---------------- log (memory, and a text file per day on SD) ----------------
static void log_add(uint8_t kind, const char *who, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void log_add(uint8_t kind, const char *who, const char *fmt, ...) {
    if (!s_lg) return;
    chq_log_t *e = &s_lg[s_lh]; s_lh = (s_lh + 1) % CHQ_LOG; if (s_ln < CHQ_LOG) s_ln++;
    e->t = now_unix(); e->kind = kind; chq_clean(who ? who : "", e->who, sizeof e->who);
    va_list ap; va_start(ap, fmt); vsnprintf(e->text, sizeof e->text, fmt, ap); va_end(ap);
    bump();
    if (!e->t || !hw_sd_ok()) return;                                    // the day file needs a date and a card
    mkdir("/sd/hoptics", 0755); mkdir("/sd/hoptics/chasqui", 0755);
    time_t t = e->t; struct tm g; gmtime_r(&t, &g);
    char path[48]; snprintf(path, sizeof path, "/sd/hoptics/chasqui/%04d%02d%02d.log", (g.tm_year + 1900) % 10000, (g.tm_mon + 1) % 100, g.tm_mday % 100);
    FILE *f = fopen(path, "a");
    if (f) { fprintf(f, "%02d:%02d:%02dZ\t%s\t%s\n", g.tm_hour, g.tm_min, g.tm_sec, e->who, e->text); fclose(f); }
}

// ---------------- storage ----------------
static void defaults(void) {
    memset(s_lbl, 0, sizeof s_lbl); memcpy(s_q, CHQ_QDEF, sizeof s_q); s_nq = CHQ_QUICKS;
    s_nroles = 0; s_ngreet = 0; s_oqn = 0; s_oqh = 0; s_last_cfg_ms = 0; s_last_reroll_ms = 0;
    s_qp_total = s_qp_mask = 0;
}
static bool quick_custom(void) { return s_nq != CHQ_QUICKS || memcmp(s_q, CHQ_QDEF, sizeof s_q); }
extern "C" bool chq_st_offered(int st) {
    return st >= 0 && st < ST_N && st != ST_HELP && (st < ST_S1 || chq_st_name(s_lbl, st) != CHQ_ST[st]);
}
static void my_st_check(void) { if (s.my_st != ST_HELP && !chq_st_offered(s.my_st)) s.my_st = ST_OK; }   // its button was taken away
static bool labels_named(void) { for (int i = 0; i < CHQ_LABELS; i++) if (s_lbl[i][0]) return true; return false; }
static void quick_str(char *o, size_t n) {                                // "KEY=text|KEY=text": as ^U carries them
    size_t k = 0; o[0] = 0;
    for (int i = 0; i < s_nq && k < n; i++) k += snprintf(o + k, n - k, "%s%s=%s", i ? "|" : "", s_q[i].key, s_q[i].text);
}
static void save_v2(void) {
    nvs_handle_t h; if (nvs_open("hxchq", NVS_READWRITE, &h) != ESP_OK) return;
    if (s.on) {
        char l[96], q[300]; chq_make_labels(l, sizeof l, s_lbl); quick_str(q, sizeof q);
        nvs_set_str(h, "lbl", l + 3); nvs_set_str(h, "qk", q);
        nvs_set_blob(h, "roles", s_roles, sizeof(chq_role_t) * s_nroles); nvs_set_blob(h, "greet", s_greet, 32 * s_ngreet);
    } else { nvs_erase_key(h, "lbl"); nvs_erase_key(h, "qk"); nvs_erase_key(h, "roles"); nvs_erase_key(h, "greet"); }
    nvs_commit(h); nvs_close(h);
}
static void load_v2(nvs_handle_t h) {
    char v[300], line[320]; size_t n = sizeof v; chq_msg_t m;
    if (nvs_get_str(h, "lbl", v, &n) == ESP_OK) { snprintf(line, sizeof line, "^L %s", v); if (chq_parse(line, &m) && m.type == CQ_LABELS) memcpy(s_lbl, m.labels, sizeof s_lbl); }
    n = sizeof v;
    if (nvs_get_str(h, "qk", v, &n) == ESP_OK && v[0]) {
        int t = 1; for (const char *p = v; *p; p++) t += *p == '|';
        snprintf(line, sizeof line, "^U 1/%d %s", t, v);
        if (t <= CHQ_QUICKS && chq_parse(line, &m) && m.type == CQ_QLIST && m.qn == t) { memcpy(s_q, m.quick, sizeof s_q); s_nq = t; }
    }
    size_t b = sizeof s_roles;
    if (nvs_get_blob(h, "roles", s_roles, &b) == ESP_OK && b % sizeof(chq_role_t) == 0) {
        int c = (int)(b / sizeof(chq_role_t)), o = 0;
        for (int i = 0; i < c; i++) { chq_role_t r = s_roles[i]; r.name[31] = 0; if (r.name[0] && r.role > CHR_NONE && r.role < CHR_N) s_roles[o++] = r; }
        s_nroles = o;
    }
    b = sizeof s_greet;
    if (nvs_get_blob(h, "greet", s_greet, &b) == ESP_OK && b % 32 == 0) { s_ngreet = (int)(b / 32); for (int i = 0; i < s_ngreet; i++) s_greet[i][31] = 0; }
}
static void save_team(void) {
    nvs_handle_t h; if (nvs_open("hxchq", NVS_READWRITE, &h) != ESP_OK) return;
    if (s.on) { nvs_set_str(h, "team", s.team); nvs_set_blob(h, "key", s_key, 16); }
    else { nvs_erase_key(h, "team"); nvs_erase_key(h, "key"); nvs_erase_key(h, "marks"); }
    nvs_set_u8(h, "bcn", s.beacon_min); nvs_set_u8(h, "st", s.my_st); nvs_set_u8(h, "own", s.own ? 1 : 0);
    nvs_commit(h); nvs_close(h);
}
static void save_marks(void) {
    nvs_handle_t h; if (nvs_open("hxchq", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "marks", s_m, sizeof(chq_mark_t) * s_nm); nvs_commit(h); nvs_close(h);
    s_marks_dirty = false;
}
static void load(void) {
    nvs_handle_t h; if (nvs_open("hxchq", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof s.team, k = 16;
    if (nvs_get_str(h, "team", s.team, &n) == ESP_OK && nvs_get_blob(h, "key", s_key, &k) == ESP_OK && k == 16 && s.team[0]) s.on = true;
    uint8_t v;
    if (nvs_get_u8(h, "bcn", &v) == ESP_OK && (v == 0 || v == 5 || v == 10 || v == 15)) s.beacon_min = v;
    if (nvs_get_u8(h, "st", &v) == ESP_OK && v < ST_N) s.my_st = v;
    s.own = nvs_get_u8(h, "own", &v) != ESP_OK || v != 0;               // teams from before 0.5.2: this console made them
    size_t mb = sizeof s_m;
    if (s.on && nvs_get_blob(h, "marks", s_m, &mb) == ESP_OK && mb % sizeof(chq_mark_t) == 0) {
        int c = (int)(mb / sizeof(chq_mark_t)), o = 0;
        for (int i = 0; i < c; i++) {                                       // keep only well-formed ones
            chq_mark_t m = s_m[i]; m.owner[31] = 0; m.id[3] = 0; m.label[24] = 0;
            if (chq_id_ok(m.id) && m.kind < MK_N && m.lat >= -90 && m.lat <= 90 && m.lon >= -180 && m.lon <= 180) s_m[o++] = m;
        }
        s_nm = o;
    }
    if (s.on) load_v2(h);
    my_st_check();
    if (s.on && s.my_st == ST_HELP) { s_help_on = true; s_help_tries = 1; s_help_at = ms(); }   // restarted during the call: it goes on
    nvs_close(h);
}

// ---------------- roster / markers ----------------
static chq_runner_t *runner(const char *name, bool make) {
    for (int i = 0; i < s_nr; i++) if (!strcmp(s_r[i].name, name)) return &s_r[i];
    if (!make || !name[0]) return NULL;
    int k = s_nr < CHQ_RUNNERS ? s_nr++ : -1;
    if (k < 0) {                                                         // full: replace the longest-silent non-HELP runner
        uint32_t old = UINT32_MAX;
        for (int i = 0; i < s_nr; i++) if (!s_r[i].help && !s_r[i].me && s_r[i].t_seen < old) { old = s_r[i].t_seen; k = i; }
        if (k < 0) return NULL;
    }
    memset(&s_r[k], 0, sizeof s_r[k]); strlcpy(s_r[k].name, name, sizeof s_r[k].name);
    for (int i = 0; i < s_nroles; i++) if (!strcmp(s_roles[i].name, name)) s_r[k].role = s_roles[i].role;
    return &s_r[k];
}
static chq_runner_t *me(void) {
    hx_status_t st; hx_get_status(&st);
    chq_runner_t *r = runner(st.name[0] ? st.name : "This console", true);
    if (r) r->me = true;
    return r;
}
static void mark_put(const char *owner, const char *id, int kind, double la, double lo, const char *label, bool mine) {
    int k = -1;
    for (int i = 0; i < s_nm; i++) if (!strcmp(s_m[i].owner, owner) && !strcmp(s_m[i].id, id)) k = i;
    if (k < 0) {
        if (s_nm < CHQ_MARKS) k = s_nm++;
        else {                                                           // full: the oldest of whoever has the most goes, so one
            uint32_t old = UINT32_MAX; int most = 0;                     // busy runner can't push out the others'. Never our own:
            for (int i = 0; i < s_nm; i++) {                             // the team would keep it with nobody to remove it
                int c = 0; for (int j = 0; j < s_nm; j++) c += !strcmp(s_m[i].owner, s_m[j].owner);
                if (!s_m[i].mine && (c > most || (c == most && s_m[i].t < old))) { most = c; old = s_m[i].t; k = i; }
            }
            if (k < 0) return;
        }
    }
    chq_mark_t *m = &s_m[k]; memset(m, 0, sizeof *m);
    strlcpy(m->owner, owner, sizeof m->owner); strlcpy(m->id, id, sizeof m->id); strlcpy(m->label, label ? label : "", sizeof m->label);
    m->kind = (uint8_t)kind; m->lat = la; m->lon = lo; m->t = now_unix(); m->mine = mine;
    s_marks_dirty = true; bump();
}
static void mark_del(const char *owner, const char *id) {
    for (int i = 0; i < s_nm; i++) if (!strcmp(s_m[i].owner, owner) && !strcmp(s_m[i].id, id)) {
        memmove(&s_m[i], &s_m[i + 1], sizeof(chq_mark_t) * (s_nm - i - 1)); s_nm--; s_marks_dirty = true; bump(); return;
    }
}

// ---------------- the queue (lines that wait for the gap) ----------------
static void oq_push(const char *line) {
    if (s_oqn == OUTQ) { s_oqh = (s_oqh + 1) % OUTQ; s_oqn--; }          // full: the oldest goes
    strlcpy(s_oq[(s_oqh + s_oqn) % OUTQ], line, sizeof s_oq[0]); s_oqn++;
}
static void send_cfg(void) {                                              // the team's names and quick reports, to the queue
    char b[150];
    if (labels_named()) { chq_make_labels(b, sizeof b, s_lbl); oq_push(b); }
    if (quick_custom()) for (int part = 0; part < 4 && chq_make_qlist(b, sizeof b, s_q, s_nq, part); part++) oq_push(b);
    s_last_cfg_ms = ms() | 1;
}
// a runner heard for the first time on this team: "the command post hears you", and the team's settings, which they
// may have missed (10 minutes apart at most, so a crowd joining at once doesn't fill the channel)
static void greet(const char *who) {
    for (int i = 0; i < s_ngreet; i++) if (!strcmp(s_greet[i], who)) return;
    if (s_ngreet < CHQ_RUNNERS) strlcpy(s_greet[s_ngreet++], who, 32);
    else { memmove(s_greet[0], s_greet[1], 32 * (CHQ_RUNNERS - 1)); strlcpy(s_greet[CHQ_RUNNERS - 1], who, 32); }
    char b[64]; chq_make_know(b, sizeof b, KW_HEARD, who); oq_push(b);
    if (s.own && (labels_named() || quick_custom()) && (!s_last_cfg_ms || ms() - s_last_cfg_ms >= CFG_GAP_MS)) send_cfg();
    save_v2();
}

// ---------------- incoming ----------------
static void apply(const char *who, const hx_msg_t *msg, const chq_msg_t *m) {
    chq_runner_t *r = runner(who, true);
    if (!r) return;
    const bool was_help = r->help;
    uint32_t t = msg->t ? msg->t : now_unix();
    r->t_seen = t; r->hops = msg->hops; r->snr = msg->snr;
    if (m->has_pos && m->type != CQ_MARK) { r->has_pos = true; r->lat = m->lat; r->lon = m->lon; r->t_pos = t; }
    char ll[32] = ""; if (m->has_pos) chq_ll(ll, sizeof ll, m->lat, m->lon);
    switch (m->type) {
    case CQ_POS: r->st = m->st; r->help = m->st == ST_HELP; log_add(LG_POS, who, "Position %s, %s", ll, chq_st_label(m->st)); break;
    case CQ_STAT:
        r->st = m->st; r->help = m->st == ST_HELP; strlcpy(r->note, m->note, sizeof r->note);
        log_add(LG_STAT, who, "Status %s%s%s", chq_st_label(m->st), m->note[0] ? ": " : "", m->note); break;
    case CQ_HELP:
        if (!was_help) { r->acked = false; r->by[0] = 0; }               // a new call; a repeat of one answered stays answered
        r->st = ST_HELP; r->help = true;
        if (!was_help || m->note[0]) strlcpy(r->note, m->note, sizeof r->note);   // a repeat without the words: what happened stays
        log_add(LG_HELP, who, "NEEDS HELP%s%s%s%s", ll[0] ? " at " : " (no position)", ll, m->note[0] ? ": " : "", m->note);
        break;
    case CQ_ROLL:                                                        // another command post (a console, Hoptics Scope): its roll call
        r->post = true;                                                  // is the one runners answer now, and ours go on from it
        if (m->seq != s.roll_seq) { s.roll_seq = m->seq; s.roll_t = t; } // "again (names)" keeps the number, so nothing resets
        log_add(LG_ROLL, who, m->names[0] ? "Roll call #%u again (%s)" : "Roll call #%u%s", m->seq, m->names); break;
    case CQ_ANS:
        r->st = m->st; r->help = m->st == ST_HELP; r->ans_seq = m->seq;
        log_add(LG_ANS, who, "Answered roll call #%u: %s", m->seq, chq_st_label(m->st)); break;
    case CQ_MARK: mark_put(who, m->id, m->kind, m->lat, m->lon, m->note, false); log_add(LG_MARK, who, "Marker %s %s%s%s", CHQ_MK[m->kind], ll, m->note[0] ? " " : "", m->note); break;
    case CQ_UNMARK: mark_del(who, m->id); log_add(LG_MARK, who, "Removed a marker"); break;
    case CQ_REPORT: log_add(LG_REPORT, who, "%s report: %s", CHQ_RP[m->kind], m->note); break;
    case CQ_QUICK: {                                                      // v2: a quick report, a pin where it was sent from
        const char *t = m->note[0] ? m->note : m->key;
        strlcpy(r->note, t, sizeof r->note);
        if (m->has_pos) {
            static const char A[] = "0123456789abcdefghijklmnopqrstuvwxyz"; uint32_t hs = 2166136261u;
            for (const char *p = m->key; *p; p++) hs = (hs ^ (uint8_t)*p) * 16777619u;
            char id[4] = {'q', A[hs % 36], A[(hs / 36) % 36], 0};
            int kind = !strcmp(m->key, "WATER") ? MK_WATER : !strcmp(m->key, "MED") ? MK_MED : !strcmp(m->key, "HAZ") ? MK_HAZ
                     : !strcmp(m->key, "CP") ? MK_CP : !strcmp(m->key, "RALLY") ? MK_RALLY : MK_NOTE;
            mark_put(who, id, kind, m->lat, m->lon, t, false);
        }
        log_add(LG_REPORT, who, "%s%s%s", t, ll[0] ? " at " : "", ll);
        if (!strcmp(m->key, "MED")) tone_event(TE_ALERT);
        break;
    }
    case CQ_KNOW:
        if (s_help_on && m->kind != KW_HEARD) { chq_runner_t *w = me(); if (w && !strcmp(w->name, m->names)) s_help_ans = true; }   // our call is answered
        if (m->kind == KW_ENRT) {
            chq_runner_t *v = runner(m->names, false);
            if (v) strlcpy(v->by, who, sizeof v->by);
            log_add(LG_HELP, who, "On the way to %s", m->names);
        } else if (m->kind == KW_ACK) log_add(LG_HELP, who, "Has %s's call for help", m->names);
        break;                                                            // HEARD from another console: nothing to do
    case CQ_LABELS:                                                       // only the team's creator sets these two (Scope does the same)
        if (s.own) { log_add(LG_TEAM, who, "Sent status button names: ignored (this console sets them)"); break; }
        if (!memcmp(s_lbl, m->labels, sizeof s_lbl)) break;               // the same names again (after each roll call): nothing to save
        memcpy(s_lbl, m->labels, sizeof s_lbl); my_st_check();
        save_team(); save_v2(); log_add(LG_TEAM, who, "Status button names from the command post"); break;
    case CQ_QLIST: {
        if (s.own) { if (m->qfirst == 1) log_add(LG_TEAM, who, "Sent quick reports: ignored (this console sets them)"); break; }
        if (m->qfirst == 1) { s_qp_total = m->qtotal; s_qp_mask = 0; }    // in parts: taken once every part is in
        if (!s_qp_total || m->qtotal != s_qp_total) break;
        for (int i = 0; i < m->qn; i++) { int k = m->qfirst - 1 + i; if (k < CHQ_QUICKS) { s_qp[k] = m->quick[i]; s_qp_mask |= (uint8_t)(1u << k); } }
        if (s_qp_mask != (uint8_t)((1u << s_qp_total) - 1)) break;
        s_qp_mask = 0;
        if (s_nq == s_qp_total && !memcmp(s_q, s_qp, sizeof(chq_quick_t) * s_nq)) break;   // the same list again
        memset(s_q, 0, sizeof s_q); memcpy(s_q, s_qp, sizeof(chq_quick_t) * s_qp_total); s_nq = s_qp_total;
        save_v2(); log_add(LG_TEAM, who, "Quick reports from the command post"); break;
    }
    }
    if (!r->help) { r->acked = false; r->by[0] = 0; }
    // whichever line brings it: the call itself can be lost, and a position or an answer that says HELP be the first heard
    else if (!was_help || (m->type == CQ_HELP && (!r->alarm_ms || ms() - r->alarm_ms >= ALARM_GAP_MS))) {
        s.help_n++; r->alarm_ms = ms() | 1; tone_event(TE_ALERT);
    }
    if (!r->me && !r->post && (m->type <= CQ_REPORT || m->type == CQ_QUICK)) greet(who);
    bump();
}
static void find_chan(void) {
    static char names[HX_UI_CHANNELS][HX_NAME_MAX];
    int n = hx_get_channels(names, HX_UI_CHANNELS), c = -1;
    for (int i = 0; i < n; i++) if (!strcmp(names[i], s.team)) c = i;
    if (c != s.chan) { s.chan = c; bump(); }
}
static void poll_msgs(void) {
    static uint32_t ver;
    uint32_t v = hx_msgs_version();
    if (v == ver || !s_mb) return;
    ver = v;
    int n;
    do {
        n = hx_get_messages(s_mb, MSG_BATCH, s_last_id);
        for (int i = 0; i < n; i++) {
            const hx_msg_t *g = &s_mb[i];
            if (g->id > s_last_id) s_last_id = g->id;
            if (!s.on || s.chan < 0 || g->outgoing || g->kind != HX_MSG_CHAN || g->chan != s.chan || !g->from[0]) continue;
            chq_msg_t m; if (chq_parse(g->text, &m)) apply(g->from, g, &m);
        }
    } while (n == MSG_BATCH);
}

// ---------------- outgoing ----------------
static bool can_send(char *err, size_t en, bool urgent = false) {          // urgent (help): our own 3 s gap doesn't hold it
    if (!s.on) { say(err, en, "Join or create a team first"); return false; }
    if (s.chan < 0) { say(err, en, "The team channel is still being set up: try again in a moment"); return false; }
    uint32_t w = hx_chat_wait_ms(), g = ms() - s_last_send_ms;
    if (!urgent && s_last_send_ms && !s_last_was_auto && g < GAP_MS && GAP_MS - g > w) w = GAP_MS - g;
    if (w) { char b[48]; snprintf(b, sizeof b, "Slow down: %lu s", (unsigned long)((w + 999) / 1000)); say(err, en, b); return false; }
    return true;
}
static bool send(const char *text, char *err, size_t en) {
    if (!hx_cmd_send_chan(s.chan, text)) { say(err, en, "Radio busy: try again"); return false; }
    s_last_send_ms = ms(); s_last_was_auto = false; return true;
}
static bool my_pos(double *la, double *lo) { return area_my_pos(la, lo, NULL); }

extern "C" bool chq_send_pos(char *err, size_t en) {
    double la, lo;
    if (!my_pos(&la, &lo)) { say(err, en, "No position yet (GPS)"); return false; }
    if (s_last_pos_ms && ms() - s_last_pos_ms < POS_GAP_MS) { say(err, en, "Position sent a moment ago"); return false; }
    if (!can_send(err, en)) return false;
    char b[96]; chq_make_pos(b, sizeof b, la, lo, s.my_st);
    if (!send(b, err, en)) return false;
    s_last_pos_ms = s_last_beacon_ms = ms();
    chq_runner_t *r = me(); if (r) { r->has_pos = true; r->lat = la; r->lon = lo; r->t_pos = r->t_seen = now_unix(); r->st = s.my_st; }
    log_add(LG_POS, "You", "Shared position"); return true;
}
extern "C" bool chq_set_status(int st, const char *note, char *err, size_t en) {
    if (st != ST_HELP && !chq_st_offered(st)) { say(err, en, "Not a status"); return false; }
    if (!can_send(err, en)) return false;
    char b[96]; chq_make_stat(b, sizeof b, st, note);
    if (!send(b, err, en)) return false;
    if (s.my_st == ST_HELP) s_ok_left = 2;
    s_ok_at = ms(); s_ok_wait = 15000 + esp_random() % 10000; s_help_on = false;
    s.my_st = (uint8_t)st; save_team();
    chq_runner_t *r = me(); if (r) { r->st = (uint8_t)st; r->help = st == ST_HELP; r->t_seen = now_unix(); }
    log_add(LG_STAT, "You", "Status %s", chq_st_label(st)); return true;
}
static bool help_out(char *err, size_t en) {
    if (!can_send(err, en, true)) return false;
    double la = 0, lo = 0; bool has = my_pos(&la, &lo);
    char b[120]; chq_make_help(b, sizeof b, has, la, lo, s_help_note);
    return send(b, err, en);
}
extern "C" bool chq_help(const char *note, char *err, size_t en) {
    if (!s.on) return can_send(err, en);
    if (s_help_on && s_help_tries && !can_send(err, en)) return false;   // the same again at once: the call that went out stands
    chq_clean(note ? note : "", s_help_note, sizeof s_help_note);
    bool ok = help_out(NULL, 0);
    s_help_on = true; s_help_ans = false; s_help_tries = ok; s_help_at = ms(); s_ok_left = 0;
    s.my_st = ST_HELP; save_team();
    chq_runner_t *r = me(); if (r) { r->st = ST_HELP; r->help = true; r->t_seen = now_unix(); }
    bump();
    if (!ok) { say(err, en, "NEED HELP goes out as soon as the radio can"); return false; }   // chq_tick keeps at it
    log_add(LG_HELP, "You", "Sent NEED HELP"); return true;
}
static void help_tick(void) {
    if (s.chan < 0) return;
    if (s_help_on && s.my_st == ST_HELP && !s_help_ans && s_help_tries < 4 && ms() - s_help_at >= 30000u * (uint32_t)s_help_tries && help_out(NULL, 0)) {
        if (!s_help_tries++) { s_help_at = ms(); log_add(LG_HELP, "You", "Sent NEED HELP"); }
    }
    if (s_ok_left && s.my_st != ST_HELP && ms() - s_ok_at >= s_ok_wait && can_send(NULL, 0)) {
        char b[96]; chq_make_stat(b, sizeof b, s.my_st, "");
        if (send(b, NULL, 0)) { s_ok_left--; s_ok_at = ms(); s_ok_wait = 35000 + esp_random() % 20000; }
    }
}
extern "C" bool chq_roll(char *err, size_t en) {
    if (s_last_roll_ms && ms() - s_last_roll_ms < ROLL_GAP_MS) { say(err, en, "One roll call a minute"); return false; }
    if (!can_send(err, en)) return false;
    uint16_t seq = (uint16_t)(s.roll_seq % 999 + 1);
    char b[24]; chq_make_roll(b, sizeof b, seq);
    if (!send(b, err, en)) return false;
    s.roll_seq = seq; s.roll_t = now_unix(); s_last_roll_ms = ms();
    if (s.own && labels_named()) { char l[120]; chq_make_labels(l, sizeof l, s_lbl); oq_push(l); }   // the names follow, 3 s later
    log_add(LG_ROLL, "You", "Roll call #%u", seq); return true;
}
extern "C" bool chq_mark(int kind, double la, double lo, const char *label, char *err, size_t en) {
    if (kind < 0 || kind >= MK_N || !(la >= -90 && la <= 90 && lo >= -180 && lo <= 180)) { say(err, en, "Bad marker"); return false; }
    int own = 0; for (int i = 0; i < s_nm; i++) own += s_m[i].mine;
    if (own >= MY_MARKS) { say(err, en, "Remove one of your markers first (16 at most)"); return false; }
    if (!can_send(err, en)) return false;
    char id[4]; static const char A[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    for (int tries = 0;; tries++) {                                       // a fresh id among our own markers
        uint32_t r = esp_random(); for (int i = 0; i < 3; i++) { id[i] = A[r % 36]; r /= 36; } id[3] = 0;
        if (id[0] == 'q') id[0] = 'm';                                    // q: the quick reports' own
        bool used = false; for (int i = 0; i < s_nm; i++) if (s_m[i].mine && !strcmp(s_m[i].id, id)) used = true;
        if (!used || tries > 20) break;
    }
    char b[120]; chq_make_mark(b, sizeof b, id, kind, la, lo, label);
    if (!send(b, err, en)) return false;
    hx_status_t st; hx_get_status(&st);
    char lab[25]; chq_clean(label ? label : "", lab, sizeof lab);
    mark_put(st.name, id, kind, la, lo, lab, true);
    log_add(LG_MARK, "You", "Marker %s%s%s", CHQ_MK[kind], lab[0] ? " " : "", lab); return true;
}
extern "C" bool chq_unmark(const char *id, char *err, size_t en) {
    int k = -1; for (int i = 0; i < s_nm; i++) if (s_m[i].mine && !strcmp(s_m[i].id, id)) k = i;
    if (k < 0) { say(err, en, "Only markers you placed can be removed"); return false; }
    if (!can_send(err, en)) return false;
    char b[24]; chq_make_unmark(b, sizeof b, id);
    if (!send(b, err, en)) return false;
    mark_del(s_m[k].owner, id); log_add(LG_MARK, "You", "Removed a marker"); return true;
}
extern "C" bool chq_report(int kind, const char *text, char *err, size_t en) {
    if (kind < 0 || kind >= RP_N || !text || !text[0]) { say(err, en, "Type the report first"); return false; }
    if (!can_send(err, en)) return false;
    char b[140]; chq_make_report(b, sizeof b, kind, text);
    if (!send(b, err, en)) return false;
    log_add(LG_REPORT, "You", "%s report sent", CHQ_RP[kind]); return true;
}
extern "C" void chq_set_beacon(uint8_t m) { if (m == 0 || m == 5 || m == 10 || m == 15) { s.beacon_min = m; save_team(); s_last_beacon_ms = ms(); bump(); } }

// ---------------- v2 ----------------
extern "C" const char *chq_st_label(int st) { return chq_st_name(s_lbl, st); }
extern "C" bool chq_ack(const char *name, char *err, size_t en) {
    chq_runner_t *r = name ? runner(name, false) : NULL;
    if (!r || !r->help) { say(err, en, "They aren't calling for help"); return false; }
    if (!can_send(err, en, true)) return false;
    char b[64]; chq_make_know(b, sizeof b, KW_ACK, r->name);
    if (!send(b, err, en)) return false;
    r->acked = true; log_add(LG_HELP, "You", "Answered %s's call for help", r->name); bump(); return true;
}
extern "C" int chq_missing(void) {
    int n = 0; if (!s.roll_seq) return 0;
    for (int i = 0; i < s_nr; i++) if (!s_r[i].me && !s_r[i].post && s_r[i].ans_seq != s.roll_seq) n++;
    return n;
}
extern "C" bool chq_reroll(char *err, size_t en) {
    if (!s.roll_seq) { say(err, en, "Call a roll call first"); return false; }
    if (s_last_reroll_ms && ms() - s_last_reroll_ms < REROLL_GAP_MS) { say(err, en, "Asked again a moment ago"); return false; }
    const char *names[CHQ_RUNNERS]; int n = 0;
    for (int i = 0; i < s_nr; i++) if (!s_r[i].me && !s_r[i].post && s_r[i].ans_seq != s.roll_seq) names[n++] = s_r[i].name;
    if (!n) { say(err, en, "Everyone has answered"); return false; }
    if (!can_send(err, en)) return false;
    char b[150]; int done = 0; chq_make_reroll(b, sizeof b, s.roll_seq, names, n, &done);
    if (!done) { say(err, en, "Their names can't be asked by name: call a new roll call"); return false; }
    if (!send(b, err, en)) return false;
    s_last_reroll_ms = ms(); log_add(LG_ROLL, "You", "Roll call #%u again for %d not answered", s.roll_seq, done); return true;
}
extern "C" void chq_labels(char out[CHQ_LABELS][CHQ_LABEL + 1]) { memcpy(out, s_lbl, sizeof s_lbl); }
extern "C" bool chq_set_labels(const char in[CHQ_LABELS][CHQ_LABEL + 1], char *err, size_t en) {
    if (!s.on) { say(err, en, "Join or create a team first"); return false; }
    if (!s.own) { say(err, en, "The command post that created the team sets these"); return false; }
    char nl[CHQ_LABELS][CHQ_LABEL + 1], b[120]; chq_msg_t m;
    for (int i = 0; i < CHQ_LABELS; i++) {                                // spaces either side go; the rest must be ^L's
        const char *p = in[i]; while (*p == ' ') p++;
        strlcpy(nl[i], p, sizeof nl[i]); for (size_t l = strlen(nl[i]); l && nl[i][l - 1] == ' ';) nl[i][--l] = 0;
    }
    chq_make_labels(b, sizeof b, nl);
    if (!chq_parse(b, &m) || m.type != CQ_LABELS) { say(err, en, "Names: up to 10 letters, numbers or spaces, no |"); return false; }
    memcpy(s_lbl, m.labels, sizeof s_lbl); my_st_check(); save_team(); save_v2(); oq_push(b);
    log_add(LG_TEAM, "You", "Status names sent to the team"); bump(); return true;
}
extern "C" int chq_quicks(chq_quick_t out[CHQ_QUICKS]) { memcpy(out, s_q, sizeof s_q); return s_nq; }
extern "C" bool chq_set_quicks(const chq_quick_t *in, int n, char *err, size_t en) {
    if (!s.on) { say(err, en, "Join or create a team first"); return false; }
    if (!s.own) { say(err, en, "The command post that created the team sets these"); return false; }
    if (n < 1 || n > CHQ_QUICKS) { say(err, en, "One to eight quick reports"); return false; }
    for (int i = 0; i < n; i++) {
        if (!chq_key_ok(in[i].key)) { say(err, en, "Each report's word: 1 to 8 capital letters or numbers"); return false; }
        if (!chq_qtext_ok(in[i].text)) { say(err, en, "Each report's text: 1 to 18 letters, no | or ="); return false; }
        for (int j = 0; j < i; j++) if (!strcmp(in[i].key, in[j].key)) { say(err, en, "Two reports have the same word"); return false; }
    }
    memset(s_q, 0, sizeof s_q); memcpy(s_q, in, sizeof(chq_quick_t) * n); s_nq = n; save_v2();
    char b[150]; for (int part = 0; part < 4 && chq_make_qlist(b, sizeof b, s_q, s_nq, part); part++) oq_push(b);
    log_add(LG_TEAM, "You", "Quick reports sent to the team"); bump(); return true;
}
extern "C" const char *chq_role_name(uint8_t r) { static const char *N[CHR_N] = {"", "Lead", "Medic", "Sweep", "Driver"}; return r < CHR_N ? N[r] : ""; }
extern "C" void chq_set_role(const char *name, uint8_t role) {
    if (!name || !name[0] || role >= CHR_N) return;
    int k = -1; for (int i = 0; i < s_nroles; i++) if (!strcmp(s_roles[i].name, name)) k = i;
    if (role == CHR_NONE) { if (k >= 0) { memmove(&s_roles[k], &s_roles[k + 1], sizeof(chq_role_t) * (s_nroles - k - 1)); s_nroles--; } }
    else {
        if (k < 0) { if (s_nroles >= CHQ_RUNNERS) { memmove(&s_roles[0], &s_roles[1], sizeof(chq_role_t) * (CHQ_RUNNERS - 1)); s_nroles--; } k = s_nroles++; }
        strlcpy(s_roles[k].name, name, sizeof s_roles[k].name); s_roles[k].role = role;
    }
    chq_runner_t *r = runner(name, false); if (r) r->role = role;
    save_v2(); bump();
}

// ---------------- the web dashboard ----------------
typedef struct { char *b; size_t n, o; } wj_t;
static void wp(wj_t *j, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void wp(wj_t *j, const char *fmt, ...) {
    if (j->o + 1 >= j->n) return;
    va_list a; va_start(a, fmt); int k = vsnprintf(j->b + j->o, j->n - j->o, fmt, a); va_end(a);
    if (k > 0) j->o += (size_t)k < j->n - j->o ? (size_t)k : j->n - j->o - 1;
}
static void ws(wj_t *j, const char *t) {                                  // a JSON string: whole UTF-8 only, escaped
    char c[160]; chq_clean(t ? t : "", c, sizeof c);
    wp(j, "\"");
    for (const unsigned char *p = (const unsigned char *)c; *p; p++) {
        if (*p == '"' || *p == '\\') wp(j, "\\%c", *p);
        else if (*p < 0x20 || *p == '<' || *p == '>' || *p == '&') wp(j, "\\u%04x", *p);   // never markup, even by mistake
        else wp(j, "%c", *p);
    }
    wp(j, "\"");
}
static inline double fin(double x) { return isfinite(x) ? x : 0; }
static void web_build(void) {
    if (!s_wbuild || !s_wlock) return;
    wj_t j = {s_wbuild, WJSON_CAP, 0}; s_wbuild[0] = 0;
    wp(&j, "{\"on\":%s,\"team\":", s.on ? "true" : "false"); ws(&j, s.on ? s.team : "");
    wp(&j, ",\"chan\":%s,\"now\":%lu,\"my\":%u,\"beacon\":%u,\"help_n\":%lu,\"msg_n\":%lu,\"msg\":", s.chan >= 0 ? "true" : "false",
       (unsigned long)now_unix(), s.my_st, s.beacon_min, (unsigned long)s.help_n, (unsigned long)s_wmsg_n);
    ws(&j, s_wmsg);
    double la, lo; bool mp = my_pos(&la, &lo);
    if (mp) wp(&j, ",\"pos\":[%.5f,%.5f]", fin(la), fin(lo)); else wp(&j, ",\"pos\":null");
    wp(&j, ",\"labels\":["); for (int i = 0; i < CHQ_LABELS; i++) { wp(&j, i ? "," : ""); ws(&j, s_lbl[i]); }
    wp(&j, "],\"st\":["); for (int i = 0; i < ST_N; i++) { wp(&j, i ? "," : ""); ws(&j, chq_st_label(i)); }
    wp(&j, "],\"quick\":["); for (int i = 0; i < s_nq; i++) { wp(&j, i ? ",[" : "["); ws(&j, s_q[i].key); wp(&j, ","); ws(&j, s_q[i].text); wp(&j, "]"); }
    int answered = 0, team = 0;
    for (int i = 0; i < s_nr; i++) if (!s_r[i].me) { team++; if (s.roll_seq && s_r[i].ans_seq == s.roll_seq) answered++; }
    wp(&j, "],\"roll\":{\"seq\":%u,\"t\":%lu,\"answered\":%d,\"total\":%d},\"runners\":[", s.roll_seq, (unsigned long)s.roll_t, answered, team);
    static chq_runner_t rr[CHQ_RUNNERS]; int n = chq_runners(rr, CHQ_RUNNERS);
    for (int i = 0; i < n; i++) {
        const chq_runner_t *u = &rr[i];
        wp(&j, i ? ",{\"n\":" : "{\"n\":"); ws(&j, u->name);
        wp(&j, ",\"st\":%u,\"help\":%s,\"me\":%s,\"ts\":%lu,\"tp\":%lu,\"hops\":%u,\"role\":%u,\"acked\":%s,\"ans\":%s,\"note\":",
           u->st < ST_N ? u->st : 0, u->help ? "true" : "false", u->me ? "true" : "false", (unsigned long)u->t_seen, (unsigned long)u->t_pos, u->hops,
           u->role < CHR_N ? u->role : 0, u->acked ? "true" : "false", s.roll_seq && u->ans_seq == s.roll_seq ? "true" : "false");
        ws(&j, u->note); wp(&j, ",\"by\":"); ws(&j, u->by);
        if (u->has_pos) wp(&j, ",\"pos\":[%.5f,%.5f]}", fin(u->lat), fin(u->lon)); else wp(&j, ",\"pos\":null}");
    }
    wp(&j, "],\"marks\":[");
    for (int i = 0; i < s_nm; i++) {
        const chq_mark_t *m = &s_m[i];
        wp(&j, i ? ",{\"o\":" : "{\"o\":"); ws(&j, m->owner); wp(&j, ",\"id\":"); ws(&j, m->id); wp(&j, ",\"l\":"); ws(&j, m->label);
        wp(&j, ",\"k\":%u,\"mine\":%s,\"pos\":[%.5f,%.5f]}", m->kind < MK_N ? m->kind : MK_NOTE, m->mine ? "true" : "false", fin(m->lat), fin(m->lon));
    }
    wp(&j, "],\"log\":[");
    for (int i = 0; i < s_ln && i < 60; i++) {
        const chq_log_t *e = &s_lg[(s_lh - 1 - i + CHQ_LOG) % CHQ_LOG];
        wp(&j, i ? ",{\"t\":%lu,\"k\":%u,\"w\":" : "{\"t\":%lu,\"k\":%u,\"w\":", (unsigned long)e->t, e->kind); ws(&j, e->who); wp(&j, ",\"x\":"); ws(&j, e->text); wp(&j, "}");
    }
    wp(&j, "]}");
    if (j.o + 2 >= WJSON_CAP) return;                                    // cut short: keep the last whole copy
    xSemaphoreTake(s_wlock, portMAX_DELAY);
    char *t = s_wjson; s_wjson = s_wbuild; s_wbuild = t; s_wlen = j.o;
    xSemaphoreGive(s_wlock);
}
extern "C" size_t chq_web_json(char *out, size_t cap) {
    if (!s_wlock) return 0;
    xSemaphoreTake(s_wlock, portMAX_DELAY);
    size_t n = s_wjson && s_wlen && s_wlen < cap ? s_wlen : 0;
    if (n) { memcpy(out, s_wjson, n); out[n] = 0; }
    xSemaphoreGive(s_wlock);
    return n;
}
extern "C" bool chq_web_post(const chq_wcmd_t *c) {
    if (!s_wlock || !c) return false;
    xSemaphoreTake(s_wlock, portMAX_DELAY);
    bool ok = s_wqn < WQ;
    if (ok) { chq_wcmd_t *d = &s_wq[(s_wqh + s_wqn) % WQ]; *d = *c; d->a[sizeof d->a - 1] = 0; d->s[sizeof d->s - 1] = 0; s_wqn++; }
    xSemaphoreGive(s_wlock);
    return ok;
}
static void web_result(bool ok, const char *okt, const char *err) {
    snprintf(s_wmsg, sizeof s_wmsg, "%s", ok ? okt : (err && err[0] ? err : "Couldn't do that")); s_wmsg_n++; bump();
}
static void web_run(void) {                                               // one queued action per tick
    chq_wcmd_t c; bool have = false;
    xSemaphoreTake(s_wlock, portMAX_DELAY);
    if (s_wqn) { c = s_wq[s_wqh]; s_wqh = (s_wqh + 1) % WQ; s_wqn--; have = true; }
    xSemaphoreGive(s_wlock);
    if (!have) return;
    char err[96] = "", line[360]; chq_msg_t m; bool ok = false;
    switch (c.op) {
    case CW_STATUS: ok = c.n >= 0 && c.n < ST_N && c.n != ST_HELP && chq_set_status(c.n, NULL, err, sizeof err); web_result(ok, "Status sent", err); break;
    case CW_HELP: ok = chq_help(c.s, err, sizeof err); web_result(ok, "NEED HELP sent to the team", err); break;
    case CW_POS: ok = chq_send_pos(err, sizeof err); web_result(ok, "Position shared", err); break;
    case CW_ROLL: ok = chq_roll(err, sizeof err); web_result(ok, "Roll call sent", err); break;
    case CW_REROLL: ok = chq_reroll(err, sizeof err); web_result(ok, "Asked again: only those who haven't answered", err); break;
    case CW_ACK: ok = chq_ack(c.a, err, sizeof err); web_result(ok, "They see that you have their call", err); break;
    case CW_MARK: ok = chq_mark(c.n, c.lat, c.lon, c.s, err, sizeof err); web_result(ok, "Marker sent to the team", err); break;
    case CW_UNMARK: ok = chq_unmark(c.a, err, sizeof err); web_result(ok, "Marker removed", err); break;
    case CW_ROLE: if (c.n >= 0 && c.n < CHR_N && runner(c.a, false)) { chq_set_role(c.a, (uint8_t)c.n); ok = true; } web_result(ok, "Role saved", "Not a runner on this team"); break;
    case CW_LABELS:
        snprintf(line, sizeof line, "^L %s", c.s);
        if (chq_parse(line, &m) && m.type == CQ_LABELS) ok = chq_set_labels(m.labels, err, sizeof err);
        else snprintf(err, sizeof err, "Names: up to 10 letters, numbers or spaces each, no |");
        web_result(ok, "Status names sent to the team", err); break;
    case CW_QUICKS: {
        int t = 1; for (const char *p = c.s; *p; p++) t += *p == '|';
        snprintf(line, sizeof line, "^U 1/%d %s", t, c.s);
        if (t <= CHQ_QUICKS && chq_parse(line, &m) && m.type == CQ_QLIST && m.qn == t) ok = chq_set_quicks(m.quick, m.qn, err, sizeof err);
        else snprintf(err, sizeof err, "Each report: a WORD (A-Z, 0-9, up to 8) and its text (up to 18, no | or =)");
        web_result(ok, "Quick reports sent to the team", err); break;
    }
    default: web_result(false, "", "Unknown action");
    }
}

// ---------------- team ----------------
static bool name_ok(const char *t, char *err, size_t en) {
    size_t n = strlen(t);
    if (n < 1 || n > 23 || t[0] == '#') { say(err, en, "Team name: 1 to 23 characters, not starting with #"); return false; }
    for (size_t i = 0; i < n; i++) if ((uint8_t)t[i] < 0x20) { say(err, en, "Team name: letters, numbers and spaces"); return false; }
    static char names[HX_UI_CHANNELS][HX_NAME_MAX];
    int c = hx_get_channels(names, HX_UI_CHANNELS);
    for (int i = 0; i < c; i++) if (!strcmp(names[i], t) && strcmp(t, s_left)) { say(err, en, "A channel with that name already exists"); return false; }
    if (c >= HX_UI_CHANNELS && strcmp(t, s_left)) { say(err, en, "All channel slots are used: remove one first"); return false; }
    return true;
}
static bool begin(const char *team, const uint8_t key[16], bool own, char *err, size_t en) {
    if (s.on) { say(err, en, "Leave the current team first"); return false; }
    if (!name_ok(team, err, en)) return false;
    if (!hx_cmd_add_private(team, key)) { say(err, en, "Radio busy: try again"); return false; }
    strlcpy(s.team, team, sizeof s.team); memcpy(s_key, key, 16); s.on = true; s.own = own; s.chan = -1; s.my_st = ST_OK;
    s_nr = 0; s_nm = 0; s.roll_seq = 0; s.roll_t = 0; defaults(); save_team(); save_marks(); save_v2();
    log_add(LG_TEAM, "You", "Team \"%s\" set up on this console", team); bump();
    return true;
}
extern "C" bool chq_create(const char *team, char *err, size_t en) {
    uint8_t k[16]; esp_fill_random(k, sizeof k);
    bool ok = begin(team, k, true, err, en); mbedtls_platform_zeroize(k, sizeof k); return ok;
}
extern "C" bool chq_join(const char *team, const char *code, char *err, size_t en) {
    uint8_t k[16];
    if (!chq_code_parse(code, k)) { say(err, en, "That isn't a team code (26 characters, like 7QK2-...)"); return false; }
    bool ok = begin(team, k, false, err, en); mbedtls_platform_zeroize(k, sizeof k); return ok;
}
extern "C" void chq_leave(void) {
    if (!s.on) return;
    hx_cmd_remove_channel(s.team); strlcpy(s_left, s.team, sizeof s_left);
    log_add(LG_TEAM, "You", "Left team \"%s\"", s.team);
    mbedtls_platform_zeroize(s_key, sizeof s_key);
    s_help_on = false; s_ok_left = 0;
    s.on = false; s.team[0] = 0; s.chan = -1; s_nr = 0; s_nm = 0; s.beacon_min = 0;
    defaults(); save_team(); save_v2(); bump();
}
extern "C" bool chq_code(char out[34], char hex[33]) {
    if (!s.on) return false;
    chq_code_make(s_key, out); if (hex) chq_hex(s_key, 16, hex);
    return true;
}

// ---------------- read ----------------
extern "C" void chq_get(chq_state_t *o) { *o = s; }
extern "C" int chq_runners(chq_runner_t *o, int max) {
    int n = 0;
    for (int pass = 0; pass < 2; pass++)                                  // HELP first
        for (int i = 0; i < s_nr && n < max; i++) if ((pass == 0) == s_r[i].help) o[n++] = s_r[i];
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && o[j].help == o[j - 1].help && o[j].t_seen > o[j - 1].t_seen; j--) { chq_runner_t t = o[j]; o[j] = o[j - 1]; o[j - 1] = t; }
    return n;
}
extern "C" int chq_marks(chq_mark_t *o, int max) { int n = s_nm < max ? s_nm : max; memcpy(o, s_m, sizeof(chq_mark_t) * n); return n; }
extern "C" int chq_log(chq_log_t *o, int max) {
    int n = 0; for (int i = 0; i < s_ln && n < max; i++) o[n++] = s_lg[(s_lh - 1 - i + CHQ_LOG) % CHQ_LOG];
    return n;
}

extern "C" void chq_start(void) {
    s_r = (chq_runner_t *)heap_caps_calloc(CHQ_RUNNERS, sizeof(chq_runner_t), MALLOC_CAP_SPIRAM);
    s_lg = (chq_log_t *)heap_caps_calloc(CHQ_LOG, sizeof(chq_log_t), MALLOC_CAP_SPIRAM);
    s_mb = (hx_msg_t *)heap_caps_calloc(MSG_BATCH, sizeof(hx_msg_t), MALLOC_CAP_SPIRAM);
    s_wjson = (char *)heap_caps_calloc(1, WJSON_CAP, MALLOC_CAP_SPIRAM); s_wbuild = (char *)heap_caps_calloc(1, WJSON_CAP, MALLOC_CAP_SPIRAM);
    if (s_wjson && s_wbuild) s_wlock = xSemaphoreCreateMutex();
    s.chan = -1; defaults();
    nvs_handle_t h; if (nvs_open("hxlink", NVS_READWRITE, &h) == ESP_OK) { nvs_erase_all(h); nvs_commit(h); nvs_close(h); }   // 0.4.28's Link, now gone
    load(); bump();
}
extern "C" void chq_tick(void) {
    if (!s_r || !s_lg) return;
    if (s.on) find_chan();
    hx_block_exempt_chan(s.on ? s.chan : -1);             // the team channel is never filtered by Block sender
    poll_msgs();
    if (s_marks_dirty) save_marks();
    if (s.on) help_tick();                                // before anything that waits in the queue
    if (s.on && s_oqn && s.chan >= 0 && (!s_last_send_ms || ms() - s_last_send_ms >= GAP_MS) && (!s_last_auto_ms || ms() - s_last_auto_ms >= AUTO_GAP_MS)
        && can_send(NULL, 0) && send(s_oq[s_oqh], NULL, 0)) {
        s_oqh = (s_oqh + 1) % OUTQ; s_oqn--; s_last_auto_ms = ms() | 1; s_last_was_auto = true;
    }
    if (s_wlock) {                                                        // the web dashboard: its actions, then its copy
        web_run();
        if (s.ver != s_wver || ms() - s_wat >= 10000) { s_wver = s.ver; s_wat = ms(); web_build(); }
    }
    // the beacon: only if switched on; 5+ minutes apart, twice that while the channel is busy (> 25 %)
    if (s.on && s.beacon_min && s.chan >= 0) {
        hx_status_t st; hx_get_status(&st);
        uint32_t gap = s.beacon_min * 60000u;
        if (st.chan_window_ms && st.chan_busy_ms * 100 / st.chan_window_ms > 25) gap *= 2;
        if (ms() - s_last_beacon_ms >= gap) {                          // refused (no fix, or too soon after another line): again in 10 s
            char e[8]; if (!chq_send_pos(e, sizeof e)) s_last_beacon_ms = ms() - gap + 10000;
        }
    }
}
