// Host tests (ASan/UBSan): clock text, Web Mercator and zoom choice (prefs_fmt.h), Verified mark counting (reach_calc.h).
#include <stdio.h>
#include <string.h>
#include "../main/reach.h"
#include "../main/reach_calc.h"
#include "../main/prefs_fmt.h"
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
static void clk(int h, int m, int s, const char *fmt, bool h12, const char *want) {
    struct tm t = {}; t.tm_hour = h; t.tm_min = m; t.tm_sec = s; t.tm_mday = 25; t.tm_mon = 11; t.tm_year = 126; t.tm_wday = 5;
    char o[48]; hx_time_fmt(o, sizeof o, fmt, &t, h12); CHECK(!strcmp(o, want), "'%s' want '%s'", o, want);
}
int main() {
    clk(23, 24, 7, "%H:%M", false, "23:24"); clk(23, 24, 7, "%H:%M", true, "11:24pm"); clk(0, 5, 9, "%H:%M:%S", true, "12:05:09a");
    clk(12, 0, 0, "%H:%M", true, "12:00pm"); clk(0, 0, 0, "%H:%M", true, "12:00am"); clk(13, 1, 2, "LIVE  %H:%M:%S", true, "LIVE  1:01:02p");
    clk(9, 8, 0, "%a %d %b %Y, %H:%M", true, "Fri 25 Dec 2026, 9:08am"); clk(9, 8, 0, "until %H:%M", false, "until 09:08");
    { struct tm t = {}; t.tm_mday = 1; char o[4]; hx_time_fmt(o, sizeof o, "%H:%M:%S", &t, true); CHECK(!o[0], "too small: empty"); hx_time_fmt(o, 0, "%H", &t, true); }
    // Mercator: Sacramento, 38.5816 -121.4944, is tile 12/665/1571 (worked out separately with the asinh form)
    CHECK((int)(hx_mx(-121.4944) * 4096) == 665 && (int)(hx_my(38.5816) * 4096) == 1571, "tile %d %d", (int)(hx_mx(-121.4944) * 4096), (int)(hx_my(38.5816) * 4096));
    CHECK(fabs(hx_my(0) - 0.5) < 1e-9 && hx_my(90) >= -1e-6 && hx_my(-90) <= 1 + 1e-6, "poles pinned");
    // a mile north is as many pixels as hx_mi_px says (to 1 %)
    double w = 256.0 * 4096, px = (hx_my(38.58) - hx_my(38.58 + 1 / 69.055)) * w;
    CHECK(fabs(px * hx_mi_px(38.58, w) - 1) < 0.01, "mile %f", px * hx_mi_px(38.58, w));
    int z = hx_zoom_fit(38.58, 45, 142, 3, 16);
    CHECK(z > 3 && 45 / hx_mi_px(38.58, 256.0 * (1 << z)) <= 142 && 45 / hx_mi_px(38.58, 256.0 * (2 << z)) > 142, "closest zoom that fits: %d", z);
    CHECK(hx_zoom_fit(38.58, 20000, 50, 3, 16) == -1 && hx_zoom_fit(38, 0, 50, 3, 16) == -1 && hx_zoom_fit(38, NAN, 50, 3, 16) == -1, "no zoom");
    // Verified: five asks, then none; each observer once, own nodes never
    CHECK(rx_vfy_due_ms(0) == 20000 && rx_vfy_due_ms(4) == 840000 && !rx_vfy_due_ms(5) && !rx_vfy_due_ms(-1) && rx_vfy_due_ms(4) < RX_VFY_WINDOW_MS, "schedule");
    static rx_report_t r[RX_REPORTS_MAX]; const char *K[] = {"AAAAAAAAAAAA", "BBBBBBBBBBBB", "AAAAAAAAAAAA", "CCCCCCCCCCCC", "", "DDDDDDDDDDDD"};
    for (int i = 0; i < 6; i++) snprintf(r[i].key, sizeof r[i].key, "%s", K[i]);
    const char skip[2][13] = {"CCCCCCCCCCCC", "EEEEEEEEEEEE"};
    CHECK(rx_vfy_count(r, 6, skip, 2) == 3 && rx_vfy_count(r, 6, skip, 0) == 4 && rx_vfy_count(r, 0, skip, 2) == 0, "count %d", rx_vfy_count(r, 6, skip, 2));
    CHECK(rx_vfy_count(r, 9999, skip, 2) == 3, "capped");
    printf(fails ? "prefs: %d FAILED\n" : "prefs: ok\n", fails);
    return fails != 0;
}
