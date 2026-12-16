// Field test pure helpers (no LVGL, no MeshCore, no ESP-IDF): airtime budget, stats, CSV rows, file names.
// Shared by fieldtest.cpp, ui_fieldtest.cpp, web.cpp and the host tests.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "fieldtest.h"
#include "reach_calc.h"

// ---------------- airtime budget: our own field-test transmits over a rolling 10 minutes ----------------
#define FT_AIR_SLOTS 64            // >= 2 sends per 30 s for 10 min (40) with room to spare
typedef struct { uint32_t t[FT_AIR_SLOTS]; uint16_t ms[FT_AIR_SLOTS]; uint8_t head, n; } ft_air_t;
// ms clock is 32-bit and wraps: ages use unsigned differences
static inline uint32_t ft_air_used(const ft_air_t *a, uint32_t now) {
    uint32_t s = 0;
    for (int i = 0; i < a->n; i++) {
        int k = (a->head + FT_AIR_SLOTS - 1 - i) % FT_AIR_SLOTS;          // newest first
        if (now - a->t[k] >= FT_AIR_WINDOW_MS) break;                       // older ones are older still
        s += a->ms[k];
    }
    return s;
}
// Would one more transmit of add_ms fit? False if the log is full of entries still inside the window (can't count).
static inline bool ft_air_fits(const ft_air_t *a, uint32_t now, uint32_t add_ms) {
    if (add_ms > FT_AIR_BUDGET_MS) return false;
    if (a->n == FT_AIR_SLOTS && now - a->t[a->head] < FT_AIR_WINDOW_MS) return false;   // head = oldest when full
    return ft_air_used(a, now) + add_ms <= FT_AIR_BUDGET_MS;
}
static inline void ft_air_add(ft_air_t *a, uint32_t now, uint32_t ms) {
    a->t[a->head] = now; a->ms[a->head] = (uint16_t)(ms > 65535 ? 65535 : ms);
    a->head = (uint8_t)((a->head + 1) % FT_AIR_SLOTS);
    if (a->n < FT_AIR_SLOTS) a->n++;
}
// The trace comes first: "who hears me" may only use what the traces of a full window leave over (reserve =
// one trace per ping for 10 minutes), so adding it never makes a later trace miss the cap.
static inline uint32_t ft_trace_reserve(uint32_t a_tr, uint32_t iv_s) {
    if (!a_tr || !iv_s) return 0;
    return a_tr * ((FT_AIR_WINDOW_MS / 1000u + iv_s - 1) / iv_s);
}
// all: every field-test send; dc: the "who hears me" ones. a_tr: a trace going out with it (0 if none / already sent).
static inline bool ft_disc_fits(const ft_air_t *all, const ft_air_t *dc, uint32_t now, uint32_t a_tr, uint32_t a_dc, uint32_t reserve) {
    if (!ft_air_fits(all, now, a_tr + a_dc)) return false;
    uint32_t cap = reserve >= FT_AIR_BUDGET_MS ? 0 : FT_AIR_BUDGET_MS - reserve;
    return ft_air_used(dc, now) + a_dc <= cap && !(dc->n == FT_AIR_SLOTS && now - dc->t[dc->head] < FT_AIR_WINDOW_MS);
}
// Time on air of what one ping sends (MeshCore preamble: 16 symbols at SF9+, 32 below).
static inline uint32_t ft_trace_air_ms(int codes, int hs, int sf, double bw, int cr) {
    return (uint32_t)ceil(hx_lora_toa_ms(2 + 9 + codes * hs, sf, bw, cr, sf >= 9 ? 16 : 32));   // header + path len + tag/auth/flags + codes
}
static inline uint32_t ft_disc_air_ms(int sf, double bw, int cr) {
    return (uint32_t)ceil(hx_lora_toa_ms(2 + 10, sf, bw, cr, sf >= 9 ? 16 : 32));
}

// What the 1 % cap does to a session in the long run, by the mesh task's rules: "who hears me" at most once a
// minute (within FT_DISC_SLACK_MS) and only from what the traces leave over (ft_trace_reserve); if the trace
// doesn't fit, the ping is skipped. Over a steady 20 minutes: share of pings skipped, and share of due "who hears
// me" left out of pings that went.
#define FT_DISC_SLACK_MS 5000u
static inline void ft_plan(uint32_t a_tr, uint32_t a_dc, uint32_t iv_s, int *skip_pct, int *nodc_pct) {
    *skip_pct = *nodc_pct = 0;
    if (!iv_s || (!a_tr && !a_dc)) return;
    if (!a_tr && iv_s < 60) iv_s = 60;                       // who hears me alone waits for its minute
    ft_air_t air, dca; memset(&air, 0, sizeof air); memset(&dca, 0, sizeof dca);
    const uint32_t iv = iv_s * 1000u, resv = ft_trace_reserve(a_tr, iv_s);
    uint32_t last_dc = 0; bool any_dc = false;
    int n = 0, skip = 0, due_n = 0, nodc = 0;
    for (uint32_t t = 0; t < 30u * 60000u; t += iv) {
        bool count = t >= 10u * 60000u;                      // the first 10 minutes fill the window
        bool due = a_dc && (!any_dc || t - last_dc + FT_DISC_SLACK_MS >= 60000u);
        bool dc = due && ft_disc_fits(&air, &dca, t, a_tr, a_dc, resv);
        if ((a_tr && !ft_air_fits(&air, t, a_tr)) || (!a_tr && !dc)) { if (count) { n++; skip++; } continue; }
        if (a_tr) ft_air_add(&air, t, a_tr);
        if (dc) { ft_air_add(&air, t, a_dc); ft_air_add(&dca, t, a_dc); last_dc = t; any_dc = true; }
        if (count) { n++; if (due) { due_n++; if (!dc) nodc++; } }
    }
    *skip_pct = n ? (skip * 100 + n / 2) / n : 0;
    *nodc_pct = due_n ? (nodc * 100 + due_n / 2) / due_n : 0;
}

// Is this trace (path from us outwards and back, n codes of hs bytes) one to the target and back? Its code is in
// the middle of an odd-length path. Used to tell the session's trace from one made by hand in the shared slot.
static inline bool ft_trace_to(const uint8_t *path, int n, int hs, int max_n, const uint8_t pub[6]) {
    return path && pub && (hs == 1 || hs == 2) && n >= 1 && n <= max_n && (n & 1) && !memcmp(path + (n / 2) * hs, pub, (size_t)hs);
}

// ---------------- session settings ----------------
static inline bool ft_interval_ok(uint32_t s) { return s == 30 || s == 60 || s == 120 || s == 300; }
// Check a request from the UI: returns false if it must be refused (nothing sent then).
static inline bool ft_cfg_valid(const ft_cfg_t *c) {
    if (!c || !(c->tests & (FT_T_TRACE | FT_T_HEARD)) || (c->tests & ~(FT_T_TRACE | FT_T_HEARD))) return false;
    if (!ft_interval_ok(c->interval_s) || c->interval_s < FT_MIN_INTERVAL_S) return false;
    if (c->max_s < FT_MIN_DURATION_S || c->max_s > FT_MAX_DURATION_S) return false;
    if ((c->tests & FT_T_TRACE) && !(c->pub[0] | c->pub[1] | c->pub[2] | c->pub[3] | c->pub[4] | c->pub[5])) return false;
    return memchr(c->name, 0, sizeof c->name) != NULL;
}

// ---------------- distance and link quality ----------------
static inline double ft_dist_mi(int32_t la1, int32_t lo1, int32_t la2, int32_t lo2) {
    const double R = 3958.8, r = M_PI / 180 / 1e6;
    double a = sin((la2 - la1) * r / 2), b = sin((lo2 - lo1) * r / 2);
    double h = a * a + cos(la1 * r) * cos(la2 * r) * b * b;
    return 2 * R * asin(sqrt(h < 1 ? h : 1));
}
// One number for "how good was the link here" (x4 dB): trace = the weaker direction; else the best repeater's
// SNR of us. False when nothing answered.
static inline bool ft_link4(const ft_sample_t *s, int *v) {
    if (s->trace == FT_TR_OK) { *v = s->up4 < s->down4 ? s->up4 : s->down4; return true; }
    if (s->heard_total != 0xFF && s->heard_n) {
        int b = -128; for (int i = 0; i < s->heard_n && i < FT_HEARD_MAX; i++) if (s->heard_up4[i] > b) b = s->heard_up4[i];
        *v = b; return true;
    }
    return false;
}

// ---------------- session summary ----------------
typedef struct {
    uint32_t n, ok, trace_ok;
    float succ_pct;                 // ok / n * 100
    bool have_up, have_down; float med_up, med_down;   // dB, trace replies only
    int best, worst;                // sample index (in the array) of the strongest / weakest reply, -1 = none
    float best_db, worst_db;
    int far;                        // farthest sample (from the start) that got a reply, -1 = none
    float far_mi;
    uint32_t dur_s;
} ft_stats_t;
static inline int ft_cmp_i16(const void *a, const void *b) { return (int)*(const int16_t *)a - (int)*(const int16_t *)b; }
static inline float ft_median4(int16_t *v, int k) {          // sorts v; result in dB
    qsort(v, (size_t)k, sizeof v[0], ft_cmp_i16);
    return (float)(v[(k - 1) / 2] + v[k / 2]) / 8.0f;           // mean of the middle pair, /4 for x4
}
// scratch: n int16 entries (caller's buffer). have0/lat0/lon0: session start (for distances).
static inline void ft_stats(const ft_sample_t *s, int n, bool have0, int32_t lat0, int32_t lon0, int16_t *scratch, ft_stats_t *o) {
    memset(o, 0, sizeof *o); o->best = o->worst = o->far = -1;
    if (!s || n <= 0) return;
    int k = 0;
    for (int i = 0; i < n; i++) {
        const ft_sample_t *x = &s[i];
        o->n++;
        if (x->ok) o->ok++;
        int v;
        if (x->ok && ft_link4(x, &v)) {
            if (o->best < 0 || v > o->best_db * 4) { o->best = i; o->best_db = v / 4.0f; }
            if (o->worst < 0 || v < o->worst_db * 4) { o->worst = i; o->worst_db = v / 4.0f; }
        }
        if (x->ok && x->fix && have0) {
            double d = ft_dist_mi(lat0, lon0, x->lat, x->lon);
            if (o->far < 0 || d > o->far_mi) { o->far = i; o->far_mi = (float)d; }
        }
        if (x->trace == FT_TR_OK) { o->trace_ok++; if (scratch) scratch[k++] = x->up4; }
    }
    if (scratch && k) { o->have_up = true; o->med_up = ft_median4(scratch, k); }
    k = 0;
    for (int i = 0; scratch && i < n; i++) if (s[i].trace == FT_TR_OK) scratch[k++] = s[i].down4;
    if (scratch && k) { o->have_down = true; o->med_down = ft_median4(scratch, k); }
    o->succ_pct = 100.0f * o->ok / o->n;
    o->dur_s = s[n - 1].el_s;
}

// Drop a UTF-8 character left incomplete at the end of s (after a "%.12s" or a truncating snprintf), so a label
// never ends in half a character. A whole character at the end stays.
static inline void ft_utf8_trim(char *s) {
    size_t o = strlen(s), j = o;
    while (j > 0 && ((unsigned char)s[j - 1] & 0xC0) == 0x80) j--;
    if (j > 0 && (unsigned char)s[j - 1] >= 0xC0) {
        unsigned char l = (unsigned char)s[j - 1];
        size_t len = l >= 0xF0 ? 4 : l >= 0xE0 ? 3 : 2;
        if (o - (j - 1) < len) s[j - 1] = 0;
    } else if (j < o && (j == 0 || (unsigned char)s[j - 1] < 0x80)) s[j] = 0;   // stray continuation bytes
}

// ---------------- CSV ----------------
// Text field: always quoted, quotes doubled, control characters dropped, and a leading = + - @ (after any dropped
// control characters) gets a ' in front so a spreadsheet never runs a mesh name as a formula. Returns false if it had to be cut short.
static inline bool ft_csv_text(char *out, size_t cap, const char *in) {
    if (cap < 3) { if (cap) out[0] = 0; return false; }
    size_t o = 0; bool full = true;
    out[o++] = '"';
    for (const unsigned char *p = (const unsigned char *)(in ? in : ""); *p; p++) {
        if (*p < 0x20 || *p == 0x7F) continue;
        // the first character actually written decides (a dropped control character in front must not hide a '=')
        bool formula = o == 1 && (*p == '=' || *p == '+' || *p == '-' || *p == '@');
        size_t need = (*p == '"' ? 2 : 1) + (formula ? 1 : 0);
        if (o + need + 2 > cap) { full = false; break; }           // room for the closing quote and NUL
        if (formula) out[o++] = '\'';
        if (*p == '"') out[o++] = '"';
        out[o++] = (char)*p;
    }
    // never leave half a UTF-8 sequence at a cut
    if (!full) { out[o] = 0; ft_utf8_trim(out + 1); o = 1 + strlen(out + 1); }
    out[o++] = '"'; out[o] = 0;
    return full;
}
static inline void ft_q4(char *out, size_t n, int v) {     // x4 value -> "-3.25"
    int a = v < 0 ? -v : v;
    snprintf(out, n, "%s%d.%02d", v < 0 ? "-" : "", a / 4, (a % 4) * 25);
}
static inline void ft_e6(char *out, size_t n, int32_t v) {  // 1e-6 degrees -> "-121.123456" (no float rounding)
    uint32_t a = v < 0 ? (uint32_t)(-(int64_t)v) : (uint32_t)v;
    snprintf(out, n, "%s%lu.%06lu", v < 0 ? "-" : "", (unsigned long)(a / 1000000u), (unsigned long)(a % 1000000u));
}
#define FT_CSV_HEADER "sample,utc,elapsed_s,fix,lat,lon,alt_m,hdop,sats,target,target_name,tests,result,trace,snr_up,snr_down,rssi,hops,rtt_ms,heard_count,heard_by,dist_m\r\n"
// One CSV row (CRLF). Returns its length, or -1 if it didn't fit (nothing usable in out then).
static inline int ft_csv_row(char *out, size_t cap, const ft_sample_t *s, const uint8_t tpub[6], const char *tname,
                             bool have0, int32_t lat0, int32_t lon0) {
    char utc[24] = "", la[16] = "", lo[16] = "", alt[8] = "", hd[8] = "", up[10] = "", dn[10] = "", rs[8] = "", dm[12] = "";
    char nm[2 * FT_NAME_MAX + 8], tk[16], hb[FT_HEARD_MAX * 24 + 4] = "", hc[6] = "";
    if (s->t) { time_t t = (time_t)s->t; struct tm tm; if (gmtime_r(&t, &tm)) strftime(utc, sizeof utc, "%Y-%m-%dT%H:%M:%SZ", &tm); }
    if (s->fix) {
        ft_e6(la, sizeof la, s->lat); ft_e6(lo, sizeof lo, s->lon);
        if (s->alt_m != INT16_MIN) snprintf(alt, sizeof alt, "%d", s->alt_m);
        if (s->hdop10 != 255) snprintf(hd, sizeof hd, "%u.%u", s->hdop10 / 10u, s->hdop10 % 10u);
        if (have0) snprintf(dm, sizeof dm, "%.0f", ft_dist_mi(lat0, lon0, s->lat, s->lon) * 1609.344);
    }
    if (s->trace == FT_TR_OK) { ft_q4(up, sizeof up, s->up4); ft_q4(dn, sizeof dn, s->down4); }
    if (s->rssi != INT16_MIN) snprintf(rs, sizeof rs, "%d", s->rssi);
    ft_csv_text(nm, sizeof nm, tname);
    snprintf(tk, sizeof tk, "%02X%02X%02X%02X%02X%02X", tpub[0], tpub[1], tpub[2], tpub[3], tpub[4], tpub[5]);
    if (s->heard_total != 0xFF) {
        snprintf(hc, sizeof hc, "%u", s->heard_total);
        size_t o = 0;
        for (int i = 0; i < s->heard_n && i < FT_HEARD_MAX; i++) {
            char a[10], b[10]; ft_q4(a, sizeof a, s->heard_up4[i]); ft_q4(b, sizeof b, s->heard_dn4[i]);
            int k = snprintf(hb + o, sizeof hb - o, "%s%02X%02X:%s/%s", i ? ";" : "", s->heard[i][0], s->heard[i][1], a, b);
            if (k < 0 || (size_t)k >= sizeof hb - o) break;
            o += (size_t)k;
        }
    }
    static const char *TR[] = {"", "ok", "no_reply", "no_route", "not_sent"};
    const char *tests = (s->tests & FT_T_TRACE) && (s->tests & FT_T_HEARD) ? "trace+heard" : (s->tests & FT_T_TRACE) ? "trace" : (s->tests & FT_T_HEARD) ? "heard" : "";
    int k = snprintf(out, cap, "%lu,%s,%lu,%u,%s,%s,%s,%s,%u,%s,%s,%s,%s,%s,%s,%s,%s,%u,%u,%s,%s,%s\r\n",
                     (unsigned long)s->idx, utc, (unsigned long)s->el_s, s->fix ? 1u : 0u, la, lo, alt, hd, s->sats, tk, nm, tests,
                     s->ok ? "ok" : "no_reply", s->trace < 5 ? TR[s->trace] : "", up, dn, rs, s->hops, s->rtt_ms, hc, hb, dm);
    return (k < 0 || (size_t)k >= cap) ? -1 : k;
}

// ---------------- file names ----------------
// "ft_20261216_210503.csv" (UTC) when the clock is set, else "ft_nodate_NNNNNN.csv".
static inline void ft_file_name(char *out, size_t n, uint32_t unix_t, bool clock_set, uint32_t tag) {
    struct tm tm; time_t t = (time_t)unix_t;
    if (clock_set && gmtime_r(&t, &tm)) strftime(out, n, "ft_%Y%m%d_%H%M%S.csv", &tm);
    else snprintf(out, n, "ft_nodate_%06lu.csv", (unsigned long)(tag % 1000000u));
}
// Strict whitelist for names that come back from a web request: exactly one of the two shapes above.
static inline bool ft_name_ok(const char *s) {
    if (!s) return false;
    size_t n = strnlen(s, 40);
    if (n == 22) {
        if (strncmp(s, "ft_", 3) || s[11] != '_' || strcmp(s + 18, ".csv")) return false;
        for (int i = 3; i < 18; i++) if (i != 11 && (s[i] < '0' || s[i] > '9')) return false;
        return true;
    }
    if (n == 20) {
        if (strncmp(s, "ft_nodate_", 10) || strcmp(s + 16, ".csv")) return false;
        for (int i = 10; i < 16; i++) if (s[i] < '0' || s[i] > '9') return false;
        return true;
    }
    return false;
}
