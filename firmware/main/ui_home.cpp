#include "ui_int.h"
#include "map.h"
#include "net.h"
#include "mqtt_obs.h"

// ---- small local helpers ----
static void dur(char *o, size_t n, uint32_t s) {
    if (s < 90) snprintf(o, n, "%lu s", (unsigned long)s);
    else if (s < 5400) snprintf(o, n, "%lu min", (unsigned long)(s / 60));
    else if (s < 172800) snprintf(o, n, "%lu h", (unsigned long)(s / 3600));
    else snprintf(o, n, "%lu d", (unsigned long)(s / 86400));
}
// First 'maxcp' characters of a (clean, UTF-8) name, never splitting a character
static void short_name(char *o, size_t n, const char *s, int maxcp) {
    size_t i = 0, k = 0; int cp = 0;
    while (s[i] && cp < maxcp) {
        unsigned char c = (unsigned char)s[i];
        size_t l = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        size_t j = 0; while (j < l && s[i + j]) j++;
        if (j < l || k + l + 1 > n) break;
        memcpy(o + k, s + i, l); k += l; i += l; cp++;
    }
    o[k] = 0;
}

// ================= HOME: ops overview =================
// ---- KPI cards with per-minute sparklines (30 points = last 30 minutes) ----
#define SPARK_N 30
typedef struct { lv_obj_t *val, *unit, *sub, *chart; lv_chart_series_t *ser; int pts; } kpi_t;   // pts: minutes pushed (capped)
static kpi_t h_k[5];
static lv_obj_t *h_up_dot[MQTT_SLOTS], *h_up_name[MQTT_SLOTS], *h_up_st[MQTT_SLOTS], *h_up_foot;
static uint32_t h_up_since[MQTT_SLOTS];          // our uptime (s) when we first saw each uplink connected, 0 = not connected

// ---- attention ----
static lv_obj_t *h_att, *h_att_btn[3], *h_att_bar[3], *h_att_tag[3], *h_att_title[3], *h_att_sub[3], *h_att_foot; static int h_att_shown = -1;
// ---- radar ----
// Radar dot colour by node type (Hoptics Scope's scheme): repeater cyan (the theme accent), companion violet,
// room pink, sensor lime. The night theme keeps everything in its own palette.
static lv_color_t type_col(uint8_t type) {
    if (hx_th()->night) return C_ACC;
    if (hx_th()->light) switch (type) { case 2: return C_ACC; case 3: return lv_color_hex(0xB0207A); case 4: return lv_color_hex(0x4D7A00); default: return lv_color_hex(0x6D3BE0); }
    switch (type) { case 2: return C_ACC; case 3: return lv_color_hex(0xFF7AD9); case 4: return lv_color_hex(0xC8F25C); default: return lv_color_hex(0xB98CFF); }
}
#define H_DOTS 80
#define H_LBLS 6
#define RAD_R 180
#define RAD_CX 200
#define RAD_CY 226
static lv_obj_t *h_radar, *h_dot[H_DOTS], *h_lbl[H_LBLS], *h_me, *h_rlbl, *h_ring_l[3], *h_sweep; static int h_rk;
// ---- fleet + live traffic ----
#define H_FROWS 4
typedef struct { lv_obj_t *row, *arc, *ico, *name, *sub, *st; } hrow_t;
static lv_obj_t *h_fleet, *h_fhdr, *h_fempty; static hrow_t h_fr[H_FROWS]; static int h_fit = H_FROWS;
static lv_obj_t *h_lt_t[3], *h_lt_type[3], *h_lt_rest[3], *h_lt_snr[3];

static lv_obj_t *kpi_build(lv_obj_t *pg, int i, const char *title, lv_color_t spark) {
    lv_obj_t *t = hud_card(pg, 10 + i * 184, 10, 172, 104, title, true);
    kpi_t *k = &h_k[i];
    if (i == 4) return t;                                        // uplinks: built by the caller
    lv_obj_t *row = lv_obj_create(t);                            // value + unit side by side, baseline-ish
    lv_obj_set_pos(row, 0, 14); lv_obj_set_size(row, 152, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(row, 0, 0); lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(row, 5, 0); no_click(row);
    k->val = lv_label_create(row); lv_obj_set_style_text_font(k->val, &hx_ox32, 0); lv_obj_set_style_text_color(k->val, C_ACC, 0); lv_label_set_text(k->val, "-");
    k->unit = lv_label_create(row); lv_obj_set_style_text_font(k->unit, &hx_f14, 0); lv_obj_set_style_text_color(k->unit, C_DIM, 0);
    lv_obj_set_style_pad_bottom(k->unit, 5, 0); lv_label_set_text(k->unit, "");
    k->sub = text(t, &hx_mono12, C_MUTE, 0, 48, ""); one_line(k->sub, 152);
    lv_obj_t *c = lv_chart_create(t);
    lv_obj_set_pos(c, 0, 64); lv_obj_set_size(c, 152, 20);
    lv_chart_set_type(c, LV_CHART_TYPE_LINE); lv_chart_set_point_count(c, SPARK_N); lv_chart_set_div_line_count(c, 0, 0);
    lv_chart_set_update_mode(c, LV_CHART_UPDATE_MODE_SHIFT);
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(c, 0, 0); lv_obj_set_style_pad_all(c, 1, 0);
    lv_obj_set_style_size(c, 0, 0, LV_PART_INDICATOR); lv_obj_set_style_line_width(c, 2, LV_PART_ITEMS); no_click(c);
    k->chart = c; k->ser = lv_chart_add_series(c, spark, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(c, k->ser, LV_CHART_POINT_NONE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);                      // one point is a lone dot, not a trend: shown from two
    return t;
}
// Push one minute's value and fit the y range to what is on screen (counts start at zero; others are centred)
static void spark_push(kpi_t *k, int32_t v, int32_t min_span, bool from_zero) {
    lv_chart_set_next_value(k->chart, k->ser, v);
    if (v != LV_CHART_POINT_NONE && k->pts < 2) { k->pts++; show_if(k->chart, k->pts >= 2); }
    int32_t *y = lv_chart_get_series_y_array(k->chart, k->ser);
    int32_t lo = INT32_MAX, hi = INT32_MIN;
    for (int i = 0; i < SPARK_N; i++) if (y[i] != LV_CHART_POINT_NONE) { if (y[i] < lo) lo = y[i]; if (y[i] > hi) hi = y[i]; }
    if (lo > hi) return;
    if (from_zero && lo > 0) lo = 0;
    if (hi - lo < min_span) { if (from_zero) hi = lo + min_span; else { int32_t m = lo + (hi - lo) / 2; lo = m - min_span / 2; hi = lo + min_span; } }
    lv_chart_set_axis_range(k->chart, LV_CHART_AXIS_PRIMARY_Y, lo, hi + (hi - lo) / 8);
}

static void sweep_cb(lv_timer_t *) {                             // a short bright arc running around the outer ring
    static int a;
    if (s_page != P_HOME || !h_sweep || ui_covered()) return;
    if (prefs()->calm) { show_if(h_sweep, false); return; }        // Options > Animations: reduced
    show_if(h_sweep, true);
    a = (a + 6) % 360;
    lv_arc_set_angles(h_sweep, a, (a + 40) % 360);
}

void build_home(lv_obj_t *pg) {
    bool hud = hx_th()->hud;
    // ---- KPI row ----
    kpi_build(pg, 0, "PACKETS", C_ACC);
    kpi_build(pg, 1, "REPEATERS", C_GOOD);
    kpi_build(pg, 2, "NOISE", C_ACC);
    kpi_build(pg, 3, "MY AIRTIME", C_WARN);
    lv_obj_t *uc = kpi_build(pg, 4, "UPLINKS", C_ACC);
    for (int i = 0; i < MQTT_SLOTS; i++) {
        lv_obj_t *d = lv_obj_create(uc);
        lv_obj_set_size(d, 8, 8); lv_obj_set_pos(d, 0, 23 + i * 20); lv_obj_set_style_radius(d, 4, 0);
        lv_obj_set_style_border_width(d, 0, 0); lv_obj_set_style_bg_color(d, C_MUTE, 0); no_click(d); h_up_dot[i] = d;
        h_up_name[i] = text(uc, &hx_f14, C_TEXT, 14, 18 + i * 20, i ? "Custom" : "LetsMesh");
        one_line(h_up_name[i], 84);
        h_up_st[i] = text(uc, &hx_mono12, C_MUTE, 0, 20 + i * 20, ""); lv_obj_align(h_up_st[i], LV_ALIGN_TOP_RIGHT, 0, 20 + i * 20);
    }
    h_up_foot = text(uc, &hx_mono12, C_MUTE, 0, 66, ""); one_line(h_up_foot, 152);

    // ---- radar: contacts with a position, around you (tap for the map) ----
    lv_obj_t *r = h_radar = box(pg, 10, 124, 400, 414, C_CARD);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);                     // opaque: the sweep redraws parts of it 10x a second
    lv_obj_set_style_radius(r, 4, 0); lv_obj_set_style_pad_all(r, 0, 0);
    hx_hud_corners(r);
    lv_obj_add_event_cb(r, goto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)P_MAP);
    lv_obj_set_style_border_color(r, C_ACC, LV_STATE_PRESSED);          // tap feedback
    card_title(r, 12, 10, "AROUND YOU");
    h_rlbl = text(r, &hx_mono12, C_DIM, 0, 0, ""); lv_obj_align(h_rlbl, LV_ALIGN_TOP_RIGHT, -12, 12);
    lv_obj_t *sc = lv_scale_create(r);                           // outer ring + tick marks, drawn once
    lv_obj_set_size(sc, 2 * RAD_R, 2 * RAD_R); lv_obj_set_pos(sc, RAD_CX - RAD_R, RAD_CY - RAD_R);
    lv_scale_set_mode(sc, LV_SCALE_MODE_ROUND_INNER); lv_scale_set_angle_range(sc, 360); lv_scale_set_rotation(sc, 270);
    lv_scale_set_range(sc, 0, 72); lv_scale_set_total_tick_count(sc, 73); lv_scale_set_major_tick_every(sc, 6);
    lv_scale_set_label_show(sc, false);
    lv_obj_set_style_pad_all(sc, 0, 0); lv_obj_set_style_bg_opa(sc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_arc_color(sc, C_LINE, LV_PART_MAIN); lv_obj_set_style_arc_width(sc, 1, LV_PART_MAIN);
    lv_obj_set_style_line_color(sc, C_LINE, LV_PART_ITEMS); lv_obj_set_style_line_width(sc, 1, LV_PART_ITEMS); lv_obj_set_style_length(sc, 4, LV_PART_ITEMS);
    lv_obj_set_style_line_color(sc, hud ? C_ACC : C_LINE, LV_PART_INDICATOR); lv_obj_set_style_line_width(sc, 2, LV_PART_INDICATOR);
    lv_obj_set_style_line_opa(sc, LV_OPA_60, LV_PART_INDICATOR); lv_obj_set_style_length(sc, 9, LV_PART_INDICATOR);
    no_click(sc);
    for (int k = 1; k <= 2; k++) {                                   // inner rings at 1/3 and 2/3
        int rr = RAD_R * k / 3;
        lv_obj_t *c = lv_obj_create(r);
        lv_obj_set_size(c, rr * 2, rr * 2); lv_obj_set_pos(c, RAD_CX - rr, RAD_CY - rr);
        lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(c, C_LINE, 0); lv_obj_set_style_border_width(c, 1, 0); no_click(c);
    }
    static lv_point_precise_t hx[2] = {{RAD_CX - RAD_R + 10, RAD_CY}, {RAD_CX + RAD_R - 10, RAD_CY}};
    static lv_point_precise_t vy[2] = {{RAD_CX, RAD_CY - RAD_R + 10}, {RAD_CX, RAD_CY + RAD_R - 10}};
    for (int k = 0; k < 2; k++) {                                    // cross-hair
        lv_obj_t *l = lv_line_create(r); lv_line_set_points(l, k ? vy : hx, 2);
        lv_obj_set_style_line_color(l, C_LINE, 0); lv_obj_set_style_line_width(l, 1, 0); lv_obj_set_style_line_opa(l, LV_OPA_60, 0); no_click(l);
    }
    for (int k = 0; k < 3; k++) h_ring_l[k] = text(r, &hx_mono12, C_MUTE, RAD_CX + 5, RAD_CY - RAD_R * (k + 1) / 3 + 3 + (k == 2 ? 8 : 0), "");
    if (hud) {                                                       // optional sweep: only a small arc band is redrawn per step
        h_sweep = lv_arc_create(r);
        lv_obj_set_size(h_sweep, 2 * RAD_R - 4, 2 * RAD_R - 4); lv_obj_set_pos(h_sweep, RAD_CX - RAD_R + 2, RAD_CY - RAD_R + 2);
        lv_obj_remove_style(h_sweep, NULL, LV_PART_KNOB); no_click(h_sweep);
        lv_obj_set_style_arc_opa(h_sweep, LV_OPA_TRANSP, LV_PART_MAIN); lv_obj_set_style_pad_all(h_sweep, 0, 0);
        lv_obj_set_style_arc_width(h_sweep, 3, LV_PART_INDICATOR); lv_obj_set_style_arc_color(h_sweep, C_ACC, LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(h_sweep, LV_OPA_50, LV_PART_INDICATOR); lv_obj_set_style_arc_rounded(h_sweep, false, LV_PART_INDICATOR);
        lv_arc_set_bg_angles(h_sweep, 0, 360); lv_arc_set_angles(h_sweep, 0, 40);
        lv_timer_create(sweep_cb, 100, NULL);
    }
    for (int i = 0; i < H_DOTS; i++) {
        lv_obj_t *d = lv_obj_create(r);
        lv_obj_set_size(d, 8, 8); lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_border_width(d, 0, 0);
        lv_obj_set_style_outline_pad(d, 2, 0); lv_obj_set_style_outline_width(d, 0, 0); lv_obj_set_style_bg_color(d, C_FAINT, 0);
        no_click(d); lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN); h_dot[i] = d;
    }
    for (int i = 0; i < H_LBLS; i++) { h_lbl[i] = text(r, &hx_mono12, C_TEXT, 0, 0, ""); lv_obj_add_flag(h_lbl[i], LV_OBJ_FLAG_HIDDEN); }
    if (hud) {                                                       // soft glow under our own position, drawn once
        lv_obj_t *g = lv_obj_create(r);
        lv_obj_set_size(g, 26, 26); lv_obj_set_pos(g, RAD_CX - 13, RAD_CY - 13); lv_obj_set_style_radius(g, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(g, 0, 0); lv_obj_set_style_bg_color(g, C_ACC, 0); lv_obj_set_style_bg_opa(g, LV_OPA_20, 0); no_click(g);
    }
    h_me = lv_obj_create(r);
    lv_obj_set_size(h_me, 12, 12); lv_obj_set_pos(h_me, RAD_CX - 6, RAD_CY - 6); lv_obj_set_style_radius(h_me, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(h_me, C_ACC, 0); lv_obj_set_style_border_color(h_me, C_TEXT, 0); lv_obj_set_style_border_width(h_me, 2, 0); no_click(h_me);
    lv_obj_t *op = text(r, &hx_mono12, C_MUTE, 0, 0, "tap for map"); lv_obj_align(op, LV_ALIGN_BOTTOM_RIGHT, -12, -8);
    if (!hx_th()->night) {                                          // legend for the type colours, in the corner outside the rings
        static const struct { uint8_t type; const char *t; int x, y; } LG[] = {{2, "RPT", 12, 378}, {3, "ROOM", 58, 378}, {1, "COMP", 12, 394}, {4, "SENS", 58, 394}};
        for (const auto &g : LG) {
            lv_obj_t *d = lv_obj_create(r); lv_obj_set_size(d, 7, 7); lv_obj_set_pos(d, g.x, g.y + 4);
            lv_obj_set_style_radius(d, (g.type == 3 || g.type == 4) ? 2 : LV_RADIUS_CIRCLE, 0); lv_obj_set_style_border_width(d, 0, 0);
            lv_obj_set_style_bg_color(d, type_col(g.type), 0); no_click(d);
            text(r, &hx_mono12, C_MUTE, g.x + 10, g.y, g.t);
        }
    }

    // ---- needs attention (height follows how many items there are) ----
    h_att = hud_card(pg, 420, 124, 498, 60, "NEEDS ATTENTION", true);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = lv_button_create(h_att);
        lv_obj_set_pos(b, 0, 24 + i * 50); lv_obj_set_size(b, 478, 46);
        lv_obj_set_style_bg_color(b, C_BG, 0); lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_radius(b, 3, 0); lv_obj_set_style_border_width(b, 0, 0); lv_obj_set_style_pad_all(b, 0, 0);
        h_att_bar[i] = lv_obj_create(b);
        lv_obj_set_pos(h_att_bar[i], 0, 0); lv_obj_set_size(h_att_bar[i], 3, 46); lv_obj_set_style_radius(h_att_bar[i], 0, 0);
        lv_obj_set_style_border_width(h_att_bar[i], 0, 0); no_click(h_att_bar[i]);
        h_att_tag[i] = text(b, &hx_mono12, C_BAD, 12, 15, ""); lv_obj_set_width(h_att_tag[i], 92); lv_label_set_long_mode(h_att_tag[i], LV_LABEL_LONG_MODE_CLIP);
        h_att_title[i] = text(b, &hx_f16, C_TEXT, 110, 4, ""); one_line(h_att_title[i], 360);
        h_att_sub[i] = text(b, &hx_f14, C_DIM, 110, 25, ""); one_line(h_att_sub[i], 360);
        lv_obj_add_event_cb(b, attn_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
        h_att_btn[i] = b;
    }
    h_att_foot = text(h_att, &hx_f14, C_MUTE, 0, 24, "");
    lv_obj_add_flag(h_att_foot, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(h_att_foot, 16);
    lv_obj_add_event_cb(h_att_foot, goto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)P_ALERTS);
    lv_obj_set_style_text_color(h_att_foot, C_TEXT, LV_STATE_PRESSED);   // tap feedback (the normal colour is set per tick)
    one_line(h_att_foot, 478);

    // ---- my fleet + live traffic ----
    h_fleet = hud_card(pg, 420, 194, 498, 344, NULL, true);
    h_fhdr = card_title(h_fleet, 0, 0, "MY FLEET");
    for (int i = 0; i < H_FROWS; i++) {
        hrow_t *w = &h_fr[i];
        lv_obj_t *o = lv_obj_create(h_fleet);
        lv_obj_set_pos(o, 0, 24 + i * 46); lv_obj_set_size(o, 478, 44);
        lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0); lv_obj_set_style_pad_all(o, 0, 0); no_click(o);
        w->row = o;
        w->arc = lv_arc_create(o);                                   // status ring: full ring coloured by status
        lv_obj_set_size(w->arc, 36, 36); lv_obj_set_pos(w->arc, 0, 4);
        lv_arc_set_bg_angles(w->arc, 0, 360); lv_arc_set_angles(w->arc, 0, 360);
        lv_obj_remove_style(w->arc, NULL, LV_PART_KNOB); no_click(w->arc); lv_obj_set_style_pad_all(w->arc, 0, 0);
        lv_obj_set_style_arc_width(w->arc, 4, LV_PART_MAIN); lv_obj_set_style_arc_width(w->arc, 4, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(w->arc, C_LINE, LV_PART_MAIN); lv_obj_set_style_arc_color(w->arc, C_GOOD, LV_PART_INDICATOR);
        w->ico = text(o, &hx_f14, C_GOOD, 0, 13, ""); lv_obj_set_width(w->ico, 36); lv_obj_set_style_text_align(w->ico, LV_TEXT_ALIGN_CENTER, 0);
        w->name = text(o, &hx_f16, C_TEXT, 48, 2, ""); one_line(w->name, 300);
        w->sub = text(o, &hx_f14, C_MUTE, 48, 23, ""); one_line(w->sub, 430);
        w->st = text(o, &hx_ox14, C_DIM, 0, 4, ""); lv_obj_align(w->st, LV_ALIGN_TOP_RIGHT, 0, 4); lv_obj_set_style_text_letter_space(w->st, 1, 0);
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    h_fempty = text(h_fleet, &hx_f14, C_DIM, 0, 26, "No devices marked yet.\nOpen Fleet and tap Add next to your own repeaters and radios. They show up here with their status.");
    lv_obj_set_width(h_fempty, 478); lv_label_set_long_mode(h_fempty, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *lt = lv_obj_create(h_fleet);                           // live traffic stays at the bottom of the card
    lv_obj_set_size(lt, 478, 82); lv_obj_align(lt, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_opa(lt, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(lt, 0, 0); lv_obj_set_style_pad_all(lt, 0, 0); no_click(lt);
    card_title(lt, 0, 0, "LIVE TRAFFIC");
    for (int i = 0; i < 3; i++) {
        int y = 22 + i * 20;
        h_lt_t[i] = text(lt, &hx_mono14, C_ACC, 0, y, "");
        h_lt_type[i] = text(lt, &hx_mono14, C_GOOD, 76, y, "");
        h_lt_rest[i] = text(lt, &hx_mono14, C_TEXT, 144, y, "");
        h_lt_snr[i] = text(lt, &hx_mono14, C_GOOD, 400, y, "");
    }
    hx_status_t st; hx_get_status(&st);
    lv_label_set_text(h_lt_type[0], st.radio_ok ? "Listening on SMF..." : "No radio: nothing to hear");
}

// ---- 1 Hz capture for the sparklines (runs even when Home is hidden: a few integer adds) ----
static void home_capture(const hx_status_t *st) {
    static int sec; static int32_t nfsum; static int nfcnt; static uint32_t at0; static bool have_at;
    if (st->noise_floor) { nfsum += st->noise_floor; nfcnt++; }
    if (!have_at) { at0 = st->airtime_ms; have_at = true; }
    if (++sec < 60) return;
    sec = 0;
    spark_push(&h_k[0], (int32_t)s_ops.ppm, 4, true);
    spark_push(&h_k[1], s_ops.rpt_heard, 4, true);
    spark_push(&h_k[2], nfcnt ? nfsum / nfcnt : LV_CHART_POINT_NONE, 6, false);
    spark_push(&h_k[3], (int32_t)((st->airtime_ms - at0) / 6), 50, true);   // 0.01 % of the minute
    nfsum = 0; nfcnt = 0; at0 = st->airtime_ms;
}

static void uplinks_render(const hx_status_t *st) {
    char b[64];
    net_status_t nst; net_get_status(&nst);
    mqtt_slot_state_t ms[MQTT_SLOTS]; uint32_t dropped; mqtt_obs_get_state(ms, &dropped);
    mqtt_cfg_t cfg; mqtt_obs_get_cfg(&cfg);
    // custom server name: the main part of its host name ("mqtts://mqtt.sacmesh.org:8883" -> "sacmesh")
    char nm[24] = "Custom"; const char *h = strstr(cfg.c_url, "://");
    if (h) {
        h += 3;
        if (!strncmp(h, "mqtt.", 5) || !strncmp(h, "www.", 4)) h = strchr(h, '.') + 1;
        size_t k = 0;
        while (h[k] && k < sizeof nm - 1 && ((h[k] >= 'a' && h[k] <= 'z') || (h[k] >= 'A' && h[k] <= 'Z') || (h[k] >= '0' && h[k] <= '9') || h[k] == '-')) { nm[k] = h[k]; k++; }
        if (k) nm[k] = 0;
    }
    set_text_if(h_up_name[1], nm);
    uint32_t drops = 0, up = UINT32_MAX;
    for (int i = 0; i < MQTT_SLOTS; i++) {
        lv_color_t c; const char *s; char down[24];
        if (!ms[i].enabled) { c = C_FAINT; s = "off"; }
        else if (!nst.connected) { c = C_WARN; s = "no Wi-Fi"; }
        else if (ms[i].connected) { c = C_GOOD; s = "up"; }
        else if (ms[i].down_s > 120) { c = C_BAD; char d[16]; dur(d, sizeof d, ms[i].down_s); snprintf(down, sizeof down, "down %s", d); s = down; }
        else { c = C_WARN; s = "joining"; }
        bg_color_if(h_up_dot[i], c); set_text_if(h_up_st[i], s); text_color_if(h_up_st[i], c);
        int32_t nw = 152 - 14 - 6 - lv_text_get_width(s, (uint32_t)strlen(s), &hx_mono12, 0);   // name stops before the status ("down 45 min")
        nw = nw > 84 ? 84 : nw < 30 ? 30 : nw;
        if (lv_obj_get_width(h_up_name[i]) != nw) lv_obj_set_width(h_up_name[i], nw);
        if (ms[i].enabled) drops += ms[i].drops;
        if (ms[i].enabled && ms[i].connected && h_up_since[i] && st->uptime_s - h_up_since[i] < up) up = st->uptime_s - h_up_since[i];
    }
    if (!nst.connected) snprintf(b, sizeof b, nst.enabled ? "Wi-Fi connecting" : "Wi-Fi is off");
    else if (!s_ops.up_on) snprintf(b, sizeof b, "no MQTT servers on");
    else if (up != UINT32_MAX) { char d[16]; dur(d, sizeof d, up); snprintf(b, sizeof b, "%lu drop%s \xC2\xB7 up %s", (unsigned long)drops, drops == 1 ? "" : "s", d); }
    else snprintf(b, sizeof b, "%lu drop%s", (unsigned long)drops, drops == 1 ? "" : "s");
    set_text_if(h_up_foot, b);
}

static void kpis_render(const hx_status_t *st) {
    char b[48];
    snprintf(b, sizeof b, "%lu", (unsigned long)s_ops.ppm); set_text_if(h_k[0].val, b); set_text_if(h_k[0].unit, "/min");
    if (s_ops.mins >= 5) snprintf(b, sizeof b, "avg %lu \xC2\xB7 %d min", (unsigned long)s_ops.ppm_avg, s_ops.mins); else snprintf(b, sizeof b, "last 60 s");
    set_text_if(h_k[0].sub, b);

    snprintf(b, sizeof b, "%d", st->clock_set ? s_ops.rpt_heard : s_ops.rpt_total); set_text_if(h_k[1].val, b);
    snprintf(b, sizeof b, st->clock_set ? "/%d" : "known", s_ops.rpt_total); set_text_if(h_k[1].unit, b);
    set_text_if(h_k[1].sub, st->clock_set ? "heard in last hour" : "waiting for clock");
    text_color_if(h_k[1].val, (st->clock_set && s_ops.rpt_total && !s_ops.rpt_heard) ? C_WARN : C_GOOD);

    bool noisy = s_ops.mins >= 10 && s_ops.nf && s_ops.nf_avg && s_ops.nf >= s_ops.nf_avg + 6;
    if (st->noise_floor) snprintf(b, sizeof b, "%d", st->noise_floor); else snprintf(b, sizeof b, "-");
    set_text_if(h_k[2].val, b); set_text_if(h_k[2].unit, "dBm"); text_color_if(h_k[2].val, noisy ? C_WARN : C_ACC);
    if (s_ops.nf_avg) snprintf(b, sizeof b, "usual %d", s_ops.nf_avg); else snprintf(b, sizeof b, "learning normal");
    set_text_if(h_k[2].sub, b);

    uint32_t ws = st->window_s < 600 ? 600 : st->window_s;          // >= 10 min window: no boot spike
    float pct = st->airtime_1h_ms / (ws * 10.0f);
    snprintf(b, sizeof b, pct < 1 ? "%.2f" : "%.1f", pct); set_text_if(h_k[3].val, b); set_text_if(h_k[3].unit, "%");
    text_color_if(h_k[3].val, pct > 10 ? C_BAD : pct > 5 ? C_WARN : C_ACC);
    if (ws >= 3540) snprintf(b, sizeof b, "airtime \xC2\xB7 1 h"); else snprintf(b, sizeof b, "airtime \xC2\xB7 %lu min", (unsigned long)((ws + 59) / 60));
    set_text_if(h_k[3].sub, b);
    uplinks_render(st);
}

static void attn_render(void) {
    char b[64];
    int n = s_attn_n < 3 ? s_attn_n : 3;
    for (int i = 0; i < 3; i++) {
        if (i >= n) { lv_obj_add_flag(h_att_btn[i], LV_OBJ_FLAG_HIDDEN); continue; }
        const attn_t *a = &s_attn[i];
        set_text_if(h_att_tag[i], a->tag); text_color_if(h_att_tag[i], a->c);
        set_text_if(h_att_title[i], a->title); set_text_if(h_att_sub[i], a->sub);
        bg_color_if(h_att_bar[i], a->c); bg_color_if(h_att_btn[i], lv_color_mix(a->c, C_CARD, 28));
        show_if(h_att_btn[i], true);
    }
    if (!s_attn_n) set_text_if(h_att_foot, "All normal. Nothing needs you right now.");
    else if (s_attn_n > 3) { snprintf(b, sizeof b, "+%d more \xC2\xB7 tap to see all", s_attn_n - 3); set_text_if(h_att_foot, b); }
    else set_text_if(h_att_foot, "Everything else normal \xC2\xB7 tap for the full list");
    text_color_if(h_att_foot, s_attn_n > 3 ? C_ACC : C_MUTE);
    if (n != h_att_shown) {                                          // resize the two right-hand cards (rare)
        h_att_shown = n;
        int ah = n ? 20 + 24 + n * 50 + 20 : 70;
        lv_obj_set_height(h_att, ah); lv_obj_set_y(h_att_foot, n ? 24 + n * 50 : 26);
        lv_obj_set_pos(h_fleet, 420, 124 + ah + 10); lv_obj_set_height(h_fleet, 414 - ah - 10);
        h_fit = (414 - ah - 10 - 20 - 24 - 84) / 46; if (h_fit > H_FROWS) h_fit = H_FROWS; if (h_fit < 0) h_fit = 0;
    }
}

static void fleet_render(void) {
    char b[96];
    int k = 0;
    for (int pass = 0; pass < 2; pass++)                             // problems first, then the order you marked them
        for (int i = 0; i < s_fv_n && k < h_fit; i++) {
            const fview_t *f = &s_fv[i];
            bool bad = lv_color_eq(f->c, C_BAD), quiet = lv_color_eq(f->c, C_WARN);
            if ((pass == 0) != bad) continue;
            hrow_t *w = &h_fr[k++];
            bool ok = !strcmp(f->st, "OK"), unk = !strcmp(f->st, "?");
            lv_color_t c = bad ? C_BAD : quiet ? C_WARN : ok ? C_GOOD : unk ? C_MUTE : C_ACC;
            set_text_if(w->name, f->name); set_text_if(w->sub, f->sub);
            size_t j = 0; for (; f->st[j] && j < sizeof b - 1; j++) b[j] = (f->st[j] >= 'a' && f->st[j] <= 'z') ? f->st[j] - 32 : f->st[j];
            b[j] = 0; set_text_if(w->st, b); text_color_if(w->st, c);
            if (!lv_color_eq(lv_obj_get_style_arc_color(w->arc, LV_PART_INDICATOR), c)) lv_obj_set_style_arc_color(w->arc, c, LV_PART_INDICATOR);
            set_text_if(w->ico, bad ? LV_SYMBOL_CLOSE : quiet ? LV_SYMBOL_WARNING : ok ? LV_SYMBOL_OK : unk ? "?" : ""); text_color_if(w->ico, c);
            show_if(w->row, true);
        }
    for (int i = k; i < H_FROWS; i++) lv_obj_add_flag(h_fr[i].row, LV_OBJ_FLAG_HIDDEN);
    show_if(h_fempty, !s_fv_n);
    if (!s_fv_n) snprintf(b, sizeof b, "MY FLEET");
    else if (s_fv_bad) snprintf(b, sizeof b, "MY FLEET \xC2\xB7 %d NEED%s YOU", s_fv_bad, s_fv_bad == 1 ? "S" : "");
    else if (s_fv_n > k) snprintf(b, sizeof b, "MY FLEET \xC2\xB7 %d NODES \xC2\xB7 %d MORE ON FLEET", s_fv_n, s_fv_n - k);
    else snprintf(b, sizeof b, "MY FLEET \xC2\xB7 %d NODE%s", s_fv_n, s_fv_n == 1 ? "" : "S");
    set_text_if(h_fhdr, b);
}

static int cmp_i32(const void *a, const void *b) { int32_t x = *(const int32_t *)a, y = *(const int32_t *)b; return (x > y) - (x < y); }
static void radar_render(const hx_status_t *st) {
    char b[64];
    // centre on our GPS fix, else on the median of positioned contacts (positions are unverified claims: a few
    // nodes advertising far-away spots must not drag the centre off the local mesh, as an average would)
    double la0 = 0, lo0 = 0; int np = 0;
    if (st->gps_fix) { la0 = st->lat; lo0 = st->lon; }
    else {
        EXT_RAM_BSS_ATTR static int32_t pla[HX_CONTACTS_MAX], plo[HX_CONTACTS_MAX];
        for (int i = 0; i < s_oc_n && np < HX_CONTACTS_MAX; i++) if (s_oc[i].lat || s_oc[i].lon) { pla[np] = s_oc[i].lat; plo[np] = s_oc[i].lon; np++; }
        if (np) { qsort(pla, np, sizeof pla[0], cmp_i32); qsort(plo, np, sizeof plo[0], cmp_i32); la0 = pla[np / 2] / 1e6; lo0 = plo[np / 2] / 1e6; }
    }
    static const int RK[] = {3, 6, 15, 30, 60, 150};                // outer ring in miles or km (Settings > Options); inner rings at 1/3 and 2/3
    double kx = cos(la0 * M_PI / 180) * 111.32;
    EXT_RAM_BSS_ATTR static float dist[HX_CONTACTS_MAX]; int nd = 0;
    for (int i = 0; i < s_oc_n; i++) if ((s_oc[i].lat || s_oc[i].lon) && (!st->clock_set || age_s(st, s_oc[i].last_heard) <= 86400)) {   // no clock yet: ages unknown, use all
        double dx = (s_oc[i].lon / 1e6 - lo0) * kx, dy = (s_oc[i].lat / 1e6 - la0) * 110.57;
        float d = (float)sqrt(dx * dx + dy * dy);
        int j = nd++; while (j > 0 && dist[j - 1] > d) { dist[j] = dist[j - 1]; j--; } dist[j] = d;   // keep sorted
    }
    double far = nd ? dist[(nd * 8) / 10 < nd ? (nd * 8) / 10 : nd - 1] : 0;
    const double kmu = prefs()->km ? 1.0 : 1.609344;                 // km in one shown unit
    far /= kmu;
    static int h_unit = -1; if (h_unit != prefs()->km) { h_unit = prefs()->km; h_rk = 0; }   // the unit changed: new ring labels
    int rk = RK[5]; for (int i = 0; i < 6; i++) if (far <= RK[i]) { rk = RK[i]; break; }
    if (rk != h_rk) {
        h_rk = rk;
        for (int k = 0; k < 3; k++) { if (k == 2) snprintf(b, sizeof b, "%d %s", rk, dist_unit()); else snprintf(b, sizeof b, "%d", rk * (k + 1) / 3); lv_label_set_text(h_ring_l[k], b); }
    }
    double scale = RAD_R / (rk * kmu);                          // px per km
    int k = 0, nl = 0, shown = 0;
    // When dots move (the contact order changes whenever a new advert arrives), each one invalidates its old and new
    // spot; past 32 areas LVGL redraws the whole screen. Invalidate the (opaque) radar card once instead.
    bool inv = false;
    for (int pass = 0; pass < 2; pass++)                             // fleet last so it draws on top
        for (int i = 0; i < s_oc_n && k < H_DOTS; i++) {
            const hx_contact_t *c = &s_oc[i];
            if (!c->lat && !c->lon) continue;
            int mi = mine_find(c->pub);
            bool mine = mi >= 0;
            if ((pass == 1) != mine) continue;
            double dx = (c->lon / 1e6 - lo0) * kx * scale, dy = (c->lat / 1e6 - la0) * 110.57 * scale;
            if (dx * dx + dy * dy > (RAD_R + 4.0) * (RAD_R + 4.0)) continue;
            uint32_t ag = age_s(st, (mine && s_mine_relay[mi] > c->last_heard) ? s_mine_relay[mi] : c->last_heard);
            bool recent = ag <= 3600, known = ag != UINT32_MAX;
            lv_color_t col = !mine ? (recent ? type_col(c->type) : lv_color_mix(type_col(c->type), C_CARD, 100))   // older than an hour: dimmed
                           : (infra(c->type) && known && ag > MINE_DOWN_S) ? C_BAD
                           : (infra(c->type) && known && ag > MINE_QUIET_S) ? C_WARN : (infra(c->type) && !known) ? C_MUTE : C_GOOD;
            int sz = mine ? 10 : infra(c->type) ? 8 : 6, x = RAD_CX + (int)dx, y = RAD_CY - (int)dy;
            int rad = (c->type == 3 || c->type == 4) ? 2 : LV_RADIUS_CIRCLE;   // rooms and sensors square, the rest round
            lv_obj_t *d = h_dot[k++]; shown++;
            if (!inv && (lv_obj_has_flag(d, LV_OBJ_FLAG_HIDDEN) || lv_obj_get_style_x(d, 0) != x - sz / 2 || lv_obj_get_style_y(d, 0) != y - sz / 2 ||
                         lv_obj_get_style_width(d, 0) != sz || !lv_color_eq(lv_obj_get_style_bg_color(d, 0), col))) { lv_obj_invalidate(h_radar); inv = true; }
            lv_obj_set_size(d, sz, sz); lv_obj_set_pos(d, x - sz / 2, y - sz / 2);
            if (lv_obj_get_style_radius(d, 0) != rad) { lv_obj_set_style_radius(d, rad, 0); if (!inv) { lv_obj_invalidate(h_radar); inv = true; } }
            bg_color_if(d, col);
            if (lv_obj_get_style_outline_width(d, 0) != (mine ? 2 : 0)) lv_obj_set_style_outline_width(d, mine ? 2 : 0, 0);
            if (mine && !lv_color_eq(lv_obj_get_style_outline_color(d, 0), col)) lv_obj_set_style_outline_color(d, col, 0);
            show_if(d, true);
            if (mine && nl < H_LBLS) {                               // short name next to your own nodes
                char nm[24]; short_name(nm, sizeof nm, c->name[0] ? c->name : "?", 6);
                lv_obj_t *l = h_lbl[nl++];
                set_text_if(l, nm);
                lv_obj_set_pos(l, x + 9 > 400 - 56 ? x - 56 : x + 9, y - 8);
                show_if(l, true);
            }
        }
    if (!inv && k < H_DOTS && !lv_obj_has_flag(h_dot[k], LV_OBJ_FLAG_HIDDEN)) lv_obj_invalidate(h_radar);   // fewer dots than before
    for (int i = k; i < H_DOTS; i++) lv_obj_add_flag(h_dot[i], LV_OBJ_FLAG_HIDDEN);
    for (int i = nl; i < H_LBLS; i++) lv_obj_add_flag(h_lbl[i], LV_OBJ_FLAG_HIDDEN);
    show_if(h_me, st->gps_fix);
    if (!shown && !st->gps_fix) snprintf(b, sizeof b, "NO POSITIONS YET");
    else snprintf(b, sizeof b, "%d NODES \xC2\xB7 %d %s \xC2\xB7 %s", shown, rk, prefs()->km ? "KM" : "MI", st->gps_fix ? "GPS LOCK" : "NO GPS FIX");
    set_text_if(h_rlbl, b);
}

static lv_color_t ptype_col(uint8_t t) {
    switch (t & 15) {
    case 4: return C_ACC;                                            // advert
    case 2: case 5: case 6: return C_WARN;                           // text, group text, group data
    case 0: case 1: case 3: case 8: case 9: return C_GOOD;           // request, response, ack, path, trace
    default: return C_DIM;
    }
}
static void home_packets(const hx_pkt_t *pk, int pn, const hx_status_t *st, uint64_t now_ms) {
    char b[64];
    for (int i = 0; i < 3; i++) {
        if (i >= pn) { if (i || pn) { set_text_if(h_lt_t[i], ""); set_text_if(h_lt_type[i], ""); set_text_if(h_lt_rest[i], ""); set_text_if(h_lt_snr[i], ""); } continue; }
        const hx_pkt_t *p = &pk[i];
        uint32_t age = ((uint32_t)now_ms - p->t_ms) / 1000;            // t_ms is a 32-bit ms clock
        if (st->clock_set) { time_t t = st->clock - age; struct tm tm; localtime_r(&t, &tm); prefs_time(b, sizeof b, "%H:%M:%S", &tm); }
        else snprintf(b, sizeof b, "-%lus", (unsigned long)age);
        set_text_if(h_lt_t[i], b);
        set_text_if(h_lt_type[i], ptype_name(p->ptype)); text_color_if(h_lt_type[i], p->tx ? C_WARN : ptype_col(p->ptype));
        if (p->tx) { set_text_if(h_lt_rest[i], "sent by this node"); set_text_if(h_lt_snr[i], ""); continue; }
        snprintf(b, sizeof b, "%2u hop%s via %-6s %4.0f dBm", p->hops, p->hops == 1 ? " " : "s", p->via[0] ? p->via : "-", p->rssi);
        set_text_if(h_lt_rest[i], b);
        snprintf(b, sizeof b, "SNR %.1f", p->snr); set_text_if(h_lt_snr[i], b);
        text_color_if(h_lt_snr[i], snr_color(p->snr));
    }
}

// ================= MAP extras: side drawer (Fleet / Packets) and attention banner =================
static lv_obj_t *m_kpi, *m_tab[2], *m_fleet, *m_fempty, *m_pk, *m_banner, *m_banner_l;
static frow_t m_fr[9]; static int m_tabsel;
static void map_tab_set(int sel) {
    m_tabsel = sel;
    for (int i = 0; i < 2; i++) {
        bool on = i == m_tabsel;
        lv_obj_set_style_border_color(m_tab[i], on ? C_ACC : C_LINE, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(m_tab[i], 0), on ? C_ACC : C_DIM, 0);
    }
    if (m_tabsel == 0) { lv_obj_remove_flag(m_fleet, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(m_pk, LV_OBJ_FLAG_HIDDEN); }
    else { lv_obj_add_flag(m_fleet, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(m_pk, LV_OBJ_FLAG_HIDDEN); }
}
static void map_tab_cb(lv_event_t *e) { map_tab_set((int)(intptr_t)lv_event_get_user_data(e)); }
void build_map_extras(lv_obj_t *pg) {
    int mw = CONTENT_W - MAP_DRAWER;
    lv_obj_t *d = box(pg, mw, 0, MAP_DRAWER, CONTENT_H, C_CARD);
    lv_obj_set_style_radius(d, 0, 0); lv_obj_set_style_border_side(d, LV_BORDER_SIDE_LEFT, 0); lv_obj_set_style_pad_all(d, 10, 0);
    card_title(d, 0, 0, "LIVE");
    m_kpi = text(d, &hx_mono12, C_SOFT, 0, 22, ""); lv_obj_set_width(m_kpi, 280);
    for (int i = 0; i < 2; i++) {
        m_tab[i] = button(d, i * 142, 58, 138, 44, i ? "PACKETS" : "FLEET", map_tab_cb, (void *)(intptr_t)i, false);
        lv_obj_set_style_bg_opa(m_tab[i], LV_OPA_TRANSP, 0); lv_obj_set_style_radius(m_tab[i], 0, 0);
        lv_obj_set_style_border_side(m_tab[i], LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_width(m_tab[i], 2, 0);
        lv_obj_set_style_bg_color(m_tab[i], C_FILL, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(m_tab[i], LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_t *l = lv_obj_get_child(m_tab[i], 0);
        lv_obj_set_style_text_font(l, &hx_ox14, 0); lv_obj_set_style_text_letter_space(l, 2, 0);
    }
    m_fleet = lv_obj_create(d);
    lv_obj_set_pos(m_fleet, 0, 112); lv_obj_set_size(m_fleet, 280, 416);
    lv_obj_set_style_bg_opa(m_fleet, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(m_fleet, 0, 0); lv_obj_set_style_pad_all(m_fleet, 0, 0); no_click(m_fleet);
    frows_build(m_fleet, m_fr, 9, 0, 280);
    m_fempty = text(m_fleet, &hx_f14, C_DIM, 0, 0, "No devices marked yet. Open Fleet and tap Add next to your own nodes.");
    lv_obj_set_width(m_fempty, 280); lv_label_set_long_mode(m_fempty, LV_LABEL_LONG_MODE_WRAP);
    m_pk = text(d, &hx_mono12, C_SOFT, 0, 112, "Listening on SMF...");
    lv_obj_set_size(m_pk, 280, 416); lv_label_set_long_mode(m_pk, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_line_space(m_pk, 3, 0);
    map_tab_set(0);
    m_banner = lv_button_create(pg);
    const int bw = mw - 24 - 150;                                    // clear of the attribution's right part
    lv_obj_set_pos(m_banner, 12, CONTENT_H - 48 - 36); lv_obj_set_size(m_banner, bw, 48);
    lv_obj_set_style_bg_color(m_banner, C_CARD, 0); lv_obj_set_style_bg_opa(m_banner, LV_OPA_COVER, 0);   // solid over the tiles
    lv_obj_set_style_shadow_width(m_banner, 0, 0);
    lv_obj_set_style_border_width(m_banner, 1, 0); lv_obj_set_style_radius(m_banner, 4, 0);
    m_banner_l = text(m_banner, &hx_f16, C_TEXT, 0, 0, ""); one_line(m_banner_l, bw - 32);
    lv_obj_align(m_banner_l, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_add_event_cb(m_banner, goto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)P_ALERTS);   // full list
    lv_obj_add_flag(m_banner, LV_OBJ_FLAG_HIDDEN);
}
// Contact labels give way to the attention banner: map.cpp asks before placing one (box in map view coordinates,
// which are the Map page's: the view sits at 0,0). False while the banner is hidden.
bool map_banner_busy(int x1, int y1, int x2, int y2) {
    if (!m_banner || lv_obj_has_flag(m_banner, LV_OBJ_FLAG_HIDDEN)) return false;
    int32_t bx = lv_obj_get_x(m_banner), by = lv_obj_get_y(m_banner);
    return x1 <= bx + lv_obj_get_width(m_banner) + 4 && x2 >= bx - 4 && y1 <= by + lv_obj_get_height(m_banner) + 4 && y2 >= by - 4;
}
static void map_extras_render(const hx_status_t *st) {
    char b[160];
    char nf[8]; if (st->noise_floor) snprintf(nf, sizeof nf, "%d", st->noise_floor); else snprintf(nf, sizeof nf, "-");   // 0 = not measured yet
    snprintf(b, sizeof b, "%lu pkt/min \xC2\xB7 %d/%d repeaters\nnoise %s dBm \xC2\xB7 uplinks %d/%d", (unsigned long)s_ops.ppm, s_ops.rpt_heard, s_ops.rpt_total,
             nf, s_ops.up_ok, s_ops.up_on);
    set_text_if(m_kpi, b);
    frows_fill(m_fr, 9, m_fempty);
    if (s_attn_n) {
        if (s_attn_n == 1) snprintf(b, sizeof b, "%s: %s", s_attn[0].tag, s_attn[0].title);
        else snprintf(b, sizeof b, "%d need attention \xC2\xB7 %s \xC2\xB7 %s", s_attn_n, s_attn[0].title, s_attn[1].title);
        set_text_if(m_banner_l, b);
        if (!lv_color_eq(lv_obj_get_style_border_color(m_banner, 0), s_attn[0].c)) lv_obj_set_style_border_color(m_banner, s_attn[0].c, 0);
        if (lv_obj_has_flag(m_banner, LV_OBJ_FLAG_HIDDEN)) { lv_obj_remove_flag(m_banner, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(m_banner, -1); }
    } else lv_obj_add_flag(m_banner, LV_OBJ_FLAG_HIDDEN);
}
static void map_packets(const hx_pkt_t *pk, int pn, const hx_status_t *st, uint64_t now_ms) {
    EXT_RAM_BSS_ATTR static char buf[2400]; size_t o = 0; buf[0] = 0;
    char line[128];
    for (int i = 0; i < pn && i < 22 && o < sizeof buf - 130; i++) { pkt_line(line, sizeof line, &pk[i], st, now_ms, true); o += snprintf(buf + o, sizeof buf - o, "%s\n", line); }
    set_text_if(m_pk, pn ? buf : st->radio_ok ? "Listening on SMF..." : "No radio: nothing to hear");
}
// ---- ticks (called every 250 ms by ui.cpp) ----
void home_tick(const ui_ctx_t *c) {
    if (c->second) {
        home_capture(&c->st);
        mqtt_slot_state_t ms[MQTT_SLOTS]; uint32_t dr; mqtt_obs_get_state(ms, &dr);   // when each uplink came up (for "up 23 h")
        for (int i = 0; i < MQTT_SLOTS; i++) {
            if (!ms[i].enabled || !ms[i].connected) h_up_since[i] = 0;
            else if (!h_up_since[i]) h_up_since[i] = c->st.uptime_s ? c->st.uptime_s : 1;
        }
    }
    if (s_page != P_HOME) return;
    static bool was_cov; bool cov = ui_covered(), fresh = c->page_new || (was_cov && !cov);   // redraw all once uncovered
    was_cov = cov;
    if (cov) return;
    if (c->changed || fresh || (c->second && !c->st.clock_set)) home_packets(c->pk, c->pn, &c->st, c->now_ms);
    if (c->second || fresh) { kpis_render(&c->st); attn_render(); fleet_render(); radar_render(&c->st); }
}
void map_extras_tick(const ui_ctx_t *c) {
    if (s_page != P_MAP) return;
    if (c->changed || c->page_new) map_packets(c->pk, c->pn, &c->st, c->now_ms);
    if (c->second || c->page_new) map_extras_render(&c->st);
}
