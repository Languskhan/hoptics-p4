#include "ui_int.h"
#include "esp_heap_caps.h"
#include "ui_fieldtest.h"   // [FT]

// ================= RADIO page: gauges, live radio settings, RF activity strip, SNR bars, packet log =================

// ---- gauges ----
typedef struct { lv_obj_t *arc, *glow, *val, *unit, *foot, *foot2; } gauge_t;
static gauge_t r_g[3];
static gauge_t gauge(lv_obj_t *pg, int x, const char *title) {
    gauge_t g;
    lv_obj_t *c = hud_card(pg, x, 10, 200, 160, title, true);
    const int S = 100, ax = (180 - S) / 2, ay = 16;
    lv_obj_t *arcs[2];
    for (int i = 0; i < 2; i++) {                                   // [0] soft glow under [1] the gauge (HUD themes only)
        lv_obj_t *a = lv_arc_create(c);
        int g3 = i ? 0 : 3;                                          // glow: 3 px larger all round, same centre
        lv_obj_set_size(a, S + 2 * g3, S + 2 * g3); lv_obj_set_pos(a, ax - g3, ay - g3); lv_obj_set_style_pad_all(a, 0, 0);
        lv_arc_set_rotation(a, 135); lv_arc_set_bg_angles(a, 0, 270); lv_arc_set_range(a, 0, 1000); lv_arc_set_value(a, 0);
        lv_obj_remove_style(a, NULL, LV_PART_KNOB); no_click(a);
        lv_obj_set_style_arc_width(a, i ? 8 : 14, LV_PART_MAIN); lv_obj_set_style_arc_width(a, i ? 8 : 14, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(a, C_LINE, LV_PART_MAIN); lv_obj_set_style_arc_opa(a, i ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_arc_color(a, C_ACC, LV_PART_INDICATOR); lv_obj_set_style_arc_opa(a, i ? LV_OPA_COVER : LV_OPA_20, LV_PART_INDICATOR);
        if (!i && !hx_th()->hud) lv_obj_add_flag(a, LV_OBJ_FLAG_HIDDEN);
        arcs[i] = a;
    }
    g.glow = arcs[0]; g.arc = arcs[1];
    // value and unit sit high in the ring: the opening is at the bottom, and the unit must fit inside the
    // arc's inner edge (about 70 px wide at that height) or the stroke cuts through it
    g.val = text(c, &hx_ox24, C_ACC, ax, ay + 19, "-");
    lv_obj_set_width(g.val, S); lv_obj_set_style_text_align(g.val, LV_TEXT_ALIGN_CENTER, 0);
    g.unit = text(c, &hx_mono12, C_DIM, ax, ay + 50, "");
    lv_obj_set_width(g.unit, S); lv_obj_set_style_text_align(g.unit, LV_TEXT_ALIGN_CENTER, 0);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *l = text(c, &hx_mono12, C_MUTE, 0, 108 + i * 15, "");
        one_line(l, 180); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        if (i) g.foot2 = l; else g.foot = l;
    }
    return g;
}
static void gauge_set(gauge_t *g, int v, lv_color_t col, const char *val, const char *unit, const char *foot, const char *foot2, lv_color_t c2) {
    v = v < 0 ? 0 : v > 1000 ? 1000 : v;
    if (lv_arc_get_value(g->arc) != v) { lv_arc_set_value(g->arc, v); lv_arc_set_value(g->glow, v); }
    if (!lv_color_eq(lv_obj_get_style_arc_color(g->arc, LV_PART_INDICATOR), col)) {
        lv_obj_set_style_arc_color(g->arc, col, LV_PART_INDICATOR); lv_obj_set_style_arc_color(g->glow, col, LV_PART_INDICATOR);
    }
    set_text_if(g->val, val); text_color_if(g->val, col); set_text_if(g->unit, unit);
    set_text_if(g->foot, foot); set_text_if(g->foot2, foot2); text_color_if(g->foot2, c2);
}

// ---- RF activity strip: one column per second, newest on the right ----
#define ACT_COLS 90
#define ACT_CW 6                       // column pitch (5 px cell + 1 px gap)
#define ACT_ROWS 10                    // row 0 = we transmitted, rows 1..9 = strongest SNR that second (3 dB per row)
#define ACT_W (ACT_COLS * ACT_CW)
#define ACT_H (ACT_ROWS * 6)
typedef struct { uint8_t n, tx; int8_t snr; } act_t;
static act_t r_act[ACT_COLS]; static int r_act_head;              // ring, r_act_head = next slot to write
static lv_obj_t *r_canvas; static uint16_t *r_px;                 // canvas buffer in PSRAM (64.8 KB)
static uint16_t c565(lv_color_t c) { return lv_color_to_u16(c); }
static void act_column(int col, const act_t *a) {                 // paint one column at screen column 'col'
    uint16_t bg = c565(C_CARD), cell = c565(hx_th()->light ? lv_color_mix(C_ACC, C_CARD, 28) : lv_color_mix(C_LINE, C_CARD, 140));
    uint16_t lvl[4] = {cell, c565(lv_color_mix(C_ACC, C_CARD, 120)), c565(lv_color_mix(C_ACC, C_CARD, 190)), c565(C_ACC)};
    uint16_t body[4] = {cell, c565(lv_color_mix(C_ACC, C_CARD, 55)), c565(lv_color_mix(C_ACC, C_CARD, 80)), c565(lv_color_mix(C_ACC, C_CARD, 110))};
    int top = -1, li = a->n >= 3 ? 3 : a->n;
    if (a->n) { int band = (12 - a->snr) / 3; top = 1 + (band < 0 ? 0 : band > ACT_ROWS - 2 ? ACT_ROWS - 2 : band); }
    for (int r = 0; r < ACT_ROWS; r++) {
        uint16_t c = r == 0 ? (a->tx ? c565(C_WARN) : cell) : (top < 0 || r < top) ? cell : r == top ? lvl[li] : body[li];
        for (int y = r * 6; y < r * 6 + 6; y++) {
            uint16_t *row = r_px + (size_t)y * ACT_W + col * ACT_CW;
            bool gap_y = y == r * 6 + 5;
            for (int x = 0; x < ACT_CW; x++) row[x] = (gap_y || x == ACT_CW - 1) ? bg : c;
        }
    }
}
static void act_redraw_all(void) {
    if (!r_px) return;
    for (int k = 0; k < ACT_COLS; k++) act_column(k, &r_act[(r_act_head + k) % ACT_COLS]);
    lv_obj_invalidate(r_canvas);
}
static void act_shift_in(const act_t *a) {
    if (!r_px) return;
    for (int y = 0; y < ACT_H; y++) { uint16_t *row = r_px + (size_t)y * ACT_W; memmove(row, row + ACT_CW, (ACT_W - ACT_CW) * 2); }
    act_column(ACT_COLS - 1, a);
    lv_obj_invalidate(r_canvas);
}

// ---- SNR of the last 40 received packets ----
#define SNR_N 40
#define SNR_TOP 12                     // dB at the top of the plot
#define SNR_BOT (-16)                  // dB at the bottom
#define SNR_Y 22
#define SNR_H 52
static lv_obj_t *r_bar[SNR_N];
static int snr_y(float s) { if (s > SNR_TOP) s = SNR_TOP; if (s < SNR_BOT) s = SNR_BOT; return SNR_Y + (int)((SNR_TOP - s) * SNR_H / (SNR_TOP - SNR_BOT) + 0.5f); }

// ---- packet log ----
// Every row is a full-width tap target (44 px) that opens the packet details. The row objects are built once and
// refilled in place. The packet a row shows is copied when the finger goes down, and the rows don't shift while a
// finger is on one, so a packet arriving mid-tap can't swap what opens.
#define LOG_N 4
#define LOG_Y 34                       // first row, below the title and column headings
#define LOG_RH 44                      // row height = minimum touch target
typedef struct { lv_obj_t *row, *t, *dir, *type, *route, *hops, *via, *rssi, *snr, *bar, *bytes, *go; } lrow_t;
static lrow_t r_log[LOG_N]; static hx_pkt_t r_logpk[LOG_N]; static int r_logn;
static hx_pkt_t r_press_pk; static int r_press_i = -1;
static bool r_log_pending;             // rows need a refill that waited for the finger to lift
static const int LX[] = {0, 84, 130, 222, 312, 360, 446, 524, 592, 792};   // time dir type route hops via rssi snr signal bytes
static void log_ev(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        if (i >= 0 && i < r_logn) { r_press_pk = r_logpk[i]; r_press_i = i; } else r_press_i = -1;
    } else if (code == LV_EVENT_CLICKED) {
        if (i == r_press_i) ui_reach_open_pkt(&r_press_pk);
        r_press_i = -1;
    } else r_press_i = -1;                                          // finger slid off the row
}
static bool log_pressed(void) {
    for (int i = 0; i < LOG_N; i++) if (lv_obj_has_state(r_log[i].row, LV_STATE_PRESSED)) return true;
    return false;
}

static lv_obj_t *r_set[3];
static uint32_t r_last_rx, r_last_tx, r_last_cap_ms; static bool r_have_last;

void build_radio(lv_obj_t *pg) {
    // row 1: gauges + radio settings
    r_g[0] = gauge(pg, 10, "NOISE FLOOR");
    r_g[1] = gauge(pg, 220, "AIRTIME \xC2\xB7 1 H");
    r_g[2] = gauge(pg, 430, "LINK QUALITY");
    lv_obj_t *rc = hud_card(pg, 640, 10, 278, 160, "RADIO", false);
    for (int i = 0; i < 3; i++) { r_set[i] = text(rc, &hx_mono14, C_TEXT, 0, 22 + i * 19, ""); lv_obj_set_width(r_set[i], 258); lv_label_set_long_mode(r_set[i], LV_LABEL_LONG_MODE_CLIP); }
    lv_obj_set_width(r_set[0], 230);
    lv_obj_t *ed = text(rc, &hx_f16, C_ACC, 240, 59, LV_SYMBOL_EDIT); no_click(ed);   // tap the settings to change them
    // the settings lines open the radio settings pop-up (presets, custom values)
    lv_obj_t *rs = lv_obj_create(rc); lv_obj_remove_style_all(rs); lv_obj_set_pos(rs, 0, 18); lv_obj_set_size(rs, 258, 62);
    lv_obj_add_flag(rs, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_style_bg_color(rs, C_ACC, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(rs, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_add_event_cb(rs, [](lv_event_t *) { radioset_open(); }, LV_EVENT_CLICKED, NULL);
    // Advert = flood advert across the mesh; Zero-hop = only nodes that hear us directly; Nearby = "who hears me"
    lv_obj_t *b[3] = { button(rc, 0, 86, 82, 44, "Advert", advert_cb, (void *)1, true),
                       button(rc, 88, 86, 82, 44, "Zero-hop", advert_cb, NULL, false),
                       button(rc, 176, 86, 82, 44, "Nearby", [](lv_event_t *) { ui_discover_open(); }, NULL, false) };
    for (int i = 0; i < 3; i++) lv_obj_set_style_text_font(lv_obj_get_child(b[i], 0), &hx_f14, 0);
    advert_btn_register(b[0], true); advert_btn_register(b[1], false);   // one wait covers both: both show it
    // [FT] field test: top right of the card, beside the title (40 px tall + 4 px touch margin all round)
    lv_obj_t *ft = button(rc, 258 - 108, -6, 108, 40, LV_SYMBOL_GPS " Field test", [](lv_event_t *) { ft_ui_open(); }, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(ft, 0), &hx_f14, 0); lv_obj_set_ext_click_area(ft, 4);

    // row 2: RF activity strip
    lv_obj_t *ac = hud_card(pg, 10, 180, 560, 120, "RF ACTIVITY \xC2\xB7 LAST 90 S", true);
    r_px = (uint16_t *)heap_caps_malloc((size_t)ACT_W * ACT_H * 2, MALLOC_CAP_SPIRAM);
    if (r_px) {
        r_canvas = lv_canvas_create(ac);
        lv_canvas_set_buffer(r_canvas, r_px, ACT_W, ACT_H, LV_COLOR_FORMAT_RGB565);
        lv_obj_set_pos(r_canvas, 0, 22); no_click(r_canvas);
        memset(r_act, 0, sizeof r_act); act_redraw_all();
    } else text(ac, &hx_f14, C_DIM, 0, 40, "Not enough memory for the activity strip");
    lv_obj_t *lg = text(ac, &hx_mono12, C_MUTE, 0, 84, "1 column = 1 s \xC2\xB7 higher = stronger \xC2\xB7 brighter = busier \xC2\xB7 amber = sent");
    one_line(lg, 540);

    // row 2: SNR bars around a 0 dB line, with the -7 dB "often fails" line dashed
    lv_obj_t *sc = hud_card(pg, 580, 180, 338, 120, "SNR \xC2\xB7 LAST 40 PACKETS", true);
    static lv_point_precise_t z[2], f[2];
    z[0].x = 0; z[1].x = SNR_N * 7; z[0].y = z[1].y = snr_y(0);
    f[0].x = 0; f[1].x = SNR_N * 7; f[0].y = f[1].y = snr_y(-7);
    lv_obj_t *zl = lv_line_create(sc); lv_line_set_points(zl, z, 2);
    lv_obj_set_style_line_color(zl, C_LINE, 0); lv_obj_set_style_line_width(zl, 1, 0); no_click(zl);
    for (int i = 0; i < SNR_N; i++) {
        lv_obj_t *b = lv_obj_create(sc);
        lv_obj_set_size(b, 5, 2); lv_obj_set_pos(b, i * 7, snr_y(0)); lv_obj_set_style_radius(b, 0, 0);
        lv_obj_set_style_border_width(b, 0, 0); lv_obj_set_style_bg_color(b, C_GOOD, 0); no_click(b);
        lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN); r_bar[i] = b;
    }
    lv_obj_t *fl = lv_line_create(sc); lv_line_set_points(fl, f, 2);
    lv_obj_set_style_line_color(fl, C_BAD, 0); lv_obj_set_style_line_width(fl, 1, 0); no_click(fl);
    lv_obj_set_style_line_dash_width(fl, 4, 0); lv_obj_set_style_line_dash_gap(fl, 3, 0);
    static const struct { int db; const char *t; } yl[3] = {{10, "+10"}, {0, "0"}, {-7, "-7"}};
    for (int i = 0; i < 3; i++) text(sc, &hx_mono12, i == 2 ? C_BAD : C_MUTE, SNR_N * 7 + 6, snr_y((float)yl[i].db) - 8, yl[i].t);
    lv_obj_t *ex = text(sc, &hx_f14, C_DIM, 0, 80, "Under the dashed line (-7 dB) = weak link");
    one_line(ex, 318);

    // row 3: packet log, fixed rows updated in place; tap a row for its details
    lv_obj_t *lc = hud_card(pg, 10, 308, 908, 232, "PACKET LOG", true);
    // Reach: where your packets go (the rail is full, so it opens from here and the Map page); 26 px tall above the column
    // headings, + 9 px touch margin all round (44 px)
    lv_obj_t *rb = button(lc, 908 - 22 - 120, -9, 120, 26, LV_SYMBOL_GPS " Reach", [](lv_event_t *) { reachpg_open(0); }, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(rb, 0), &hx_f14, 0); lv_obj_set_ext_click_area(rb, 9);
    lv_obj_t *hint = text(lc, &hx_mono12, C_MUTE, 0, 1, "tap a row for its path");
    lv_obj_align_to(hint, rb, LV_ALIGN_OUT_LEFT_MID, -12, 0);
    static const char *hd[10] = {"TIME", "DIR", "TYPE", "ROUTE", "HOPS", "VIA", "RSSI", "SNR", "SIGNAL", "BYTES"};
    for (int k = 0; k < 10; k++) text(lc, &hx_mono12, C_MUTE, LX[k] + 4, 18, hd[k]);
    const int RW = 908 - 2 - 20;                                       // card interior width
    for (int i = 0; i < LOG_N; i++) {
        lrow_t *r = &r_log[i];
        lv_obj_t *o = lv_obj_create(lc);
        lv_obj_set_pos(o, 0, LOG_Y + i * LOG_RH); lv_obj_set_size(o, RW, LOG_RH);
        lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_pad_all(o, 0, 0); lv_obj_set_style_radius(o, 4, 0);
        lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_border_side(o, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_color(o, C_LINE, 0); lv_obj_set_style_border_opa(o, i ? LV_OPA_60 : LV_OPA_TRANSP, 0);
        // pressed: accent tint inside an accent frame (an inset outline: a border would shift the row's text)
        lv_obj_set_style_bg_color(o, lv_color_mix(C_ACC, C_CARD, 60), LV_STATE_PRESSED); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_outline_width(o, 1, LV_STATE_PRESSED); lv_obj_set_style_outline_pad(o, -1, LV_STATE_PRESSED);
        lv_obj_set_style_outline_color(o, C_ACC, LV_STATE_PRESSED);
        lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(o, log_ev, LV_EVENT_PRESSED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(o, log_ev, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(o, log_ev, LV_EVENT_PRESS_LOST, (void *)(intptr_t)i);
        r->row = o;
        lv_obj_t **cols[8] = {&r->t, &r->dir, &r->type, &r->route, &r->hops, &r->rssi, &r->snr, &r->bytes};
        static const int ci[8] = {0, 1, 2, 3, 4, 6, 7, 9};
        for (int k = 0; k < 8; k++) { *cols[k] = text(o, &hx_mono14, k == 0 ? C_ACC : C_TEXT, LX[ci[k]] + 4, 12, ""); no_click(*cols[k]); }
        r->via = text(o, &hx_mono14, C_TEXT, LX[5] + 4, 10, "");
        lv_obj_set_style_border_width(r->via, 1, 0); lv_obj_set_style_border_color(r->via, C_LINE, 0);
        lv_obj_set_style_radius(r->via, 3, 0); lv_obj_set_style_pad_hor(r->via, 5, 0); lv_obj_set_style_pad_ver(r->via, 1, 0);
        no_click(r->via);
        r->bar = lv_obj_create(o);
        lv_obj_set_pos(r->bar, LX[8] + 4, 19); lv_obj_set_size(r->bar, 4, 6); lv_obj_set_style_radius(r->bar, 3, 0);
        lv_obj_set_style_border_width(r->bar, 0, 0); no_click(r->bar);
        r->go = text(o, &hx_f16, C_DIM, 0, 0, LV_SYMBOL_RIGHT);       // "opens something" cue
        lv_obj_align(r->go, LV_ALIGN_RIGHT_MID, -8, 0); no_click(r->go);
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    hx_status_t st; hx_get_status(&st);
    lv_label_set_text(r_log[0].type, st.radio_ok ? "Listening on SMF..." : "No radio: nothing to hear");
    lv_obj_add_flag(r_log[0].go, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(r_log[0].row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(r_log[0].row, LV_OBJ_FLAG_HIDDEN);
}

static void radio_log(const ui_ctx_t *c) {
    static const char *rt[4] = {"T-FLOOD", "FLOOD", "DIRECT", "T-DIRECT"};
    char b[24];
    if (log_pressed()) { r_log_pending = true; return; }           // never move rows under a finger
    r_log_pending = false;
    r_logn = c->pn < LOG_N ? c->pn : LOG_N;
    bool tappable = r_logn > 0;                                      // the "Listening..." line opens nothing
    if (tappable != lv_obj_has_flag(r_log[0].row, LV_OBJ_FLAG_CLICKABLE)) {
        if (tappable) lv_obj_add_flag(r_log[0].row, LV_OBJ_FLAG_CLICKABLE); else lv_obj_remove_flag(r_log[0].row, LV_OBJ_FLAG_CLICKABLE);
    }
    // a new packet shifts every row (~70 labels): invalidate the opaque log card once, or LVGL (more than 32 dirty
    // areas) redraws the whole screen for every packet heard
    static uint32_t last_t; static int last_n = -1;
    uint32_t nt = c->pn ? c->pk[0].t_ms : 0;
    if (nt != last_t || c->pn != last_n) { last_t = nt; last_n = c->pn; lv_obj_invalidate(lv_obj_get_parent(r_log[0].row)); }
    for (int i = 0; i < LOG_N; i++) {
        lrow_t *r = &r_log[i];
        if (i >= r_logn) { if (i || c->pn) lv_obj_add_flag(r->row, LV_OBJ_FLAG_HIDDEN); continue; }
        const hx_pkt_t *p = &c->pk[i];
        r_logpk[i] = *p;
        pkt_when(b, sizeof b, &c->st, ((uint32_t)c->now_ms - p->t_ms) / 1000);   // t_ms is a 32-bit ms clock
        set_text_if(r->t, b);
        set_text_if(r->dir, p->tx ? "TX" : "RX"); text_color_if(r->dir, p->tx ? C_WARN : C_GOOD);
        set_text_if(r->type, ptype_name(p->ptype)); set_text_if(r->route, rt[p->route & 3]);
        snprintf(b, sizeof b, "%u", p->hops); set_text_if(r->hops, b);
        set_text_if(r->via, p->via[0] ? p->via : "-");
        show_if(r->go, true);
        snprintf(b, sizeof b, "%u", p->len); set_text_if(r->bytes, b);
        if (p->tx) {
            set_text_if(r->rssi, "-"); set_text_if(r->snr, "-"); text_color_if(r->snr, C_DIM);
            lv_obj_add_flag(r->bar, LV_OBJ_FLAG_HIDDEN);
        } else {
            snprintf(b, sizeof b, "%.1f", p->rssi); set_text_if(r->rssi, b);
            snprintf(b, sizeof b, "%.1f", p->snr); set_text_if(r->snr, b);
            lv_color_t col = snr_color(p->snr); text_color_if(r->snr, col);
            float s = p->snr < SNR_BOT ? SNR_BOT : p->snr > SNR_TOP ? SNR_TOP : p->snr;
            int w = 4 + (int)((s - SNR_BOT) * 150 / (SNR_TOP - SNR_BOT));
            lv_obj_set_width(r->bar, w); bg_color_if(r->bar, col);
            show_if(r->bar, true);
        }
        show_if(r->row, true);
    }
}

static void radio_snr(const ui_ctx_t *c) {
    float v[SNR_N]; int n = 0;
    uint32_t nt = 0; bool have = false;
    for (int i = 0; i < c->pn && n < SNR_N; i++) if (!c->pk[i].tx) { if (!have) { nt = c->pk[i].t_ms; have = true; } v[n++] = c->pk[i].snr; }   // newest first
    static uint32_t last_t; static int last_n = -1;                      // a new packet moves all 40 bars: one invalidation
    if (nt != last_t || n != last_n) { last_t = nt; last_n = n; lv_obj_invalidate(lv_obj_get_parent(r_bar[0])); }
    for (int k = 0; k < SNR_N; k++) {
        int i = n - SNR_N + k;                                           // oldest on the left, newest on the right
        if (i < 0) { lv_obj_add_flag(r_bar[k], LV_OBJ_FLAG_HIDDEN); continue; }
        float s = v[n - 1 - i];
        int y0 = snr_y(0), y1 = snr_y(s);
        int top = y1 < y0 ? y1 : y0, h = y1 < y0 ? y0 - y1 : y1 - y0;
        if (h < 2) h = 2;
        lv_obj_set_pos(r_bar[k], k * 7, top); lv_obj_set_height(r_bar[k], h);
        bg_color_if(r_bar[k], snr_color(s));
        show_if(r_bar[k], true);
    }
}

void radio_tick(const ui_ctx_t *c) {
    const hx_status_t &st = c->st;
    // cheap history capture every second, visible or not: packets heard, strongest SNR, did we send
    if (c->second) {
        act_t a = {0, 0, -128};
        if (r_have_last) {
            uint32_t drx = st.rx - r_last_rx, dtx = st.tx - r_last_tx;
            a.n = (uint8_t)(drx > 255 ? 255 : drx); a.tx = dtx ? 1 : 0;
            float best = -100;
            for (int i = 0; i < c->pn; i++) {
                const hx_pkt_t *p = &c->pk[i];
                if ((int32_t)(p->t_ms - r_last_cap_ms) <= 0) break;     // newest first: older than the last capture
                if (!p->tx && p->snr > best) best = p->snr;
            }
            if (best > -100) a.snr = (int8_t)(best > 30 ? 30 : best < -30 ? -30 : best);
            else if (a.n) a.snr = -6;                                    // heard, but the packet left the history already
        }
        // next second starts after the newest packet seen (not after now_ms: a packet logged after the snapshot
        // but before now_ms was read would otherwise be skipped)
        if (c->pn) r_last_cap_ms = c->pk[0].t_ms; else if (!r_have_last) r_last_cap_ms = (uint32_t)c->now_ms;
        r_last_rx = st.rx; r_last_tx = st.tx; r_have_last = true;
        r_act[r_act_head] = a; r_act_head = (r_act_head + 1) % ACT_COLS;
    }
    if (s_page != P_RADIO) return;
    static bool was_cov; bool cov = ui_covered(), fresh = c->page_new || (was_cov && !cov);   // redraw all once uncovered
    was_cov = cov;
    if (cov) return;
    if (fresh) act_redraw_all(); else if (c->second) act_shift_in(&r_act[(r_act_head + ACT_COLS - 1) % ACT_COLS]);
    if (c->changed || fresh || r_log_pending || (c->second && !st.clock_set)) radio_log(c);
    if (c->changed || fresh) radio_snr(c);
    if (!c->second && !fresh) return;

    char v[24], u[32], f[64], f2[40];
    // noise floor, -130..-90 dBm
    bool noisy = s_ops.mins >= 10 && st.noise_floor && s_ops.nf_avg && st.noise_floor >= s_ops.nf_avg + 6;
    if (st.noise_floor) snprintf(v, sizeof v, "%d", st.noise_floor); else snprintf(v, sizeof v, "-");
    if (s_ops.nf_avg) snprintf(f2, sizeof f2, "usually %d dBm", s_ops.nf_avg); else snprintf(f2, sizeof f2, "learning what is normal");
    gauge_set(&r_g[0], st.noise_floor ? (st.noise_floor + 130) * 25 : 0, !st.noise_floor ? C_MUTE : noisy ? C_WARN : C_ACC, v, "dBm",
              "range -130 \xE2\x80\xA6 -90", f2, C_MUTE);
    // my airtime in the last hour, on a 0..10 % scale
    uint32_t ws = st.window_s < 600 ? 600 : st.window_s;                                    // >= 10 min window: no boot spike
    float pct = st.airtime_1h_ms / (ws * 10.0f);
    snprintf(v, sizeof v, pct < 1 ? "%.2f" : "%.1f", pct);
    if (ws >= 3540) snprintf(u, sizeof u, "%% of 1h"); else snprintf(u, sizeof u, "%% of %lum", (unsigned long)((ws + 59) / 60));   // fits inside the ring
    // channel busy over the last minute (our TX + packets heard), Meshtastic's "channel utilization": busy 25 %, very busy 40 %
    uint32_t busy = (uint32_t)((uint64_t)st.chan_busy_ms * 100 / (st.chan_window_ms < 60000 ? 60000 : st.chan_window_ms));   // full minute after boot
    if (busy > 100) busy = 100;
    snprintf(f2, sizeof f2, "busy %lu %% \xC2\xB7 1 min", (unsigned long)busy);
    gauge_set(&r_g[1], (int)(pct * 100), pct > 10 ? C_BAD : pct > 5 ? C_WARN : C_GOOD, v, u, "my TX \xC2\xB7 scale 0-10 %", f2,
              busy >= 40 ? C_BAD : busy >= 25 ? C_WARN : C_MUTE);
    // link quality: share of received frames that decoded
    uint32_t tot = st.rx + st.rx_err;
    int q = tot ? (int)((uint64_t)st.rx * 1000 / tot) : 0;
    if (tot) snprintf(v, sizeof v, "%d", (q + 5) / 10); else snprintf(v, sizeof v, "-");
    snprintf(f, sizeof f, "%lu rx \xC2\xB7 %lu failed", (unsigned long)st.rx, (unsigned long)st.rx_err);
    snprintf(f2, sizeof f2, "weak %lu \xC2\xB7 strong %lu", (unsigned long)st.rx_err_weak, (unsigned long)st.rx_err_strong);
    gauge_set(&r_g[2], q, !tot ? C_MUTE : q >= 900 ? C_GOOD : q >= 700 ? C_WARN : C_BAD, v, "% decoded", f, f2, C_MUTE);
    // live settings
    snprintf(f, sizeof f, "%s %.3f MHz", st.preset < HX_PRESET_N ? HX_PRESETS[st.preset].tag : "CUSTOM", st.freq); set_text_if(r_set[0], f);
    snprintf(f, sizeof f, "BW %.1f kHz  SF %u  CR 4/%u", st.bw, st.sf, st.cr); set_text_if(r_set[1], f);
    snprintf(f, sizeof f, "TX %d dBm  %u-byte hash", st.tx_power, (unsigned)(st.path_hash ? st.path_hash : 2)); set_text_if(r_set[2], f);
}
