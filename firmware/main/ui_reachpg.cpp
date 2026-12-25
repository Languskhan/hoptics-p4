// Reach page: where this console's packets go. Five tabs: Follow a packet, Test a node, Who hears you, Sent log,
// Trace. Opened from Map, Radio and a message's packet details (the rail is full).
// DESIGN SAMPLE: the layout is real LVGL on the console's helpers; the numbers below are sample data so the look can
// be agreed before the data plumbing (region fetch task, reach_calc) is written.
#include "ui_int.h"

#define RX_TABS 5
#define TOP 132                                   // content starts under the title and tabs
#define CH (600 - TOP - 10)

static lv_obj_t *g_ov, *g_sub, *g_tab[RX_TABS], *g_body[RX_TABS];
static int g_cur;
static bool g_server = true;                       // sample: a CoreScope server is set on the Region page

// ---------------- small helpers ----------------
static lv_obj_t *plain(lv_obj_t *p, int x, int y, int w, int h) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0); lv_obj_set_style_radius(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static lv_obj_t *dot(lv_obj_t *p, int cx, int cy, int d, lv_color_t c, bool hollow) {
    lv_obj_t *o = plain(p, cx - d / 2, cy - d / 2, d, d);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    if (hollow) { lv_obj_set_style_border_width(o, 2, 0); lv_obj_set_style_border_color(o, c, 0); }
    else { lv_obj_set_style_bg_color(o, c, 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0); }
    return o;
}
static lv_obj_t *seg(lv_obj_t *p, lv_point_precise_t *pt, lv_color_t c, int w, bool dashed) {
    lv_obj_t *l = lv_line_create(p);
    lv_line_set_points(l, pt, 2);
    lv_obj_set_style_line_color(l, c, 0); lv_obj_set_style_line_width(l, w, 0); lv_obj_set_style_line_rounded(l, true, 0);
    if (dashed) { lv_obj_set_style_line_dash_width(l, 6, 0); lv_obj_set_style_line_dash_gap(l, 5, 0); }
    return l;
}
static lv_obj_t *tile(lv_obj_t *p, int x, int y, int w, const char *cap, const char *val, const char *unit) {
    lv_obj_t *c = hud_card(p, x, y, w, 76, NULL, true);
    text(c, &hx_mono12, C_DIM, 12, 8, cap);
    lv_obj_t *v = text(c, &hx_ox32, C_ACC, 12, 26, val);
    if (unit) { lv_obj_update_layout(v); text(c, &hx_f16, C_SOFT, 18 + lv_obj_get_width(v), 40, unit); }
    return c;
}
static lv_obj_t *wrap(lv_obj_t *p, const lv_font_t *f, lv_color_t c, int x, int y, int w, const char *t) {
    lv_obj_t *l = text(p, f, c, x, y, t); lv_obj_set_width(l, w); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); return l;
}
static lv_obj_t *row(lv_obj_t *p, int y, int w) {
    lv_obj_t *r = plain(p, 0, y, w, 46);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_border_color(r, C_LINE, 0);
    return r;
}
static lv_obj_t *chip(lv_obj_t *p, int x, int y, const char *t, lv_color_t c, bool guess) {
    lv_obj_t *b = plain(p, x, y, LV_SIZE_CONTENT, 28);
    lv_obj_set_style_pad_hor(b, 10, 0); lv_obj_set_style_radius(b, 4, 0);
    lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_border_color(b, c, 0);
    if (guess) lv_obj_set_style_border_opa(b, LV_OPA_50, 0);
    lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t);
    lv_obj_set_style_text_font(l, &hx_f14, 0); lv_obj_set_style_text_color(l, guess ? C_SOFT : C_TEXT, 0); lv_obj_center(l);
    return b;
}
static int width_of(lv_obj_t *o) { lv_obj_update_layout(o); return lv_obj_get_width(o); }

// ---------------- 1. Follow a packet ----------------
// sample route: origin (this console) -> two first hops -> on, with observers at the ends. x/y are map pixels.
typedef struct { const char *code, *name; int x, y; int up; bool guess; } hop_t;
static const hop_t H[] = {
    { "707B", "Folsom Lake RPT", 300, 250, -1, false }, { "BAF5", "Sutter Butte RPT", 210, 150, -1, true },
    { "41C2", "Auburn Ridge RPT", 420, 120, 0, false }, { "9E07", "WARFish Base", 120, 70, 1, false },
    { "D3A1", "R180 Repeater", 520, 60, 2, true },
};
typedef struct { const char *name; int x, y; int via; } obs_t;
static const obs_t O[] = { { "Rocklin Obs", 360, 90, 2 }, { "Davis Obs", 60, 210, 1 }, { "Elk Grove Obs", 200, 300, 0 },
                           { "Grass Valley Obs", 470, 30, 4 }, { "Yuba City Obs", 90, 40, 3 } };
static lv_point_precise_t s_pts[16][2];

static void build_follow(lv_obj_t *b) {
    // the packet being followed
    lv_obj_t *pk = hud_card(b, 20, 0, 600, 56, NULL, true);
    text(pk, &hx_ox18, C_TEXT, 4, 0, "GRP TXT  #test");
    text(pk, &hx_mono12, C_DIM, 4, 24, "you sent it 10:31:11 \xC2\xB7 3F9A0C51E2D4B807");
    button(pk, 420, -4, 160, 44, LV_SYMBOL_LIST " Pick packet", NULL, NULL, false);
    // flat map (the real page draws the Map page's tiles under this; no tiles here works anywhere in the world)
    lv_obj_t *m = hud_card(b, 20, 64, 600, 394, NULL, true);
    for (int i = 1; i < 6; i++) { lv_obj_t *g = box(m, i * 100, 0, 1, 394, C_LINE); lv_obj_set_style_bg_opa(g, LV_OPA_40, 0); }
    for (int i = 1; i < 4; i++) { lv_obj_t *g = box(m, 0, i * 100, 600, 1, C_LINE); lv_obj_set_style_bg_opa(g, LV_OPA_40, 0); }
    const int YX = 300, YY = 330;                  // you
    int k = 0;
    for (int i = 0; i < 5; i++) {                  // repeater links: solid when the code names one repeater, dashed when a guess
        int fx = H[i].up < 0 ? YX : H[H[i].up].x, fy = H[i].up < 0 ? YY : H[H[i].up].y;
        s_pts[k][0] = { (lv_value_precise_t)fx, (lv_value_precise_t)fy }; s_pts[k][1] = { (lv_value_precise_t)H[i].x, (lv_value_precise_t)H[i].y };
        seg(m, s_pts[k++], C_ACC, 3, H[i].guess);
    }
    for (int i = 0; i < 5; i++) {                  // observers hang off the repeater that last carried it
        s_pts[k][0] = { (lv_value_precise_t)H[O[i].via].x, (lv_value_precise_t)H[O[i].via].y };
        s_pts[k][1] = { (lv_value_precise_t)O[i].x, (lv_value_precise_t)O[i].y };
        lv_obj_t *l = seg(m, s_pts[k++], C_GOOD, 1, true); lv_obj_set_style_line_opa(l, LV_OPA_60, 0);
    }
    for (int i = 0; i < 5; i++) {
        dot(m, H[i].x, H[i].y, 14, C_ACC, H[i].guess);
        char t[32]; snprintf(t, sizeof t, "%s%s", H[i].code, H[i].guess ? "?" : "");
        text(m, &hx_mono12, H[i].guess ? C_SOFT : C_TEXT, H[i].x + 10, H[i].y - 20, t);
    }
    for (int i = 0; i < 5; i++) { lv_obj_t *d = dot(m, O[i].x, O[i].y, 10, C_GOOD, false); lv_obj_set_style_radius(d, 2, 0); }
    dot(m, YX, YY, 18, C_TEXT, false); text(m, &hx_mono12, C_TEXT, YX + 14, YY - 6, "YOU");
    // legend + scale
    lv_obj_t *lg = text(m, &hx_mono12, C_DIM, 4, 352, "\xE2\x97\x8F repeater   \xE2\x96\xA0 observer   - - likely (code is shared)");
    (void)lg;
    box(m, 476, 360, 100, 2, C_SOFT); text(m, &hx_mono12, C_SOFT, 500, 340, "10 mi");
    button(m, 520, 0, 60, 44, LV_SYMBOL_PLAY, NULL, NULL, false);

    // the numbers: always "at least"
    tile(b, 630, 0, 182, "REPEATERS", "5+", NULL);
    tile(b, 822, 0, 182, "OBSERVERS", "5+", NULL);
    tile(b, 630, 84, 182, "HOPS", "3", NULL);
    tile(b, 822, 84, 182, "FARTHEST", "41+", "mi");
    lv_obj_t *w = hud_card(b, 630, 168, 374, 290, "WHO HEARD IT", true);
    static const char *const R[][3] = { { "Rocklin Obs", "707B > 41C2", "+6.2" }, { "Elk Grove Obs", "707B", "+3.0" },
                                        { "Davis Obs", "BAF5?", "-4.5" }, { "Yuba City Obs", "BAF5? > 9E07", "-8.1" },
                                        { "Grass Valley Obs", "707B > 41C2 > D3A1?", "-11.0" } };
    for (int i = 0; i < 5; i++) {
        lv_obj_t *r = row(w, 30 + i * 48, 354);
        lv_obj_t *n = text(r, &hx_f16, C_TEXT, 0, 2, R[i][0]); one_line(n, 250);
        text(r, &hx_mono12, C_DIM, 0, 24, R[i][1]);
        float s = (float)atof(R[i][2]);
        lv_obj_t *v = text(r, &hx_mono14, snr_color(s), 270, 12, R[i][2]); (void)v;
        text(r, &hx_mono12, C_MUTE, 318, 14, "dB");
    }
}

// ---------------- 2. Test a node ----------------
static void build_test(lv_obj_t *b) {
    lv_obj_t *l = hud_card(b, 20, 0, 384, 458, "WHICH NODE", true);
    lv_obj_t *s1 = button(l, 0, 32, 176, 46, "This console", NULL, NULL, true);
    button(l, 188, 32, 176, 46, "Another node", NULL, NULL, false); (void)s1;
    wrap(l, &hx_f16, C_SOFT, 0, 94, 364,
         "Sends one flood advert, then listens for 60 s for who heard it and passed it on. You are asked first.");
    button(l, 0, 170, 364, 56, LV_SYMBOL_UPLOAD " Send one advert and listen", NULL, NULL, true);
    text(l, &hx_mono12, C_DIM, 0, 236, "next advert allowed now \xC2\xB7 adverts wait 60 s");
    hud_label(l, 0, 290, "LAST TEST OF THIS NODE");
    text(l, &hx_f16, C_TEXT, 0, 318, "Today 08:14 \xC2\xB7 Getting out, barely");
    text(l, &hx_mono12, C_DIM, 0, 344, "1 direct \xC2\xB7 3 repeats \xC2\xB7 2 observers \xC2\xB7 18+ mi");
    wrap(l, &hx_f14, C_MUTE, 0, 384, 364, "Trying a new antenna or spot? Test, change one thing, then test again.");

    lv_obj_t *v = hud_card(b, 414, 0, 590, 458, NULL, true); lv_obj_set_style_pad_all(v, 0, 0);
    lv_obj_t *bar = box(v, 0, 0, 6, 458, C_WARN); lv_obj_set_style_radius(bar, 0, 0);
    text(v, &hx_mono12, C_DIM, 24, 14, "RESULT \xC2\xB7 10:42 \xC2\xB7 LISTENED 60 S");
    text(v, &hx_ox32, C_WARN, 24, 36, "Getting out");
    static const char *const K[4][3] = { { "HEARD DIRECTLY", "2", "was 1" }, { "REPEATS", "5+", "was 3" },
                                         { "OBSERVERS", "4+", "was 2" }, { "FARTHEST", "23+ mi", "was 18" } };
    for (int i = 0; i < 4; i++) {
        int x = 24 + i * 140;
        text(v, &hx_mono12, C_DIM, x, 90, K[i][0]);
        text(v, &hx_ox24, C_TEXT, x, 108, K[i][1]);
        text(v, &hx_mono12, C_GOOD, x, 140, LV_SYMBOL_UP); text(v, &hx_mono12, C_GOOD, x + 18, 140, K[i][2]);
    }
    hud_label(v, 24, 178, "WHAT TO TRY");
    wrap(v, &hx_f16, C_TEXT, 24, 204, 540,
         "\xE2\x80\xA2 The best direct signal was -10.5 dB. SF9 stops working near -12.5 dB, so there is little to "
         "spare. Move the antenna higher or outside.");
    hud_label(v, 24, 288, "HEARD IT DIRECTLY");
    static const char *const D[2][3] = { { "707B", "Folsom Lake RPT", "-10.5" }, { "BAF5?", "Sutter Butte RPT (likely)", "-12.0" } };
    for (int i = 0; i < 2; i++) {
        lv_obj_t *r = row(v, 314 + i * 48, 540); lv_obj_set_x(r, 24);
        text(r, &hx_mono14, i ? C_SOFT : C_ACC, 0, 12, D[i][0]);
        text(r, &hx_f16, C_TEXT, 70, 10, D[i][1]);
        float s = (float)atof(D[i][2]); text(r, &hx_mono14, snr_color(s), 450, 12, D[i][2]); text(r, &hx_mono12, C_MUTE, 506, 14, "dB");
    }
    text(v, &hx_mono12, C_MUTE, 24, 420, "Every number is the least it did. ? = a short code more than one repeater uses.");
}

// ---------------- 3. Who hears you ----------------
static void build_hears(lv_obj_t *b) {
    static const char *const TH[][3] = { { "Folsom Lake RPT", "+4.5", "12 m" }, { "Sutter Butte RPT", "-9.0", "1 h" },
                                         { "Auburn Ridge RPT", "-11.5", "3 h" }, { "R180 Repeater", "", "listening only" } };
    static const char *const YH[][3] = { { "Folsom Lake RPT", "+7.0", "2 m" }, { "Auburn Ridge RPT", "-6.5", "18 m" },
                                         { "WARFish Base", "-12.0", "5 h" }, { "Sutter Butte RPT", "-8.0", "1 h" } };
    for (int side = 0; side < 2; side++) {
        lv_obj_t *c = hud_card(b, 20 + side * 302, 0, 292, 394, side ? "YOU HEAR THEM" : "THEY HEAR YOU", true);
        const char *const (*L)[3] = side ? YH : TH;
        for (int i = 0; i < 4; i++) {
            lv_obj_t *r = row(c, 30 + i * 54, 272); lv_obj_set_height(r, 52);
            lv_obj_t *n = text(r, &hx_f16, C_TEXT, 0, 4, L[i][0]); one_line(n, 200);
            text(r, &hx_mono12, C_DIM, 0, 28, L[i][2]);
            if (L[i][1][0]) { float s = (float)atof(L[i][1]); text(r, &hx_mono14, snr_color(s), 206, 14, L[i][1]); }
        }
        text(c, &hx_mono12, C_MUTE, 0, 350, side ? "SNR at this console" : "SNR at their end");
    }
    // compass: how far the signal gets out each way (8 directions), from the links above
    lv_obj_t *k = hud_card(b, 624, 0, 380, 394, "HOW FAR, EACH WAY", true);
    const int CX = 180, CY = 196, R = 130;
    static lv_point_precise_t ring[3][2];
    for (int i = 0; i < 3; i++) { lv_obj_t *o = dot(k, CX, CY, (i + 1) * R * 2 / 3, C_LINE, true); lv_obj_set_style_border_width(o, 1, 0); }
    static const int far[8] = { 41, 12, 18, 0, 23, 8, 30, 15 };      // mi, N then clockwise
    static lv_point_precise_t sp[8][2];
    for (int i = 0; i < 8; i++) {
        float a = (float)i * 0.785398f, r = far[i] * (float)R / 45.f;
        sp[i][0] = { (lv_value_precise_t)CX, (lv_value_precise_t)CY };
        sp[i][1] = { (lv_value_precise_t)(CX + r * sinf(a)), (lv_value_precise_t)(CY - r * cosf(a)) };
        if (far[i]) { seg(k, sp[i], C_ACC, 6, false); }
    }
    (void)ring;
    dot(k, CX, CY, 12, C_MINE, false);
    text(k, &hx_mono12, C_DIM, CX - 4, CY - R - 22, "N");
    text(k, &hx_mono12, C_SOFT, CX + 8, CY - 118, "41+ mi");
    text(k, &hx_mono12, C_MUTE, 0, 350, "rings 15 / 30 / 45 mi");

    lv_obj_t *f = hud_card(b, 20, 402, 984, 56, NULL, true);
    text(f, &hx_f14, C_SOFT, 4, -2, "Links from the last 3 days, from scope.sacmesh.org. Ask nearby asks the repeaters in");
    text(f, &hx_f14, C_SOFT, 4, 18, "direct range how well they hear you: once a minute at most, and their answers aren't signed.");
    button(f, 774, -4, 190, 44, LV_SYMBOL_WIFI " Ask nearby now", NULL, NULL, false);
}

// ---------------- 4. Sent log ----------------
static void build_sent(lv_obj_t *b) {
    lv_obj_t *c = hud_card(b, 20, 0, 984, 458, NULL, true);
    wrap(c, &hx_f14, C_SOFT, 4, 0, 950, "What this console sent, and the repeaters it heard pass each one on in the first "
         "30 s. It is a companion and never repeats, so only its own packets are listed. Tap a row to follow it.");
    static const char *const hd[] = { "TIME", "WHAT", "HEARD PASSED ON BY" };
    static const int hx[] = { 4, 100, 320 };
    for (int i = 0; i < 3; i++) text(c, &hx_mono12, C_DIM, hx[i], 54, hd[i]);
    typedef struct { const char *t, *what; const char *by[3]; const char *snr[3]; bool g[3]; } srow_t;
    static const srow_t S[] = {
        { "10:42", "Advert (flood)", { "Folsom Lake", "Sutter Butte?", NULL }, { "+4.5", "-9.0" }, { false, true } },
        { "10:31", "GRP TXT #test", { "Folsom Lake", "Auburn Ridge", "Sutter Butte?" }, { "+5.0", "-6.0", "-10.0" }, { false, false, true } },
        { "10:02", "DM to Bluffs Direct", { NULL }, { NULL }, { false } },
        { "09:47", "GRP TXT Public", { "Folsom Lake", NULL }, { "+6.5" }, { false } },
        { "08:14", "Advert (flood)", { "Folsom Lake", NULL }, { "+3.0" }, { false } },
        { "07:55", "GRP TXT #test", { NULL }, { NULL }, { false } },
    };
    for (int i = 0; i < 6; i++) {
        lv_obj_t *r = row(c, 76 + i * 56, 964); lv_obj_set_x(r, 4); lv_obj_set_height(r, 54);
        text(r, &hx_mono14, C_TEXT, 0, 16, S[i].t);
        text(r, &hx_f16, C_TEXT, 96, 14, S[i].what);
        int x = 316;
        if (!S[i].by[0]) text(r, &hx_f14, C_MUTE, x, 16, "No echo heard (normal for a direct message or a quiet moment)");
        for (int j = 0; j < 3 && S[i].by[j]; j++) {
            char t[48]; snprintf(t, sizeof t, "%s  %s", S[i].by[j], S[i].snr[j]);
            lv_obj_t *ch = chip(r, x, 12, t, snr_color((float)atof(S[i].snr[j])), S[i].g[j]);
            x += width_of(ch) + 8;
        }
        text(r, &hx_f20, C_MUTE, 930, 12, LV_SYMBOL_RIGHT);
    }
}

// ---------------- 5. Trace ----------------
static void build_trace(lv_obj_t *b) {
    lv_obj_t *c = hud_card(b, 20, 0, 984, 150, "ROUTE", true);
    int x = 0;
    static const char *const P[] = { "YOU", "707B Folsom Lake", "41C2 Auburn Ridge", "back to YOU" };
    for (int i = 0; i < 4; i++) {
        lv_obj_t *ch = chip(c, x, 36, P[i], i == 0 || i == 3 ? C_MINE : C_ACC, false);
        x += width_of(ch) + 8;
        if (i < 3) { text(c, &hx_f16, C_DIM, x, 40, LV_SYMBOL_RIGHT); x += 26; }
    }
    button(c, 0, 78, 190, 48, LV_SYMBOL_PLUS " Add repeater", NULL, NULL, false);
    button(c, 200, 78, 110, 48, "Clear", NULL, NULL, false);
    button(c, 776, 78, 188, 48, LV_SYMBOL_SHUFFLE " Send one trace", NULL, NULL, true);
    text(c, &hx_mono12, C_DIM, 600, 94, "one trace per 15 s");

    lv_obj_t *r = hud_card(b, 20, 158, 984, 300, "SIGNAL AT EVERY STEP", true);
    static const char *const hd[] = { "STEP", "OUT", "BACK" };
    static const int hx[] = { 0, 520, 720 };
    for (int i = 0; i < 3; i++) text(r, &hx_mono12, C_DIM, hx[i], 32, hd[i]);
    static const char *const S[][3] = { { "You \xE2\x86\x92 Folsom Lake RPT", "+6.5", "+7.0" },
                                        { "Folsom Lake RPT \xE2\x86\x92 Auburn Ridge RPT", "-11.0", "-9.5" } };
    for (int i = 0; i < 2; i++) {
        lv_obj_t *w = row(r, 54 + i * 56, 964); lv_obj_set_height(w, 54);
        text(w, &hx_f16, C_TEXT, 0, 16, S[i][0]);
        for (int j = 1; j < 3; j++) { float s = (float)atof(S[i][j]); text(w, &hx_mono16, snr_color(s), hx[j], 16, S[i][j]); }
        if (i == 1) { lv_obj_t *t = chip(w, 840, 12, "weakest", C_BAD, false); (void)t; }
    }
    wrap(r, &hx_f14, C_SOFT, 0, 180, 950, "Answered in 2.4 s. The weakest link is Folsom Lake to Auburn Ridge "
         "(-11.0 dB out). SF9 stops working near -12.5 dB.");
    text(r, &hx_mono12, C_MUTE, 0, 240, "A trace goes along exactly this route and back. Repeaters on the route see it; nothing else changes.");
}

// ---------------- shell ----------------
static void tab_style(void) {
    for (int i = 0; i < RX_TABS; i++) {
        bool on = i == g_cur;
        lv_obj_set_style_bg_color(g_tab[i], on ? C_ACC : C_CARD, 0);
        lv_obj_set_style_border_color(g_tab[i], on ? C_ACC : C_LINE, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(g_tab[i], 0), on ? C_ON_ACC : C_SOFT, 0);
        show_if(g_body[i], on);
    }
}
static void tab_cb(lv_event_t *e) { g_cur = (int)(intptr_t)lv_event_get_user_data(e); tab_style(); }

void reachpg_build(lv_obj_t *scr) {
    g_ov = lv_obj_create(scr);
    lv_obj_set_size(g_ov, 1024, 600); lv_obj_set_pos(g_ov, 0, 0);
    lv_obj_set_style_bg_color(g_ov, C_BG, 0); lv_obj_set_style_border_width(g_ov, 0, 0); lv_obj_set_style_radius(g_ov, 0, 0);
    lv_obj_remove_flag(g_ov, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_style_pad_all(g_ov, 0, 0);
    lv_obj_add_flag(g_ov, LV_OBJ_FLAG_HIDDEN);
    text(g_ov, &hx_ox24, C_ACC, 20, 14, "REACH");
    text(g_ov, &hx_f16, C_TEXT, 128, 18, "Where your packets go");
    g_sub = text(g_ov, &hx_mono12, C_DIM, 20, 50, ""); one_line(g_sub, 800);
    button(g_ov, 852, 14, 152, 48, "Close", [](lv_event_t *) { lv_obj_add_flag(g_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);
    static const char *const T[RX_TABS] = { "Follow a packet", "Test a node", "Who hears you", "Sent log", "Trace" };
    static const int TW[RX_TABS] = { 220, 196, 210, 170, 148 };
    int x = 20;
    for (int i = 0; i < RX_TABS; i++) {
        g_tab[i] = button(g_ov, x, 74, TW[i], 48, T[i], tab_cb, (void *)(intptr_t)i, false);
        x += TW[i] + 10;
        g_body[i] = plain(g_ov, 0, TOP, 1024, CH);
    }
    build_follow(g_body[0]); build_test(g_body[1]); build_hears(g_body[2]); build_sent(g_body[3]); build_trace(g_body[4]);
}

void reachpg_open(int tab) {
    if (tab < 0 || tab >= RX_TABS) tab = 0;
    g_cur = tab;
    set_text_if(g_sub, g_server ? "SERVER scope.sacmesh.org (from the Region page) \xC2\xB7 plus what this console hears"
                                : "NO SERVER SET \xC2\xB7 only what this console hears. Set one on the Region page.");
    tab_style();
    lv_obj_remove_flag(g_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(g_ov, -1);
}
