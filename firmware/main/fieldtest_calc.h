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
// Time on air of what one ping sends (MeshCore preamble: 16 symbols at SF9+, 32 below).
static inline uint32_t ft_trace_air_ms(int codes, int hs, int sf, double bw, int cr) {
    return (uint32_t)ceil(hx_lora_toa_ms(2 + 9 + codes * hs, sf, bw, cr, sf >= 9 ? 16 : 32));   // header + path len + tag/auth/flags + codes
}
static inline uint32_t ft_disc_air_ms(int sf, double bw, int cr) {
    return (uint32_t)ceil(hx_lora_toa_ms(2 + 10, sf, bw, cr, sf >= 9 ? 16 : 32));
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

// ---------------- CSV ----------------
// Text field: always quoted, quotes doubled, control characters dropped, and a leading = + - @ (or tab/CR) gets a
// ' in front so a spreadsheet never runs a mesh name as a formula. Returns false if it had to be cut short.
static inline bool ft_csv_text(char *out, size_t cap, const char *in) {
    if (cap < 3) { if (cap) out[0] = 0; return false; }
    size_t o = 0; bool full = true;
    out[o++] = '"';
    if (in && (in[0] == '=' || in[0] == '+' || in[0] == '-' || in[0] == '@')) out[o++] = '\'';
    for (const unsigned char *p = (const unsigned char *)(in ? in : ""); *p; p++) {
        if (*p < 0x20 || *p == 0x7F) continue;
        size_t need = *p == '"' ? 2 : 1;
        if (o + need + 2 > cap) { full = false; break; }           // room for the closing quote and NUL
        if (*p == '"') out[o++] = '"';
        out[o++] = (char)*p;
    }
    // never leave half a UTF-8 sequence at a cut
    if (!full) while (o > 1 && ((unsigned char)out[o - 1] & 0xC0) == 0x80) o--;
    if (!full && o > 1 && ((unsigned char)out[o - 1] & 0xC0) == 0xC0) o--;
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
