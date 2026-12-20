// Host tests (ASan/UBSan): byte-exact checks of what the P4 build must share with other MeshCore nodes.
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>
#include "SHA256.h"
#include "../main/node.h"   // [C] heard-history helpers (pure inline functions)
#include "../main/reach_calc.h"   // [B]
#include "../main/fieldtest_calc.h"   // [FT]
#include "../main/gps_nmea.h"   // [FT] GPS sentence helpers
#include "../main/power_calc.h"   // [D] screen sleep / night dim rules
#include "../main/node_util.h"   // [R] clean_text, chat send limiter
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

// copied verbatim from main/node.cpp
static void b64(const uint8_t *in, size_t n, char *out, size_t cap) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n && o + 5 <= cap; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = T[v >> 18 & 63]; out[o++] = T[v >> 12 & 63];
        out[o++] = i + 1 < n ? T[v >> 6 & 63] : '='; out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = 0;
}
// copied from components/compat/include/Arduino.h
static char *ltoa_(long v, char *buf, int base) {
    if (base < 2 || base > 36) { buf[0] = 0; return buf; }
    char tmp[34]; int i = 0; bool neg = v < 0 && base == 10;
    unsigned long u = neg ? 0UL - (unsigned long)v : (unsigned long)v;
    do { int d = (int)(u % (unsigned)base); tmp[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); u /= (unsigned)base; } while (u && i < 33);
    int o = 0; if (neg) buf[o++] = '-';
    while (i) buf[o++] = tmp[--i];
    buf[o] = 0; return buf;
}
// ==== [A] rolling airtime: copied from main/node.cpp (s_st reduced to the fields it writes) ====
static struct { uint32_t airtime_1h_ms, window_s, chan_busy_ms, chan_window_ms; } s_st;
// 60-slot rolling sums of a growing counter (MeshCore's airtime totals are unsigned long, so deltas use unsigned
// arithmetic and a 32-bit wrap still gives the right difference). Mesh task only; results go into s_st under the lock.
typedef struct { uint32_t slot[60], sum, last, cur; } roll60_t;
static uint32_t roll60(roll60_t *r, uint32_t total, uint32_t idx) {
    uint32_t d = total - r->last;
    r->last = total;
    if (idx != r->cur) {                                     // clear the slots of the periods that passed
        uint32_t gap = idx - r->cur; if (gap > 60) gap = 60;
        for (uint32_t k = 1; k <= gap; k++) { uint32_t i = (r->cur + k) % 60; r->sum -= r->slot[i]; r->slot[i] = 0; }
        r->cur = idx;
    }
    r->slot[idx % 60] += d; r->sum += d;
    return r->sum;
}
static roll60_t s_at_roll, s_busy_roll;
// Our TX airtime over the last hour (one-minute slots), and channel busy over the last minute (one-second slots:
// our TX plus the time-on-air of every packet we decoded, the same figure Meshtastic calls channel utilization).
static void airtime_roll(uint32_t tx_ms, uint32_t rx_ms, uint64_t now_ms) {
    uint32_t up_s = (uint32_t)(now_ms / 1000);
    s_st.airtime_1h_ms = roll60(&s_at_roll, tx_ms, up_s / 60);
    s_st.window_s = up_s < 3600 ? up_s : 3540 + up_s % 60;   // 59 full minutes plus the current one
    s_st.chan_busy_ms = roll60(&s_busy_roll, tx_ms + rx_ms, up_s);
    s_st.chan_window_ms = now_ms < 60000 ? (uint32_t)now_ms : 59000 + (uint32_t)(now_ms % 1000);
}
static void at(uint32_t tx, uint32_t up_s) { airtime_roll(tx, 0, (uint64_t)up_s * 1000); }
static void airtime_tests(void) {
    at(0, 0); CHECK(s_st.airtime_1h_ms == 0 && s_st.window_s == 0, "start");
    at(500, 30); CHECK(s_st.airtime_1h_ms == 500 && s_st.window_s == 30, "first minute %u", s_st.airtime_1h_ms);
    at(800, 61 * 60); CHECK(s_st.airtime_1h_ms == 300 && s_st.window_s == 3540, "after an hour %u/%u", s_st.airtime_1h_ms, s_st.window_s);
    for (uint32_t t = 61 * 60; t < 120 * 60; t += 7) at(800, t);
    CHECK(s_st.airtime_1h_ms == 300, "kept within the hour %u", s_st.airtime_1h_ms);
    at(800, 122 * 60); CHECK(s_st.airtime_1h_ms == 0, "aged out %u", s_st.airtime_1h_ms);
    at(0xFFFFFF00u, 122 * 60 + 1); at(0x100u, 122 * 60 + 2);           // counter wraps
    CHECK(s_st.airtime_1h_ms == 0xFFFFFF00u - 800u + 0x200u, "wrap %u", s_st.airtime_1h_ms);
    at(0x100u, 200 * 60 + 59); CHECK(s_st.airtime_1h_ms == 0 && s_st.window_s == 3599, "long gap %u/%u", s_st.airtime_1h_ms, s_st.window_s);
    // channel busy: 60 one-second slots of TX + RX
    memset(&s_busy_roll, 0, sizeof s_busy_roll);
    airtime_roll(0, 0, 500000); airtime_roll(0, 300, 500200); airtime_roll(0, 900, 530000);
    CHECK(s_st.chan_busy_ms == 900 && s_st.chan_window_ms == 59000, "busy %u/%u", s_st.chan_busy_ms, s_st.chan_window_ms);
    airtime_roll(0, 900, 560100); CHECK(s_st.chan_busy_ms == 600, "busy aged %u", s_st.chan_busy_ms);
    airtime_roll(0, 900, 2500); CHECK(s_st.chan_window_ms == 2500, "first minute window %u", s_st.chan_window_ms);
}
// ==== [/A] ====
// ==== [FT] field test: airtime cap, CSV, file names, stats ====
static ft_sample_t ft_s(uint32_t idx, int tr, int up4, int dn4, bool fix, int32_t lat, int32_t lon) {
    ft_sample_t s = {}; s.idx = idx; s.el_s = idx * 60; s.trace = (uint8_t)tr; s.up4 = (int8_t)up4; s.down4 = (int8_t)dn4;
    s.fix = fix; s.lat = lat; s.lon = lon; s.alt_m = INT16_MIN; s.hdop10 = 255; s.rssi = INT16_MIN; s.heard_total = 0xFF;
    s.tests = FT_T_TRACE; s.ok = tr == FT_TR_OK; return s;
}
static void fieldtest_tests(void) {
    // time on air of one ping on SMF (SF9 / 62.5 kHz / CR5, 16-symbol preamble): 13-byte trace, 12-byte discover
    CHECK(ft_trace_air_ms(1, 2, 9, 62.5, 5) == 396, "trace air %u", ft_trace_air_ms(1, 2, 9, 62.5, 5));
    CHECK(ft_disc_air_ms(9, 62.5, 5) == 355, "disc air %u", ft_disc_air_ms(9, 62.5, 5));
    CHECK(ft_trace_air_ms(5, 2, 9, 62.5, 5) > ft_trace_air_ms(1, 2, 9, 62.5, 5), "longer route, more air");
    // airtime cap: 1 % of 10 minutes = 6000 ms
    ft_air_t a = {};
    CHECK(ft_air_used(&a, 1000) == 0 && ft_air_fits(&a, 1000, 6000) && !ft_air_fits(&a, 1000, 6001), "empty budget");
    uint32_t t = 1000; int sent = 0;
    for (int i = 0; i < 40; i++, t += 30000) if (ft_air_fits(&a, t, 396)) { ft_air_add(&a, t, 396); sent++; }   // trace every 30 s for 20 min
    CHECK(ft_air_used(&a, t) <= FT_AIR_BUDGET_MS, "never over the cap (%u)", ft_air_used(&a, t));
    CHECK(sent > 20 && sent < 40, "some 30 s pings skipped (%d of 40)", sent);
    ft_air_t b = {}; ft_air_add(&b, 0xFFFFF000u, 3000); ft_air_add(&b, 0x00001000u, 3000);           // across the 32-bit wrap
    CHECK(ft_air_used(&b, 0x00002000u) == 6000 && !ft_air_fits(&b, 0x00002000u, 1), "wrap counted %u", ft_air_used(&b, 0x00002000u));
    CHECK(ft_air_used(&b, 0x00001000u + FT_AIR_WINDOW_MS) == 0, "aged out");
    ft_air_t c = {}; for (int i = 0; i < FT_AIR_SLOTS; i++) ft_air_add(&c, 5000 + i, 1);
    CHECK(!ft_air_fits(&c, 6000, 1), "full log inside the window: refuse");
    CHECK(ft_air_fits(&c, 5000 + FT_AIR_WINDOW_MS + 100, 1), "full log, all old: fine");
    // settings check
    ft_cfg_t g = {}; memset(g.pub, 0xAB, 6); strcpy(g.name, "Rpt"); g.tests = FT_T_TRACE; g.interval_s = 60; g.max_s = 1800;
    CHECK(ft_cfg_valid(&g), "valid cfg");
    g.interval_s = 10; CHECK(!ft_cfg_valid(&g), "interval floor"); g.interval_s = 45; CHECK(!ft_cfg_valid(&g), "interval list"); g.interval_s = 300;
    g.max_s = 4 * 3600 + 1; CHECK(!ft_cfg_valid(&g), "max 4 h"); g.max_s = 60; CHECK(!ft_cfg_valid(&g), "min 5 min"); g.max_s = 1800;
    g.tests = 0; CHECK(!ft_cfg_valid(&g), "no test"); g.tests = 4; CHECK(!ft_cfg_valid(&g), "bad bits"); g.tests = FT_T_TRACE;
    memset(g.name, 'x', sizeof g.name); CHECK(!ft_cfg_valid(&g), "name not terminated"); strcpy(g.name, "Rpt");
    memset(g.pub, 0, 6); CHECK(!ft_cfg_valid(&g), "trace needs a target"); g.tests = FT_T_HEARD; CHECK(ft_cfg_valid(&g), "heard-only needs none");
    // CSV text fields: quoted, quotes doubled, controls dropped, formula prefix defused, UTF-8 never cut in half
    char o[64];
    ft_csv_text(o, sizeof o, "Rpt \"North\", 1"); CHECK(!strcmp(o, "\"Rpt \"\"North\"\", 1\""), "quotes %s", o);
    ft_csv_text(o, sizeof o, "=HYPERLINK(1)"); CHECK(!strcmp(o, "\"'=HYPERLINK(1)\""), "formula %s", o);
    ft_csv_text(o, sizeof o, "-1+2"); CHECK(!strcmp(o, "\"'-1+2\""), "minus %s", o);
    ft_csv_text(o, sizeof o, "a\r\nb\tc"); CHECK(!strcmp(o, "\"abc\""), "controls %s", o);
    CHECK(!ft_csv_text(o, 8, "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9") && !strcmp(o, "\"\xC3\xA9\xC3\xA9\""), "utf8 cut %s", o);
    ft_csv_text(o, sizeof o, NULL); CHECK(!strcmp(o, "\"\""), "null");
    ft_csv_text(o, sizeof o, "\x01=cmd|' /C calc'!A0"); CHECK(!strcmp(o, "\"'=cmd|' /C calc'!A0\""), "formula behind a control char %s", o);
    ft_csv_text(o, sizeof o, "\t\r@SUM(1)"); CHECK(!strcmp(o, "\"'@SUM(1)\""), "formula behind tab/CR %s", o);
    ft_csv_text(o, sizeof o, "a=b"); CHECK(!strcmp(o, "\"a=b\""), "= inside is fine %s", o);
    CHECK(!ft_csv_text(o, 7, "\xC3\xA9\xC3\xA9\xC3\xA9") && !strcmp(o, "\"\xC3\xA9\xC3\xA9\""), "cut on a char boundary keeps it %s", o);
    CHECK(!ft_csv_text(o, 7, "\xE2\x82\xAC\xE2\x82\xAC") && !strcmp(o, "\"\xE2\x82\xAC\""), "3-byte char cut %s", o);
    CHECK(!ft_csv_text(o, 5, "=abc") && !strcmp(o, "\"'=\""), "prefix counted in the room %s", o);
    { char t[16];                                                    // label trim after a cutting snprintf
      strcpy(t, "ab\xC3"); ft_utf8_trim(t); CHECK(!strcmp(t, "ab"), "half 2-byte");
      strcpy(t, "ab\xE2\x82"); ft_utf8_trim(t); CHECK(!strcmp(t, "ab"), "half 3-byte");
      strcpy(t, "ab\xE2\x82\xAC"); ft_utf8_trim(t); CHECK(!strcmp(t, "ab\xE2\x82\xAC"), "whole 3-byte kept");
      strcpy(t, "ab\xF0\x9F\x93"); ft_utf8_trim(t); CHECK(!strcmp(t, "ab"), "half 4-byte");
      strcpy(t, "ab\x82\x82"); ft_utf8_trim(t); CHECK(!strcmp(t, "ab"), "stray continuation");
      strcpy(t, "\x82"); ft_utf8_trim(t); CHECK(!t[0], "only a continuation byte");
      strcpy(t, ""); ft_utf8_trim(t); CHECK(!t[0], "empty");
      char sn[16]; snprintf(sn, sizeof sn, "%.11s", "Caf\xC3\xA9 \xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"); ft_utf8_trim(sn);
      CHECK(!strcmp(sn, "Caf\xC3\xA9 \xC3\xA9\xC3\xA9"), "%%.11s cut %s", sn); }
    char q[12]; ft_q4(q, sizeof q, -13); CHECK(!strcmp(q, "-3.25"), "q4 %s", q); ft_q4(q, sizeof q, 22); CHECK(!strcmp(q, "5.50"), "q4 %s", q);
    ft_q4(q, sizeof q, -2); CHECK(!strcmp(q, "-0.50"), "q4 small %s", q); ft_q4(q, sizeof q, -128); CHECK(!strcmp(q, "-32.00"), "q4 min %s", q);
    char e6[16]; ft_e6(e6, sizeof e6, -121234567); CHECK(!strcmp(e6, "-121.234567"), "e6 %s", e6); ft_e6(e6, sizeof e6, 5); CHECK(!strcmp(e6, "0.000005"), "e6 %s", e6);
    ft_e6(e6, sizeof e6, -5); CHECK(!strcmp(e6, "-0.000005"), "e6 neg small %s", e6);
    // a whole row
    uint8_t tp[6] = {0xAB, 0xCD, 1, 2, 3, 4};
    ft_sample_t s = ft_s(7, FT_TR_OK, 21, -13, true, 38680000, -121180000);
    s.t = 1797457503u; s.el_s = 360; s.alt_m = 51; s.hdop10 = 12; s.sats = 9; s.rssi = -101; s.hops = 1; s.rtt_ms = 812;
    s.tests = FT_T_TRACE | FT_T_HEARD; s.heard_total = 3; s.heard_n = 2;
    s.heard[0][0] = 0xAB; s.heard[0][1] = 0xCD; s.heard_up4[0] = 20; s.heard_dn4[0] = -4;
    s.heard[1][0] = 0x12; s.heard[1][1] = 0x34; s.heard_up4[1] = -30; s.heard_dn4[1] = -40;
    char row[512];
    int n = ft_csv_row(row, sizeof row, &s, tp, "Hill \"Top\"", true, 38680000, -121180000);
    const char *want = "7,2026-12-16T21:45:03Z,360,1,38.680000,-121.180000,51,1.2,9,ABCD01020304,\"Hill \"\"Top\"\"\",trace+heard,ok,ok,5.25,-3.25,-101,1,812,3,ABCD:5.00/-1.00;1234:-7.50/-10.00,0\r\n";
    CHECK(n == (int)strlen(want) && !strcmp(row, want), "csv row\n got %s\nwant %s", row, want);
    ft_sample_t z = ft_s(8, FT_TR_NOREPLY, 0, 0, false, 0, 0);
    n = ft_csv_row(row, sizeof row, &z, tp, "=cmd", false, 0, 0);
    CHECK(n > 0 && !strcmp(row, "8,,480,0,,,,,0,ABCD01020304,\"'=cmd\",trace,no_reply,no_reply,,,,0,0,,,\r\n"), "csv no fix %s", row);
    CHECK(ft_csv_row(row, 40, &s, tp, "x", true, 0, 0) == -1, "short buffer refused");
    CHECK(strchr(FT_CSV_HEADER, '\n') && !strncmp(FT_CSV_HEADER, "sample,utc,", 11), "header");
    { int commas = 0; for (const char *p = FT_CSV_HEADER; *p; p++) commas += *p == ','; int rc = 0; for (const char *p = want; *p; p++) rc += *p == ',';
      CHECK(commas == rc, "columns line up (%d header commas, row %d)", commas, rc); }
    // file names: what we make passes the whitelist; anything path-like or malformed doesn't
    char fn[40]; ft_file_name(fn, sizeof fn, 1797457503u, true, 0); CHECK(!strcmp(fn, "ft_20261216_214503.csv") && ft_name_ok(fn), "dated %s", fn);
    ft_file_name(fn, sizeof fn, 0, false, 1234567); CHECK(!strcmp(fn, "ft_nodate_234567.csv") && ft_name_ok(fn), "nodate %s", fn);
    const char *bad[] = {"", "ft_.csv", "../ft_20261216_210503.csv", "ft_20261216_210503.csv/", "ft_2026121a_210503.csv", "ft_20261216-210503.csv",
                         "ft_20261216_210503.CSV", "ft_20261216_210503.csvx", "ft_nodate_12345.csv", "ft_nodate_1234567.csv", "ft_nodate_12/456.csv",
                         "/sd/fieldtest/ft_20261216_210503.csv", "ft_20261216_21050%.csv", "ft_nodate_123456.cs\\", "FT_20261216_210503.csv", NULL};
    for (int i = 0; bad[i]; i++) CHECK(!ft_name_ok(bad[i]), "rejected: %s", bad[i]);
    CHECK(!ft_name_ok(NULL), "null name");
    // distance: one degree of latitude is about 69.1 miles
    CHECK(fabs(ft_dist_mi(38000000, -121000000, 39000000, -121000000) - 69.09) < 0.05, "dist %f", ft_dist_mi(38000000, -121000000, 39000000, -121000000));
    // stats: median of the replies, best / weakest link, farthest reply, success rate
    ft_sample_t v[6] = {
        ft_s(1, FT_TR_OK, 20, 8, true, 38000000, -121000000),      // link +2.0 dB
        ft_s(2, FT_TR_OK, -10, -20, true, 38010000, -121000000),   // link -5.0 dB
        ft_s(3, FT_TR_NOREPLY, 0, 0, true, 38100000, -121000000),  // farther, but no reply
        ft_s(4, FT_TR_OK, 40, 30, true, 38020000, -121000000),     // link +7.5 dB, farthest reply
        ft_s(5, FT_TR_OK, 0, -4, false, 0, 0),                     // link -1.0 dB, no fix
        ft_s(6, FT_TR_NOTSENT, 0, 0, true, 38000000, -121000000)};
    v[5].tests = 0; v[5].heard_total = 2; v[5].heard_n = 2; v[5].heard_up4[0] = -36; v[5].heard_up4[1] = -40; v[5].ok = 1;   // heard only: best -9 dB
    int16_t scr[6]; ft_stats_t st;
    ft_stats(v, 6, true, 38000000, -121000000, scr, &st);
    CHECK(st.n == 6 && st.ok == 5 && st.trace_ok == 4 && fabs(st.succ_pct - 83.333f) < 0.01, "counts %u %u %u %f", st.n, st.ok, st.trace_ok, st.succ_pct);
    CHECK(st.have_up && fabs(st.med_up - 2.5f) < 1e-6, "median up %f", st.med_up);           // ups x4: -10 0 20 40 -> (0+20)/2/4
    CHECK(st.have_down && fabs(st.med_down - 0.5f) < 1e-6, "median down %f", st.med_down);  // downs x4: -20 -4 8 30 -> (-4+8)/2/4
    CHECK(st.best == 3 && fabs(st.best_db - 7.5f) < 1e-6, "best %d %f", st.best, st.best_db);
    CHECK(st.worst == 5 && fabs(st.worst_db + 9.0f) < 1e-6, "worst %d %f", st.worst, st.worst_db);
    CHECK(st.far == 3 && fabs(st.far_mi - 1.382f) < 0.01, "far %d %f", st.far, st.far_mi);
    CHECK(st.dur_s == 360, "dur %u", st.dur_s);
    ft_stats(v, 0, false, 0, 0, scr, &st); CHECK(st.n == 0 && st.best == -1 && st.far == -1 && !st.have_up, "empty");
    ft_stats(v + 2, 1, true, 38000000, -121000000, scr, &st); CHECK(st.ok == 0 && st.succ_pct == 0 && st.far == -1 && !st.have_up, "no replies");
    ft_stats(v, 2, false, 0, 0, scr, &st); CHECK(st.far == -1 && fabs(st.med_up - 1.25f) < 1e-6, "no start: no distance; median of 2 = %f", st.med_up);
    // what the cap does over time (setup screen): SMF numbers, trace 396 ms, who hears me 355 ms
    int sk, nd;
    ft_plan(396, 0, 60, &sk, &nd); CHECK(sk == 0 && nd == 0, "trace 60 s fits (%d %d)", sk, nd);
    ft_plan(396, 0, 30, &sk, &nd); CHECK(sk >= 20 && sk <= 30 && nd == 0, "trace 30 s: about 1 in 4 skipped (%d)", sk);
    ft_plan(396, 355, 30, &sk, &nd); CHECK(sk >= 20 && sk <= 30 && nd == 100, "trace+heard 30 s: traces first (%d %d)", sk, nd);
    ft_plan(396, 355, 60, &sk, &nd); CHECK(sk == 0 && nd >= 40 && nd <= 60, "trace+heard 60 s: trace always, heard sometimes left out (%d %d)", sk, nd);
    ft_plan(396, 355, 120, &sk, &nd); CHECK(sk == 0 && nd == 0, "trace+heard 2 min fits (%d %d)", sk, nd);
    ft_plan(0, 355, 30, &sk, &nd); CHECK(sk == 0 && nd == 0, "heard alone waits for its minute (%d %d)", sk, nd);
    ft_plan(0, 0, 30, &sk, &nd); CHECK(sk == 0 && nd == 0, "nothing");
    ft_plan(7000, 0, 300, &sk, &nd); CHECK(sk == 100, "one ping over the whole budget: always skipped (%d)", sk);
    // telling the session's trace from a hand trace in the shared slot
    const uint8_t tg[6] = {0x3A, 0x6F, 1, 2, 3, 4};
    const uint8_t d1[2] = {0x3A, 0x6F}, r3[6] = {0x11, 0x22, 0x3A, 0x6F, 0x11, 0x22}, x3[6] = {0x11, 0x22, 0x94, 0xD1, 0x11, 0x22};
    CHECK(ft_trace_to(d1, 1, 2, 24, tg) && ft_trace_to(r3, 3, 2, 24, tg), "direct and 2-hop traces to the target");
    CHECK(!ft_trace_to(x3, 3, 2, 24, tg) && !ft_trace_to(r3, 2, 2, 24, tg) && !ft_trace_to(r3, 3, 3, 24, tg) && !ft_trace_to(r3, 0, 2, 24, tg) &&
          !ft_trace_to(r3, 25, 2, 24, tg) && !ft_trace_to(NULL, 1, 2, 24, tg), "other target, even length, bad code size or count");
    const uint8_t h1[3] = {0x11, 0x3A, 0x11}; CHECK(ft_trace_to(h1, 3, 1, 24, tg), "1-byte codes");
    // airtime reserve: traces first, "who hears me" only gets what a full window of traces leaves over
    CHECK(ft_trace_reserve(0, 60) == 0 && ft_trace_reserve(396, 0) == 0, "no trace / no interval: no reserve");
    CHECK(ft_trace_reserve(396, 60) == 3960 && ft_trace_reserve(396, 30) == 7920 && ft_trace_reserve(396, 120) == 1980 &&
          ft_trace_reserve(396, 300) == 792, "one trace per ping for 10 min");
    CHECK(ft_trace_reserve(100, 7) == 100 * 86 && ft_trace_reserve(100, 601) == 100 && ft_trace_reserve(100, 600) == 100, "rounds up");
    { ft_air_t al = {}, dc = {};
      CHECK(ft_disc_fits(&al, &dc, 1000, 396, 355, 3960), "empty: fits");
      CHECK(!ft_disc_fits(&al, &dc, 1000, 396, 355, 7920), "reserve over the budget: never");
      CHECK(!ft_disc_fits(&al, &dc, 1000, 396, 355, FT_AIR_BUDGET_MS) && ft_disc_fits(&al, &dc, 1000, 396, 355, FT_AIR_BUDGET_MS - 355), "cap edge");
      ft_air_add(&al, 1000, 5500);                                   // the whole log nearly full: the pair must fit too
      CHECK(!ft_disc_fits(&al, &dc, 2000, 396, 355, 0) && ft_disc_fits(&al, &dc, 2000, 0, 355, 0), "trace + heard over the cap");
      CHECK(ft_disc_fits(&al, &dc, 1000 + FT_AIR_WINDOW_MS, 396, 355, 0), "aged out");
      ft_air_t f = {}; for (int i = 0; i < FT_AIR_SLOTS; i++) ft_air_add(&f, 5000 + i, 1);
      CHECK(!ft_disc_fits(&al, &f, 6000, 0, 1, 0), "heard log full inside the window: refuse"); }
    // property: whatever "who hears me" takes, a trace on schedule always fits when the reserve does, and the
    // total never passes the cap (every interval, short and long routes, SF9 and slower)
    { const uint32_t IVS[4] = {30, 60, 120, 300}, ATR[5] = {150, 396, 700, 1500, 3100}, ADC[3] = {120, 355, 900};
      for (uint32_t iv : IVS) for (uint32_t atr : ATR) for (uint32_t adc : ADC) {
          ft_air_t al = {}, dc = {}; uint32_t resv = ft_trace_reserve(atr, iv), last = 0; bool any = false; int missed = 0, over = 0, ndc = 0;
          for (uint32_t t = 0x7FFFF000u; t - 0x7FFFF000u < 2u * 3600 * 1000; t += iv * 1000) {   // 2 h, across the int32 sign
              bool due = !any || t - last + FT_DISC_SLACK_MS >= 60000u;
              bool d = due && ft_disc_fits(&al, &dc, t, atr, adc, resv);
              if (ft_air_fits(&al, t, atr)) ft_air_add(&al, t, atr); else missed++;
              if (d) { ft_air_add(&al, t, adc); ft_air_add(&dc, t, adc); last = t; any = true; ndc++; }
              if (ft_air_used(&al, t) > FT_AIR_BUDGET_MS) over++;
          }
          if (resv <= FT_AIR_BUDGET_MS) CHECK(missed == 0, "iv %u tr %u dc %u: %d traces missed", iv, atr, adc, missed);
          CHECK(over == 0, "iv %u tr %u dc %u: over the cap %d times", iv, atr, adc, over);
          if (resv + adc <= FT_AIR_BUDGET_MS) CHECK(ndc > 0, "iv %u tr %u dc %u: room left, but heard never went", iv, atr, adc);
      } }
    // GPS sentences (hw.cpp): strict checksum, numbers in range, hostile text refused
    { char g1[] = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47";
      CHECK(nmea_ok(g1), "good GGA");
      char g2[] = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*48"; CHECK(!nmea_ok(g2), "bad checksum");
      CHECK(!nmea_ok("$GP*4") && !nmea_ok("$*00") && !nmea_ok("$GPX* 5") && !nmea_ok("$GPX*+5") && !nmea_ok("no star"), "short or loose checksum");
      CHECK(nmea_ok("$GPX*4F") && nmea_ok("$GPX*4f") && !nmea_ok("$GPX*4G"), "hex digits either case");
      char *f[22]; int n = nmea_split(g1, f, 22);
      CHECK(n == 15 && !strcmp(f[0], "$GPGGA") && !strcmp(f[2], "4807.038") && !strcmp(f[14], ""), "split %d", n);
      char many[200] = "$X"; for (int i = 0; i < 60; i++) strcat(many, ",");
      CHECK(nmea_split(many, f, 22) == 22, "split stops at max");
      CHECK(fabs(nmea_deg("4807.038", "N", 90) - 48.1173) < 1e-4 && fabs(nmea_deg("01131.000", "W", 180) + 11.516667) < 1e-5, "deg");
      CHECK(fabs(nmea_deg("3834.8960", "N", 90) - 38.58160) < 1e-5 && fabs(nmea_deg("12129.6640", "W", 180) + 121.49440) < 1e-5, "Sacramento");
      const char *bad[] = {"", "123", "1e99", "nan0", "infinity", "-4807.038", "+4807.038", "4860.000", "18100.0", "4807.0x8", " 4807.0", NULL};
      for (int i = 0; bad[i]; i++) CHECK(isnan(nmea_deg(bad[i], "N", 90)) && isnan(nmea_deg(bad[i], "E", 180)), "refused %s", bad[i]);
      CHECK(isnan(nmea_deg("9000.001", "N", 90)) && !isnan(nmea_deg("9000.000", "N", 90)) && isnan(nmea_deg("18000.01", "E", 180)), "range edge");
      CHECK(isnan(nmea_deg("4807.038", "", 90)) && isnan(nmea_deg("4807.038", "X", 90)) && isnan(nmea_deg("4807.038", NULL, 90)) && isnan(nmea_deg(NULL, "N", 90)), "hemisphere");
      CHECK(nmea_dig2("09") == 9 && nmea_dig2("9a") == -1 && nmea_dig2("") == -1, "dig2");
      CHECK(days_from_civil(1970, 1, 1) == 0 && days_from_civil(2026, 12, 16) == 20803 && days_from_civil(2000, 3, 1) == 11017, "civil days"); }
}
// ==== [/FT] ====

int main(int argc, char **argv) {
    // 1) base64 of the published Public key must round to MeshCore's PUBLIC_GROUP_PSK
    const uint8_t pub[16] = {0x8b,0x33,0x87,0xe9,0xc5,0xcd,0xea,0x6a,0xc9,0xe5,0xed,0xba,0xa1,0x15,0xcd,0x72};
    char out[64]; b64(pub, 16, out, sizeof out);
    CHECK(!strcmp(out, "izOH6cXN6mrJ5e26oRXNcg=="), "public psk b64 = %s", out);
    // 2) 32-byte key and edge lengths vs python reference (argv[1..])
    uint8_t k32[32]; for (int i = 0; i < 32; i++) k32[i] = (uint8_t)(i * 37 + 11);
    b64(k32, 32, out, sizeof out); CHECK(!strcmp(out, argv[1]), "b64 32 = %s want %s", out, argv[1]);
    b64(k32, 1, out, sizeof out); CHECK(!strcmp(out, argv[2]), "b64 1 = %s", out);
    b64(k32, 2, out, sizeof out); CHECK(!strcmp(out, argv[3]), "b64 2 = %s", out);
    char tiny[6]; b64(k32, 32, tiny, sizeof tiny); CHECK(strlen(tiny) <= 4, "cap respected (%zu)", strlen(tiny));
    // 3) hashtag key: first 16 bytes of SHA-256("#test") through rweather, as the P4 builds it
    uint8_t h[32]; SHA256 sha; sha.update("#test", 5); sha.finalize(h, 32);
    char hx[33]; for (int i = 0; i < 16; i++) snprintf(hx + 2 * i, 3, "%02x", h[i]);
    CHECK(!strcmp(hx, argv[4]), "#test key %s want %s", hx, argv[4]);
    // 4) HMAC-SHA256 path used by MeshCore's encryptThenMAC
    uint8_t key[32]; memset(key, 0x0b, 32); uint8_t mac[32];
    sha.resetHMAC(key, 32); sha.update("Hi There", 8); sha.finalizeHMAC(key, 32, mac, 32);
    char mh[65]; for (int i = 0; i < 32; i++) snprintf(mh + 2 * i, 3, "%02x", mac[i]);
    CHECK(!strcmp(mh, argv[5]), "hmac %s want %s", mh, argv[5]);
    // 5) ltoa
    char lb[40];
    CHECK(!strcmp(ltoa_(0, lb, 10), "0"), "0"); CHECK(!strcmp(ltoa_(-123, lb, 10), "-123"), "-123");
    CHECK(!strcmp(ltoa_(255, lb, 16), "ff"), "ff"); CHECK(!strcmp(ltoa_(-2147483647L - 1, lb, 10), "-2147483648"), "min32 %s", lb);
    CHECK(!strcmp(ltoa_(5, lb, 1), ""), "bad base");
    airtime_tests();   // [A]
    // 6) [C] heard history: 24-bit hourly bitmap re-alignment
    CHECK(hx_heard_shift(1, 100, 100) == 1, "same hour");
    CHECK(hx_heard_shift(1, 100, 103) == 8, "3 h later");
    CHECK(hx_heard_shift(0x800001, 100, 101) == 2, "bit 23 drops off: %x", hx_heard_shift(0x800001, 100, 101));
    CHECK(hx_heard_shift(0xFFFFFF, 100, 124) == 0, "a day later");
    CHECK(hx_heard_shift(0xFFFFFF, 100, 4000000000u) == 0, "far future");
    CHECK(hx_heard_shift(8, 103, 100) == 1, "clock stepped back");
    CHECK(hx_heard_shift(8, 4000000000u, 0) == 0, "clock stepped far back");
    { hx_contact_t c = {}; c.heard_bits = 1; c.heard_hour = 500;
      CHECK(hx_heard_now(&c, false, 500 * 3600) == 0, "no clock, no history");
      CHECK(hx_heard_now(&c, true, 502 * 3600 + 59) == 4, "now"); }
    // ==== [B] 7) LoRa time on air (reference values from the Semtech formula) + SNR words ====
    CHECK(fabs(hx_lora_toa_ms(10, 9, 125, 5, 8) - 144.384) < 0.01, "toa sf9/125 %f", hx_lora_toa_ms(10, 9, 125, 5, 8));
    CHECK(fabs(hx_lora_toa_ms(10, 9, 62.5, 5, 16) - 354.304) < 0.01, "toa sf9/62.5 %f", hx_lora_toa_ms(10, 9, 62.5, 5, 16));
    CHECK(fabs(hx_lora_toa_ms(10, 12, 125, 5, 8) - 991.232) < 0.01, "toa sf12 ldro %f", hx_lora_toa_ms(10, 12, 125, 5, 8));
    CHECK(fabs(hx_lora_toa_ms(51, 7, 125, 5, 8) - 102.656) < 0.01, "toa sf7 51B %f", hx_lora_toa_ms(51, 7, 125, 5, 8));
    CHECK(hx_lora_toa_ms(-1, 9, 62.5, 5, 16) == 0 && hx_lora_toa_ms(10, 13, 62.5, 5, 16) == 0, "toa bad args");
    CHECK(!strcmp(hx_snr_word(8.5, 9), "good") && !strcmp(hx_snr_word(-6, 9), "okay") && !strcmp(hx_snr_word(-9, 9), "weak") &&
          !strcmp(hx_snr_word(-11, 9), "at the edge"), "snr words");
    // ==== [/B] ====
    fieldtest_tests();   // [FT]
    // ==== [D] 8) screen sleep and night dim ====
    CHECK(pw_state(0, 5, 0, true) == PW_AWAKE && pw_state(299, 5, 0, true) == PW_AWAKE && pw_state(300, 5, 0, true) == PW_DIM, "dim at 5 min");
    CHECK(pw_state(100000, 0, 0, true) == PW_AWAKE, "never dims, never off");
    CHECK(pw_state(600, 5, 10, true) == PW_OFF && pw_state(599, 5, 10, true) == PW_DIM, "off at 10 min");
    CHECK(pw_state(600, 5, 10, false) == PW_DIM && pw_state(100000, 0, 60, false) == PW_AWAKE, "no touch panel: never off");
    CHECK(pw_state(600, 30, 10, true) == PW_OFF, "off before dim");
    CHECK(pw_state(UINT32_MAX, 30, 60, true) == PW_OFF, "huge idle");
    CHECK(pw_night(23, 22, 6) && pw_night(0, 22, 6) && pw_night(5, 22, 6) && !pw_night(6, 22, 6) && !pw_night(21, 22, 6), "wrap past midnight");
    CHECK(pw_night(10, 10, 13) && pw_night(12, 10, 13) && !pw_night(13, 10, 13) && !pw_night(9, 10, 13), "same day");
    CHECK(!pw_night(-1, 22, 6) && !pw_night(24, 22, 6) && !pw_night(3, 5, 5) && !pw_night(3, -1, 6) && !pw_night(3, 22, 24), "unknown hour / bad range");
    CHECK(pw_level(PW_AWAKE, 80, 10, false) == 80 && pw_level(PW_DIM, 80, 10, false) == 10 && pw_level(PW_OFF, 80, 10, true) == 0, "levels");
    CHECK(pw_level(PW_AWAKE, 80, 10, true) == 10, "night caps awake level");
    CHECK(pw_level(PW_DIM, 8, 30, false) == 8 && pw_level(PW_AWAKE, 0, 0, false) == 5 && pw_level(PW_DIM, 200, 0, false) == 5, "dim never brighter / clamps");
    CHECK(pw_level(PW_AWAKE, 200, 10, false) == 100, "clamp 100");
    { int dark = 0;
      for (int st = PW_AWAKE; st <= PW_DIM; st++) for (int n = 0; n <= 255; n++) for (int d = 0; d <= 255; d++) for (int ng = 0; ng < 2; ng++)
          if (pw_level(st, (uint8_t)n, (uint8_t)d, ng) == 0) dark++;
      CHECK(dark == 0, "only OFF may be dark (%d cases)", dark); }
    CHECK(pw_allowed(PW_DIM_MIN, PW_N(PW_DIM_MIN), 5) && !pw_allowed(PW_DIM_MIN, PW_N(PW_DIM_MIN), 3) && !pw_allowed(PW_OFF_MIN, PW_N(PW_OFF_MIN), 255), "allowed lists");
    // ==== [/D] ====
    // ==== [R] node name / text cleaning: cut only on UTF-8 boundaries, controls dropped ====
    { char o[32];
      // 30 ASCII + a 3-byte character: it doesn't fit whole in 31 bytes, so it is dropped, never cut in half
      clean_text(o, sizeof o, "abcdefghijklmnopqrstuvwxyz0123\xE2\x82\xAC");
      CHECK(strlen(o) == 30 && !strcmp(o + 26, "0123"), "cut before a multi-byte char: '%s'", o);
      clean_text(o, sizeof o, "abcdefghijklmnopqrstuvwxyz012\xE2\x82\xAC");     // 29 + 3 = 32 > 31: dropped too
      CHECK(strlen(o) == 29, "exact edge %zu", strlen(o));
      clean_text(o, sizeof o, "abcdefghijklmnopqrstuvwxyz01\xE2\x82\xAC");      // 28 + 3 = 31: fits
      CHECK(strlen(o) == 31, "fits %zu", strlen(o));
      clean_text(o, sizeof o, "a\x01" "b\x1B[2Jc\x7F\nd");
      CHECK(!strcmp(o, "ab[2Jc d"), "controls '%s'", o);
      clean_text(o, sizeof o, "x\xE2\x82");                                        // truncated sequence at the end
      CHECK(!strcmp(o, "x"), "dangling lead '%s'", o);
      clean_text(o, sizeof o, "\xC0\xAFok\xED\xA0\x80");                         // overlong '/' and a surrogate
      CHECK(!strcmp(o, "ok"), "bad forms '%s'", o);
      // every cut of a long multi-byte string is valid UTF-8 and NUL-terminated
      const char *u = "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x93\xA1" "abc\xC3\xA9\xE2\x82\xAC\xF0\x9F\x93\xA1";
      for (size_t cap = 1; cap <= 24; cap++) {
          char b[24]; memset(b, 'Z', sizeof b); clean_text(b, cap, u);
          size_t n = strnlen(b, cap); bool okc = n < cap;
          for (size_t i = 0; okc && i < n;) {
              unsigned char c = (unsigned char)b[i]; size_t k = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
              if (!k || i + k > n) okc = false; else i += k;
          }
          CHECK(okc, "cap %zu not valid UTF-8", cap);
      } }
    // ==== chat send limiter: 1 s apart, 10 a minute ====
    { hx_chat_rl_t r; memset(&r, 0, sizeof r);
      uint32_t t = 5000;
      CHECK(hx_chat_wait(&r, t) == 0, "first send");
      hx_chat_note(&r, t);
      CHECK(hx_chat_wait(&r, t + 400) == 600, "gap %u", hx_chat_wait(&r, t + 400));
      CHECK(hx_chat_wait(&r, t + 1000) == 0, "after 1 s");
      for (int k = 1; k < 10; k++) { CHECK(hx_chat_wait(&r, t + 1000u * k) == 0, "send %d", k); hx_chat_note(&r, t + 1000u * k); }
      CHECK(hx_chat_wait(&r, t + 10000) == 50000, "11th in the minute waits %u", hx_chat_wait(&r, t + 10000));
      CHECK(hx_chat_wait(&r, t + 60000) == 0, "a minute after the first");
      hx_chat_rl_t w; memset(&w, 0, sizeof w); hx_chat_note(&w, 0xFFFFFF00u);   // ms clock wraps
      CHECK(hx_chat_wait(&w, 0x400u) == 0 && hx_chat_wait(&w, 0x10u) > 0, "wrap"); }
    printf("%s (%d failures)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails != 0;
}
