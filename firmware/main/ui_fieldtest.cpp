// Field test view: one full-screen pop-up (built on first use) with three faces: set-up, live session, summary.
// It only sends requests (ft_start / ft_pause / ft_stop); the mesh task checks and paces everything. Session
// data comes from fieldtest.h snapshots. Also draws the session's points on the Map page (one draw callback, no
// object per point) and feeds the FT chip in the top bar.
#include "ui_int.h"
#include "ui_fieldtest.h"
#include "fieldtest.h"
#include "fieldtest_calc.h"
#include "hw.h"
#include "map.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

#define LIST_MAX 100          // rows in the live sample list (newest first)
#define CHART_N 60            // points in the SNR chart (the newest)
#define CHART_MIN 10          // the x axis spans at least this many: a new session grows from the left
#define CH_W 460              // live chart plot size
#define CH_H 204
#define CH_PAD 4              // inside the plot: room for half a point marker at the edges
#define CH_LO (-20 * 4)       // y range, dB x4
#define CH_HI (15 * 4)
#define TGT_MAX 50            // repeaters offered as targets
#define MAP_DRAW_MAX 600      // points drawn per map redraw (thinned evenly past this)
// The view covers the page area only (top bar and rail stay): header, then one face of FACE_W x FACE_H
#define FACE_W 904
#define FACE_H 482
#define TILE_W 144            // six live tiles: 6 x 144 + 5 x 8 = FACE_W
#define ROW_H 22              // sample list row
#define LIST_ROWS 9           // rows on screen

static uint32_t now32(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static void seg_set(lv_obj_t **b, int n, int sel) {
    for (int i = 0; i < n; i++) {
        bool on = i == sel;
        bg_color_if(b[i], on ? C_ACC : C_BG);
        text_color_if(lv_obj_get_child(b[i], 0), on ? C_ON_ACC : C_TEXT);
    }
}

// ================= map points (mirror of the session's fixed samples) =================
typedef struct { double mx, my; uint8_t cls; } ftpt_t;           // Web Mercator 0..1, colour class
static ftpt_t *m_pt; static int m_head, m_cnt;                   // PSRAM ring, FT_MAX_SAMPLES
static uint32_t m_last, m_gen;                                   // newest sample idx mirrored, of this session
static lv_obj_t *m_dots;
static double m_ox, m_oy; static int m_z = -1;
static uint8_t cls_of(const ft_sample_t *s) {
    int v; if (!s->ok || !ft_link4(s, &v)) return 0;
    return v >= 0 ? 1 : v >= -28 ? 2 : 3;                       // same thresholds as snr_color (x4)
}
static bool m_have0; static double m_x0, m_y0;                 // session start (first fixed sample)
static int32_t m_bb[4];                                         // lat/lon box of the mirrored points (1e-6 deg), valid if m_have0
static void map_draw(lv_event_t *e) {
    if (!m_pt || !m_cnt || m_z < 0) return;
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a; lv_obj_get_coords(m_dots, &a);
    // lv_layer_t is public in LVGL 9.3 (lv_draw.h). _clip_area is the part being drawn now; it is only read here,
    // to skip points outside it (LVGL's own label and image widgets read it the same way in their draw events).
    const lv_area_t clip = layer->_clip_area;
    const double world = (double)(256 << m_z);
    const int w = lv_area_get_width(&a);
    auto pos = [&](const ftpt_t &p, int *x, int *y) {
        double px = p.mx * world - m_ox, py = p.my * world - m_oy;
        if (px < 0 && px + world < w) px += world; else if (px > w && px - world >= 0) px -= world;   // same wrap rule as the markers
        *x = a.x1 + (int)px; *y = a.y1 + (int)py;
    };
    auto hits = [](const lv_area_t &c, int x1, int y1, int x2, int y2) { return !(x2 < c.x1 || x1 > c.x2 || y2 < c.y1 || y1 > c.y2); };
    auto at = [&](int i) -> const ftpt_t & { return m_pt[(m_head - m_cnt + i + 2 * FT_MAX_SAMPLES) % FT_MAX_SAMPLES]; };   // 0 = oldest
    lv_color_t col[4] = {C_BAD, C_GOOD, C_WARN, C_BAD};
    int x, y, px = 0, py = 0;
    // 1. the track: a thin line through the points (thinned evenly over the whole session past MAP_DRAW_MAX)
    lv_draw_line_dsc_t tl; lv_draw_line_dsc_init(&tl);
    tl.color = C_TEXT; tl.width = 2; tl.opa = LV_OPA_50; tl.round_start = tl.round_end = 1;
    int step = m_cnt > MAP_DRAW_MAX ? (m_cnt + MAP_DRAW_MAX - 1) / MAP_DRAW_MAX : 1;
    for (int i = 0; i < m_cnt; i++) {
        if (i % step && i != m_cnt - 1) continue;
        pos(at(i), &x, &y);
        if (i && hits(clip, LV_MIN(x, px) - 2, LV_MIN(y, py) - 2, LV_MAX(x, px) + 2, LV_MAX(y, py) + 2)) {
            tl.p1.x = px; tl.p1.y = py; tl.p2.x = x; tl.p2.y = y; lv_draw_line(layer, &tl);
        }
        px = x; py = y;
    }
    // 2. the dots, oldest first (newest on top). Thinning counts what is in the whole view, not just this strip,
    // so every strip of a partial redraw picks the same dots.
    int vis = 0;
    for (int i = 0; i < m_cnt; i++) { pos(at(i), &x, &y); vis += hits(a, x, y, x, y); }
    step = vis > MAP_DRAW_MAX ? (vis + MAP_DRAW_MAX - 1) / MAP_DRAW_MAX : 1;
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE; d.bg_opa = LV_OPA_COVER; d.border_width = 2; d.border_color = C_BG; d.border_opa = LV_OPA_COVER;
    lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld);
    ld.color = C_BAD; ld.width = 3; ld.opa = LV_OPA_COVER; ld.round_start = ld.round_end = 1;
    for (int i = 0, k = 0; i < m_cnt; i++) {
        const ftpt_t &p = at(i);
        pos(p, &x, &y);
        if (!hits(a, x, y, x, y)) continue;
        if (k++ % step && i != m_cnt - 1) continue;              // thin evenly, always keep the newest
        if (!hits(clip, x - 8, y - 8, x + 8, y + 8)) continue;
        if (p.cls == 0) {                                        // no reply: a red X (tells apart from "weak" without colour)
            ld.p1.x = x - 5; ld.p1.y = y - 5; ld.p2.x = x + 5; ld.p2.y = y + 5; lv_draw_line(layer, &ld);
            ld.p1.y = y + 5; ld.p2.y = y - 5; lv_draw_line(layer, &ld);
            continue;
        }
        lv_area_t r = {x - 7, y - 7, x + 7, y + 7};
        d.bg_color = col[p.cls & 3];
        lv_draw_rect(layer, &d, &r);
    }
    if (m_have0) {                                               // start: hollow square on top
        ftpt_t s0p = {m_x0, m_y0, 0};
        pos(s0p, &x, &y);
        if (hits(clip, x - 9, y - 9, x + 9, y + 9)) {
            lv_draw_rect_dsc_t s0; lv_draw_rect_dsc_init(&s0);
            s0.bg_opa = LV_OPA_TRANSP; s0.border_width = 2; s0.border_color = C_TEXT; s0.border_opa = LV_OPA_COVER;
            lv_area_t r = {x - 9, y - 9, x + 9, y + 9};
            lv_draw_rect(layer, &s0, &r);
        }
    }
}
// Legend on the map (made on first use, so it sits above the markers); tap it to open the field test view.
static lv_obj_t *m_view, *m_leg, *m_leg_t;
static void leg_build(void) {
    m_leg = lv_obj_create(m_view);
    lv_obj_remove_style_all(m_leg); lv_obj_set_pos(m_leg, 8, 52); lv_obj_set_size(m_leg, 330, 64);
    lv_obj_set_style_bg_color(m_leg, C_CARD, 0); lv_obj_set_style_bg_opa(m_leg, LV_OPA_90, 0); lv_obj_set_style_radius(m_leg, 6, 0);
    lv_obj_set_style_border_width(m_leg, 1, 0); lv_obj_set_style_border_color(m_leg, C_LINE, 0);
    lv_obj_set_style_border_color(m_leg, C_ACC, LV_STATE_PRESSED);
    lv_obj_remove_flag(m_leg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(m_leg, [](lv_event_t *) { ft_ui_open(); }, LV_EVENT_CLICKED, NULL);
    m_leg_t = text(m_leg, &hx_ox14, C_ACC, 10, 7, "FIELD TEST");
    one_line(m_leg_t, 310); lv_obj_set_style_text_letter_space(m_leg_t, 1, 0);
    static const char *lab[3] = {"good", "okay", "weak"};
    lv_color_t col[3] = {C_GOOD, C_WARN, C_BAD};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *d = lv_obj_create(m_leg); lv_obj_remove_style_all(d); lv_obj_set_pos(d, 10 + i * 64, 40); lv_obj_set_size(d, 10, 10);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_bg_color(d, col[i], 0); lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        text(m_leg, &hx_f14, C_DIM, 24 + i * 64, 36, lab[i]);
    }
    text(m_leg, &hx_f14, C_BAD, 202, 36, LV_SYMBOL_CLOSE); text(m_leg, &hx_f14, C_DIM, 220, 36, "none");
    lv_obj_t *sq = lv_obj_create(m_leg); lv_obj_remove_style_all(sq); lv_obj_set_pos(sq, 266, 39); lv_obj_set_size(sq, 12, 12);
    lv_obj_set_style_border_width(sq, 2, 0); lv_obj_set_style_border_color(sq, C_TEXT, 0); lv_obj_set_style_border_opa(sq, LV_OPA_COVER, 0);
    text(m_leg, &hx_f14, C_DIM, 284, 36, "start");
}
static void leg_tick(const ft_status_t &st) {
    bool on = m_view && st.state != FT_IDLE && m_cnt > 0;
    if (on && !m_leg) leg_build();
    if (!m_leg) return;
    show_if(m_leg, on);
    if (!on) return;
    char b[64]; snprintf(b, sizeof b, "FIELD TEST \xC2\xB7 %s", st.cfg.name[0] ? st.cfg.name : "WHO HEARS ME");
    set_text_if(m_leg_t, b);
}
extern "C" void ft_map_attach(lv_obj_t *view) {
    m_view = view;
    m_dots = lv_obj_create(view);
    lv_obj_remove_style_all(m_dots);
    lv_obj_set_pos(m_dots, 0, 0); lv_obj_set_size(m_dots, lv_pct(100), lv_pct(100));
    no_click(m_dots); lv_obj_add_flag(m_dots, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(m_dots, map_draw, LV_EVENT_DRAW_MAIN, NULL);
}
// Where the session's dots are in the current view, on an 8 px grid: map.cpp skips contact labels that would
// cover them (and the legend). Rebuilt on every map relayout: one pass over the mirrored points.
#define OCC_CELL 8
#define OCC_COLS 80                                              // up to 640 x 560 px of map
#define OCC_ROWS 70
static uint8_t m_occ[OCC_ROWS][OCC_COLS / 8];
static void occ_mark(int x1, int y1, int x2, int y2) {
    x1 = LV_MAX(x1, 0) / OCC_CELL; y1 = LV_MAX(y1, 0) / OCC_CELL;
    x2 = LV_MIN(x2 / OCC_CELL, OCC_COLS - 1); y2 = LV_MIN(y2 / OCC_CELL, OCC_ROWS - 1);
    for (int r = y1; r <= y2; r++) for (int c = x1; c <= x2; c++) m_occ[r][c >> 3] |= (uint8_t)(1u << (c & 7));
}
extern "C" void ft_map_view(double ox, double oy, int z, int w, int h) {
    m_ox = ox; m_oy = oy; m_z = z;
    memset(m_occ, 0, sizeof m_occ);
    if (!m_pt || !m_cnt || z < 0) return;
    const double world = (double)(256 << z);
    for (int i = 0; i < m_cnt; i++) {
        const ftpt_t &p = m_pt[(m_head - m_cnt + i + 2 * FT_MAX_SAMPLES) % FT_MAX_SAMPLES];
        double px = p.mx * world - ox, py = p.my * world - oy;
        if (px < 0 && px + world < w) px += world; else if (px > w && px - world >= 0) px -= world;   // as map_draw
        if (px < -8 || py < -8 || px > w + 8 || py > h + 8) continue;
        occ_mark((int)px - 8, (int)py - 8, (int)px + 8, (int)py + 8);
    }
    if (m_have0) {                                               // start square
        double px = m_x0 * world - ox, py = m_y0 * world - oy;
        if (px > -10 && py > -10 && px < w + 10 && py < h + 10) occ_mark((int)px - 10, (int)py - 10, (int)px + 10, (int)py + 10);
    }
    if (m_leg && !lv_obj_has_flag(m_leg, LV_OBJ_FLAG_HIDDEN))    // the legend box covers labels under it
        occ_mark(lv_obj_get_x(m_leg), lv_obj_get_y(m_leg), lv_obj_get_x(m_leg) + lv_obj_get_width(m_leg), lv_obj_get_y(m_leg) + lv_obj_get_height(m_leg));
}
extern "C" bool ft_map_busy(int x1, int y1, int x2, int y2) {
    if (x2 < 0 || y2 < 0) return false;
    x1 = LV_MAX(x1, 0) / OCC_CELL; y1 = LV_MAX(y1, 0) / OCC_CELL;
    x2 = LV_MIN(x2 / OCC_CELL, OCC_COLS - 1); y2 = LV_MIN(y2 / OCC_CELL, OCC_ROWS - 1);
    for (int r = y1; r <= y2; r++) for (int c = x1; c <= x2; c++) if (m_occ[r][c >> 3] & (1u << (c & 7))) return true;
    return false;
}
static void mirror_pull(const ft_status_t &st) {
    if (!m_pt) {
        m_pt = (ftpt_t *)heap_caps_malloc(sizeof(ftpt_t) * FT_MAX_SAMPLES, MALLOC_CAP_SPIRAM);
        if (!m_pt) return;
    }
    if (st.gen != m_gen) { m_gen = st.gen; m_head = m_cnt = 0; m_last = 0; m_have0 = false; if (m_dots) lv_obj_invalidate(m_dots); }   // a new session
    if (st.n == m_last) return;
    static ft_sample_t *b; if (!b) b = (ft_sample_t *)heap_caps_malloc(sizeof(ft_sample_t) * 32, MALLOC_CAP_SPIRAM);
    if (!b) return;
    bool added = false;
    for (int guard = 0; guard < 80 && m_last < st.n; guard++) {
        int k = ft_get_samples(b, 32, m_last);
        if (k <= 0) { m_last = st.n; break; }
        for (int i = 0; i < k; i++) {
            m_last = b[i].idx;
            if (!b[i].fix) continue;
            double lat = b[i].lat / 1e6, lon = b[i].lon / 1e6;
            lat = lat > 85.05 ? 85.05 : lat < -85.05 ? -85.05 : lat;
            double r = lat * M_PI / 180.0;
            ftpt_t &p = m_pt[m_head];
            p.mx = (lon + 180.0) / 360.0; p.my = (1.0 - log(tan(r) + 1.0 / cos(r)) / M_PI) / 2.0; p.cls = cls_of(&b[i]);
            if (!m_have0) { m_have0 = true; m_x0 = p.mx; m_y0 = p.my; m_bb[0] = m_bb[2] = b[i].lat; m_bb[1] = m_bb[3] = b[i].lon; }
            m_bb[0] = b[i].lat < m_bb[0] ? b[i].lat : m_bb[0]; m_bb[2] = b[i].lat > m_bb[2] ? b[i].lat : m_bb[2];
            m_bb[1] = b[i].lon < m_bb[1] ? b[i].lon : m_bb[1]; m_bb[3] = b[i].lon > m_bb[3] ? b[i].lon : m_bb[3];
            m_head = (m_head + 1) % FT_MAX_SAMPLES; if (m_cnt < FT_MAX_SAMPLES) m_cnt++;
            added = true;
        }
    }
    if (added && m_dots && s_page == P_MAP) lv_obj_invalidate(m_dots);
}

// ================= pop-up =================
static lv_obj_t *o_ov, *o_title, *o_sub;
static lv_obj_t *v_setup, *v_live, *v_sum;
static lv_timer_t *o_tm;
static bool o_want_setup;                   // "New test" pressed on the summary
static uint32_t o_start_ms;                 // Start pressed, waiting for the mesh task to take it (0 = no)

// ---- set-up ----
static lv_obj_t *s_route, *s_sw_tr, *s_sw_hb, *s_sw_gps, *s_iv[4], *s_du[5], *s_est, *s_sd, *s_start, *s_why;
static const uint16_t IV[4] = {30, 60, 120, 300};
static const uint32_t DU[5] = {15 * 60, 30 * 60, 3600, 2 * 3600, 4 * 3600};
static int s_ivs = 1, s_dus = 1;
static uint8_t t_pub[TGT_MAX][6]; static uint8_t t_pl[TGT_MAX]; EXT_RAM_BSS_ATTR static char t_name[TGT_MAX][HX_NAME_MAX]; static int t_n;
static uint8_t t_last[6]; static bool t_have_last;          // target of the last session started here (pre-selected next time)
// another known repeater with the same 2-byte code: its name, cut on a whole character ("" = none). Copied here,
// not an index into s_oc: that list is re-sorted every second.
EXT_RAM_BSS_ATTR static char t_twin[TGT_MAX][24];
EXT_RAM_BSS_ATTR static char t_opts[TGT_MAX * (HX_NAME_MAX + 16)];

// ---- live ----
static lv_obj_t *l_val[6], *l_sub[6], *l_line, *l_heard, *l_state, *l_chart, *l_list, *l_empty, *l_csv, *b_pause;
static lv_chart_series_t *l_s_up, *l_s_dn, *l_s_nr;
static lv_obj_t *l_t0, *l_t1;                                   // chart x axis: time of the oldest / newest point shown
static int32_t c_up[CHART_N], c_dn[CHART_N], c_nr[CHART_N];   // the chart's own point arrays (oldest first)
static uint32_t c_t[CHART_N], c_el[CHART_N]; static int c_n;
static uint32_t l_last = UINT32_MAX, l_seq = UINT32_MAX, l_gen;

// ---- summary ----
static lv_obj_t *l_unit, *l_lhead;               // the distance unit under the tile and in the list head
static lv_obj_t *u_val[8], *u_sub[8], *u_note, *u_chart, *u_t0, *u_t1;
#define SUM_CW (FACE_W - 24 - 34)                              // summary chart plot width
#define SUM_N 120                                               // summary chart points (a session is bucketed down to this)
static int32_t u_lk[SUM_N], u_nr[SUM_N];
static uint32_t u_seq = UINT32_MAX;

static lv_obj_t *s_dd;
static void close_cb(lv_event_t *) {
    if (s_dd) lv_dropdown_close(s_dd);                         // its list lives on the top layer, outside the pop-up
    lv_obj_add_flag(o_ov, LV_OBJ_FLAG_HIDDEN); lv_timer_pause(o_tm);
}
static lv_obj_t *plain(lv_obj_t *p, int x, int y, int w, int h) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o); lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static lv_obj_t *sw_row(lv_obj_t *p, int y, const char *t, bool on) {
    lv_obj_t *sw = lv_switch_create(p); lv_obj_set_pos(sw, 0, y); lv_obj_set_size(sw, 64, 34);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_set_ext_click_area(sw, 6);
    lv_obj_t *l = text(p, &hx_f16, C_TEXT, 80, y + 6, t);
    one_line(l, 436);
    return sw;
}
static bool sw_on(lv_obj_t *sw) { return lv_obj_has_state(sw, LV_STATE_CHECKED); }

// ---------- set-up face ----------
static int tgt_sel(void) { int i = s_dd ? (int)lv_dropdown_get_selected(s_dd) : -1; return i >= 0 && i < t_n ? i : -1; }
static void setup_check(void);
// Builds the target list. The repeater picked now stays picked if it is still in the list (the list is rebuilt
// every few seconds while the set-up face is open, so repeaters heard meanwhile show up).
static void setup_targets(void) {
    uint8_t keep[6]; int ki = tgt_sel(); bool have_keep = ki >= 0;
    if (have_keep) memcpy(keep, t_pub[ki], 6);
    // default: the repeater we heard best in the last 10 minutes (last hop of a flood packet, unique 2-byte code)
    static hx_pkt_t *pk; if (!pk) pk = (hx_pkt_t *)heap_caps_malloc(sizeof(hx_pkt_t) * HX_PKT_HIST, MALLOC_CAP_SPIRAM);
    int pn = pk ? hx_get_packets(pk, HX_PKT_HIST) : 0;
    uint32_t now = now32();
    int best = -1; float best_snr = -1000;
    t_n = 0;
    for (int i = 0; i < s_oc_n && t_n < TGT_MAX; i++) {
        const hx_contact_t *c = &s_oc[i];
        if (c->type != 2) continue;
        memcpy(t_pub[t_n], c->pub, 6); t_pl[t_n] = c->path_len; strlcpy(t_name[t_n], c->name[0] ? c->name : "(no name)", HX_NAME_MAX);
        t_twin[t_n][0] = 0;              // a trace names hops by 2-byte code: a twin in range could answer for it
        for (int k = 0; k < s_oc_n && !t_twin[t_n][0]; k++)
            if (k != i && s_oc[k].type == 2 && !memcmp(s_oc[k].pub, c->pub, 2) && memcmp(s_oc[k].pub, c->pub, 6)) {
                strlcpy(t_twin[t_n], s_oc[k].name[0] ? s_oc[k].name : "another repeater", sizeof t_twin[0]);
                ft_utf8_trim(t_twin[t_n]);
            }
        for (int k = 0; k < pn; k++) {
            const hx_pkt_t *p = &pk[k];
            if (p->tx || now - p->t_ms > 600000 || p->hash_size != 2 || !p->hops || p->route > 1 || p->path_len < p->hops * 2) continue;
            const uint8_t *last = p->path + (p->hops - 1) * 2;
            if (memcmp(last, c->pub, 2) || ui_prefix_users(last, 2) != 1) continue;
            if (p->snr > best_snr) { best_snr = p->snr; best = t_n; }
        }
        t_n++;
    }
    if (best < 0) for (int i = 0; i < t_n && best < 0; i++) if (t_pl[i] == 0) best = i;   // else a direct neighbour
    size_t o = 0; t_opts[0] = 0;
    for (int i = 0; i < t_n; i++) {
        char nm[HX_NAME_MAX]; strlcpy(nm, t_name[i], sizeof nm);
        for (char *q = nm; *q; q++) if (*q == '\n') *q = ' ';    // '\n' separates dropdown options
        int k = snprintf(t_opts + o, sizeof t_opts - o, "%s%s%s", i ? "\n" : "", nm, i == best ? "  (heard best)" : "");
        if (k < 0 || (size_t)k >= sizeof t_opts - o) { t_n = i; break; }
        o += (size_t)k;
    }
    const char *opts = t_n ? t_opts : "No repeaters known yet";
    if (strcmp(lv_dropdown_get_options(s_dd), opts)) lv_dropdown_set_options(s_dd, opts);   // unchanged: no redraw
    int pick = best > 0 ? best : 0, k = -1;
    for (int i = 0; have_keep && i < t_n && k < 0; i++) if (!memcmp(t_pub[i], keep, 6)) k = i;
    for (int i = 0; k < 0 && t_have_last && i < t_n; i++) if (!memcmp(t_pub[i], t_last, 6)) k = i;
    if (k >= 0) pick = k;
    if ((int)lv_dropdown_get_selected(s_dd) != pick) lv_dropdown_set_selected(s_dd, (uint32_t)pick);
}
static void setup_check(void) {
    hx_status_t st; hx_get_status(&st);
    int ti = tgt_sel();
    bool tr = sw_on(s_sw_tr), hb = sw_on(s_sw_hb);
    char b[256];
    if (!t_n) set_text_if(s_route, "Repeaters show up here once their adverts are heard.");
    else if (ti >= 0) {
        uint8_t pl = t_pl[ti];
        int o = pl == 0xFF ? snprintf(b, sizeof b, "Route not learned yet: traced as a direct neighbour (it must hear you).") :
                !(pl & 63) ? snprintf(b, sizeof b, "Direct neighbour: traced to it and back.") :
                snprintf(b, sizeof b, "%u hops on its stored route, there and back. SNR shown is your first hop.", (pl & 63) + 1);
        if (t_twin[ti][0] && o > 0 && (size_t)o < sizeof b)
            snprintf(b + o, sizeof b - o, " Code %02X%02X is shared with %s: either may answer.", t_pub[ti][0], t_pub[ti][1], t_twin[ti]);
        set_text_if(s_route, b);
    }
    // airtime estimate for one ping, as a share of the interval (who hears me: once a minute at most)
    int hops = (ti >= 0 && t_pl[ti] != 0xFF) ? (t_pl[ti] & 63) + 1 : 1, hs = (ti >= 0 && t_pl[ti] != 0xFF) ? (t_pl[ti] >> 6) + 1 : 2;
    uint32_t iv = IV[s_ivs];
    uint32_t a_tr = tr ? ft_trace_air_ms(2 * hops - 1, hs, st.sf, st.bw, st.cr) : 0, a_dc = hb ? ft_disc_air_ms(st.sf, st.bw, st.cr) : 0;
    double pct = ((double)a_tr / iv + (double)a_dc / (iv < 60 ? 60 : iv)) / 10.0;   // ms per s -> %
    int skip = 0, nodc = 0; ft_plan(a_tr, a_dc, iv, &skip, &nodc);
    int o = (tr || hb) ? snprintf(b, sizeof b, "Each ping: %.2f s on air, about %.2f %% airtime.\nCap: 1 %% of any 10 min.", (a_tr + a_dc) / 1000.0, pct)
                       : snprintf(b, sizeof b, "Pick at least one test.");
    if (o > 0 && (size_t)o < sizeof b) {
        char *q = b + o; size_t r = sizeof b - o; int k = 0;
        if (skip) k = snprintf(q, r, "\nOver the cap at %lu s: about 1 in %d pings will be skipped.", (unsigned long)iv, (100 + skip / 2) / skip);
        if (nodc && k >= 0 && (size_t)k < r)
            snprintf(q + k, r - k, nodc >= 95 ? "\n\"Who hears me\" won't fit at this rate: trace only." :
                                               "\nAbout %d %% of pings go without \"who hears me\" (trace first).", nodc);
        if (!skip && !nodc && !tr && hb && iv < 60) snprintf(q, r, "\n\"Who hears me\" alone goes once a minute at most.");
        int s30 = 0, n30 = 0;                                   // say what 30 s would do before anyone picks it
        if (iv != 30 && !skip && !nodc) ft_plan(a_tr, a_dc, 30, &s30, &n30);
        size_t u = strlen(b);
        if (s30 && u < sizeof b) snprintf(b + u, sizeof b - u, "\n30 s would go over it: about 1 in %d pings skipped.", (100 + s30 / 2) / s30);
        else if (n30 && u < sizeof b) snprintf(b + u, sizeof b - u, "\n30 s would leave \"who hears me\" out of %d %% of pings.", n30);
    }
    set_text_if(s_est, b);
    text_color_if(s_est, skip || nodc ? C_WARN : C_TEXT);
    set_text_if(s_sd, hw_sd_ok() ? "Results are saved to the SD card as CSV (fieldtest folder)." : "No SD card: results stay on screen until a restart.");
    const char *why = NULL;
    if (!st.radio_ok) why = "No LoRa radio found.";
    else if (!tr && !hb) why = "Turn on at least one test.";
    else if (tr && ti < 0) why = "Trace needs a target repeater.";
    else if (o_start_ms) why = "Starting...";
    if (why) lv_obj_add_state(s_start, LV_STATE_DISABLED); else lv_obj_remove_state(s_start, LV_STATE_DISABLED);
    text_color_if(lv_obj_get_child(s_start, 0), why ? C_DIM : C_ON_ACC);
    if (!why && sw_on(s_sw_gps) && !st.gps_fix) why = st.gps_data ? "GPS has no fix yet: pings wait until it does." : "No GPS data: pings wait for a fix (or turn off the GPS pause).";
    set_text_if(s_why, why ? why : "");
    text_color_if(s_why, lv_obj_has_state(s_start, LV_STATE_DISABLED) ? C_BAD : C_WARN);
}
static void setup_changed_cb(lv_event_t *) { setup_check(); }
static void iv_cb(lv_event_t *e) { s_ivs = (int)(intptr_t)lv_event_get_user_data(e); seg_set(s_iv, 4, s_ivs); setup_check(); }
static void du_cb(lv_event_t *e) { s_dus = (int)(intptr_t)lv_event_get_user_data(e); seg_set(s_du, 5, s_dus); }
static void start_cb(lv_event_t *) {
    if (lv_obj_has_state(s_start, LV_STATE_DISABLED)) return;
    ft_cfg_t c = {};
    int ti = tgt_sel();
    c.tests = (uint8_t)((sw_on(s_sw_tr) ? FT_T_TRACE : 0) | (sw_on(s_sw_hb) ? FT_T_HEARD : 0));
    if (ti >= 0 && (c.tests & FT_T_TRACE)) { memcpy(c.pub, t_pub[ti], 6); strlcpy(c.name, t_name[ti], sizeof c.name); }   // who hears me alone: no target
    c.interval_s = IV[s_ivs]; c.max_s = DU[s_dus]; c.gps_pause = sw_on(s_sw_gps);
    if (!ft_cfg_valid(&c)) { toast("Check the settings: pick a target and at least one test"); return; }
    ft_start(&c);
    if (c.tests & FT_T_TRACE) { memcpy(t_last, c.pub, 6); t_have_last = true; }
    o_start_ms = now32(); if (!o_start_ms) o_start_ms = 1;
    o_want_setup = false;
    toast("Field test starting");
    setup_check();
}
static void build_setup(lv_obj_t *p) {
    lv_obj_t *a = hud_card(p, 0, 0, 540, 416, "TARGET REPEATER", true);
    s_dd = lv_dropdown_create(a); lv_obj_set_pos(s_dd, 0, 26); lv_obj_set_size(s_dd, 516, 48);
    lv_dropdown_set_options_static(s_dd, "");                    // not LVGL's "Option 1/2/3" before setup_targets()
    lv_obj_set_style_text_font(s_dd, &hx_f18, 0);
    lv_obj_t *dl = lv_dropdown_get_list(s_dd);                // rows at least 44 px tall to tap
    lv_obj_set_style_text_font(dl, &hx_f18, 0); lv_obj_set_style_text_line_space(dl, 24, 0); lv_obj_set_style_max_height(dl, 330, 0);
    lv_obj_add_event_cb(s_dd, setup_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    s_route = text(a, &hx_f14, C_DIM, 0, 82, ""); lv_obj_set_width(s_route, 516); lv_label_set_long_mode(s_route, LV_LABEL_LONG_MODE_WRAP);
    hud_label(a, 0, 126, "TESTS");
    s_sw_tr = sw_row(a, 152, "Trace to the target: SNR both ways, hops, reply time", true);
    s_sw_hb = sw_row(a, 196, "Who hears me: which repeaters answer (1 a minute)", false);   // off by default: trace every 60 s stays under 1 %
    s_sw_gps = sw_row(a, 240, "Hold pings while GPS has no fix", true);
    lv_obj_t *sws[3] = {s_sw_tr, s_sw_hb, s_sw_gps};
    for (int i = 0; i < 3; i++) lv_obj_add_event_cb(sws[i], setup_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t *pv = text(a, &hx_f14, C_DIM, 0, 300, "Privacy: GPS positions from a test stay on this device (screen, SD card). They only leave it if you "
                                                  "download the CSV from the signed-in web dashboard. Nothing about the test is put in your adverts.");
    lv_obj_set_width(pv, 516); lv_label_set_long_mode(pv, LV_LABEL_LONG_MODE_WRAP);

    lv_obj_t *b = hud_card(p, 552, 0, 352, 416, "SCHEDULE", true);
    hud_label(b, 0, 28, "PING EVERY");
    static const char *ivt[4] = {"30 s", "60 s", "2 min", "5 min"};
    for (int i = 0; i < 4; i++) s_iv[i] = button(b, i * 84, 54, 76, 48, ivt[i], iv_cb, (void *)(intptr_t)i, false);
    hud_label(b, 0, 118, "STOP AFTER");
    static const char *dut[5] = {"15 min", "30 min", "1 h", "2 h", "4 h"};
    for (int i = 0; i < 5; i++) {
        s_du[i] = button(b, i * 67, 144, 61, 48, dut[i], du_cb, (void *)(intptr_t)i, false);
        lv_obj_set_style_text_font(lv_obj_get_child(s_du[i], 0), &hx_f14, 0);
    }
    seg_set(s_iv, 4, s_ivs); seg_set(s_du, 5, s_dus);
    s_est = text(b, &hx_f14, C_TEXT, 0, 210, ""); lv_obj_set_width(s_est, 328); lv_label_set_long_mode(s_est, LV_LABEL_LONG_MODE_WRAP);
    s_sd = text(b, &hx_f14, C_DIM, 0, 336, ""); lv_obj_set_width(s_sd, 328); lv_label_set_long_mode(s_sd, LV_LABEL_LONG_MODE_WRAP);

    s_why = text(p, &hx_f16, C_WARN, 0, 434, ""); lv_obj_set_width(s_why, 680); lv_label_set_long_mode(s_why, LV_LABEL_LONG_MODE_WRAP);
    s_start = button(p, FACE_W - 200, 426, 200, 56, LV_SYMBOL_PLAY "  Start test", start_cb, NULL, true);
    lv_obj_set_style_bg_color(s_start, C_LINE, LV_STATE_DISABLED);           // label colour follows in setup_check
}

// ---------- live face ----------
static void stop_yes(void) { ft_stop(); toast("Field test stopped"); }
static void stop_cb(lv_event_t *) {
    confirm_danger("Stop the field test?", "The samples so far are kept, and saved to the SD card if there is one.", "Stop", stop_yes);
}
static void pause_cb(lv_event_t *) {
    ft_status_t st; ft_get_status(&st);
    if (st.state == FT_RUN) { ft_pause(true); toast("Paused: no pings until you resume"); }
    else if (st.state == FT_PAUSED) { ft_pause(false); toast("Resumed"); }
}
static void map_cb(lv_event_t *) {                               // the whole track in view (if it has a position)
    close_cb(NULL);
    ft_ui_tick();                                                // mirror is current before fitting to it
    if (m_have0) map_fit(m_bb[0] / 1e6, m_bb[1] / 1e6, m_bb[2] / 1e6, m_bb[3] / 1e6);
    show_page(P_MAP);
}
static lv_obj_t *cell(lv_obj_t *p, int x, int y, const char *cap, const lv_font_t *f) {
    hud_label(p, x, y, cap);
    lv_obj_t *v = text(p, f, C_TEXT, x, y + 20, "-");
    return v;
}
// SNR chart in dB x4, CH_LO..CH_HI, a grid line every 5 dB and labels every 10 dB to the left of it (x = label
// column; the plot starts 34 px in). Series and point arrays are the caller's.
static lv_obj_t *snr_chart(lv_obj_t *p, int x, int y, int w, int h) {
    lv_obj_t *c = lv_chart_create(p);
    lv_obj_set_pos(c, x + 34, y); lv_obj_set_size(c, w, h);
    lv_chart_set_type(c, LV_CHART_TYPE_LINE); lv_chart_set_point_count(c, CHART_MIN);
    lv_chart_set_update_mode(c, LV_CHART_UPDATE_MODE_CIRCULAR);               // arrays are kept oldest-first here
    lv_chart_set_axis_range(c, LV_CHART_AXIS_PRIMARY_Y, CH_LO, CH_HI);
    lv_chart_set_div_line_count(c, (CH_HI - CH_LO) / 20 + 1, 0);              // a line every 5 dB
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(c, 0, 0); lv_obj_set_style_pad_all(c, CH_PAD, 0);
    lv_obj_set_style_line_color(c, C_LINE, LV_PART_MAIN); lv_obj_set_style_line_width(c, 1, LV_PART_MAIN);
    lv_obj_set_style_line_width(c, 2, LV_PART_ITEMS); lv_obj_set_style_size(c, 6, 6, LV_PART_INDICATOR);
    no_click(c);
    static const struct { int db; const char *t; } yl[4] = {{10, "+10"}, {0, "0"}, {-10, "-10"}, {-20, "-20"}};
    for (int i = 0; i < 4; i++) text(p, &hx_mono12, C_MUTE, x, y + CH_PAD + (CH_HI / 4 - yl[i].db) * (h - 2 * CH_PAD) / ((CH_HI - CH_LO) / 4) - 7, yl[i].t);
    return c;
}
// Live face (FACE_W x FACE_H): a row of six tiles, the SNR chart and the sample list, then the status lines and the
// buttons along the bottom (the approved field test mock).
enum { T_UP, T_DN, T_SUCC, T_EL, T_DIST, T_NEXT };
static void build_live(lv_obj_t *p) {
    static const char *cap[6] = {"UP", "DOWN", "SUCCESS", "ELAPSED", "FROM START", "NEXT PING"};
    static const char *sub[6] = {"they hear me", "I hear them", "", "", "", ""};
    static const char *unit[6] = {"dB", "dB", NULL, NULL, "mi", NULL};       // [4]: miles or km, set when shown
    for (int i = 0; i < 6; i++) {
        lv_obj_t *t = hud_card(p, i * (TILE_W + 8), 0, TILE_W, 104, cap[i], true);
        lv_obj_t *row = plain(t, 0, 20, TILE_W - 24, 42);                // value, then its unit on the same baseline
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
        lv_obj_set_style_pad_column(row, 4, 0);
        l_val[i] = text(row, &hx_ox32, i < 2 ? C_MUTE : C_TEXT, 0, 0, "-");
        if (unit[i]) { lv_obj_t *u = text(row, &hx_f14, C_DIM, 0, 0, unit[i]); if (i == 4) l_unit = u; lv_obj_set_style_pad_bottom(u, 6, 0); }
        l_sub[i] = text(t, &hx_f14, C_DIM, 0, 62, sub[i]); one_line(l_sub[i], TILE_W - 24);
    }

    lv_obj_t *ch = hud_card(p, 0, 112, 520, 274, "SNR OVER TIME", true);
    text(ch, &hx_ox14, C_ACC, 274, 0, "UP"); text(ch, &hx_ox14, C_SOFT, 310, 0, "DOWN");   // legend in the series colours
    text(ch, &hx_f14, C_BAD, 366, 0, LV_SYMBOL_MINUS); text(ch, &hx_ox14, C_DIM, 384, 0, "NO REPLY");   // marks along the bottom
    l_chart = snr_chart(ch, 0, 24, CH_W, CH_H);
    l_s_nr = lv_chart_add_series(l_chart, C_BAD, LV_CHART_AXIS_PRIMARY_Y);
    l_s_dn = lv_chart_add_series(l_chart, C_SOFT, LV_CHART_AXIS_PRIMARY_Y);
    l_s_up = lv_chart_add_series(l_chart, C_ACC, LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < CHART_N; i++) c_up[i] = c_dn[i] = c_nr[i] = LV_CHART_POINT_NONE;
    lv_chart_set_series_ext_y_array(l_chart, l_s_up, c_up); lv_chart_set_series_ext_y_array(l_chart, l_s_dn, c_dn);
    lv_chart_set_series_ext_y_array(l_chart, l_s_nr, c_nr);
    l_t0 = text(ch, &hx_mono12, C_MUTE, 34, 24 + CH_H + 6, "");
    l_t1 = text(ch, &hx_mono12, C_MUTE, 34 + CH_W - 120, 24 + CH_H + 6, ""); lv_obj_set_width(l_t1, 120);
    lv_obj_set_style_text_align(l_t1, LV_TEXT_ALIGN_RIGHT, 0);

    // sample list: whole rows only (its height is a multiple of the row height, and scrolling snaps to rows)
    lv_obj_t *lc = hud_card(p, 528, 112, 376, 274, "SAMPLES \xC2\xB7 NEWEST FIRST", true);
    l_lhead = text(lc, &hx_mono14, C_MUTE, 0, 24, "");
    l_list = lv_obj_create(lc);
    lv_obj_remove_style_all(l_list); lv_obj_set_pos(l_list, 0, 46); lv_obj_set_size(l_list, 352, ROW_H * LIST_ROWS);
    lv_obj_set_flex_flow(l_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(l_list, LV_DIR_VER); lv_obj_add_flag(l_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_snap_y(l_list, LV_SCROLL_SNAP_START);
    l_empty = text(lc, &hx_f14, C_DIM, 0, 50, "No samples yet. The first ping goes out right away (or when GPS has a fix).");
    lv_obj_set_width(l_empty, 352); lv_label_set_long_mode(l_empty, LV_LABEL_LONG_MODE_WRAP);

    l_state = text(p, &hx_f16, C_ACC, 0, 396, ""); one_line(l_state, 398);
    l_line = text(p, &hx_mono12, C_TEXT, 0, 419, ""); one_line(l_line, 398);
    l_heard = text(p, &hx_f14, C_DIM, 0, 438, ""); one_line(l_heard, 398);
    l_csv = text(p, &hx_f14, C_DIM, 0, 459, ""); one_line(l_csv, 398);

    button(p, 410, 418, 170, 56, LV_SYMBOL_GPS "  Show on map", map_cb, NULL, false);
    b_pause = button(p, 592, 418, 150, 56, LV_SYMBOL_PAUSE "  Pause", pause_cb, NULL, false);
    lv_obj_t *bs = button(p, 754, 418, 150, 56, LV_SYMBOL_STOP "  Stop", stop_cb, NULL, false);
    lv_obj_set_style_border_color(bs, C_BAD, 0); lv_obj_set_style_text_color(bs, C_BAD, 0);   // ends the session: red outline
}
static void q1(char *o, size_t n, int v4) { snprintf(o, n, "%+.1f", v4 / 4.0); }
static void when(char *o, size_t n, const ft_sample_t *s) {
    if (s->t) { time_t t = s->t; struct tm tm; localtime_r(&t, &tm); prefs_time(o, n, "%H:%M:%S", &tm); }
    else snprintf(o, n, "+%lu:%02lu", (unsigned long)(s->el_s / 60), (unsigned long)(s->el_s % 60));
}
static void dur(char *o, size_t n, uint32_t s) {
    if (s >= 3600) snprintf(o, n, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    else snprintf(o, n, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}
static void list_add(const ft_sample_t *s, const ft_status_t &st) {
    // columns line up with the header in build_live: # TIME UP DOWN MI HRD (mono font)
    char w[16], snr[16], d[12] = "-", hb[8] = "", row[80];
    when(w, sizeof w, s);
    int v;
    if (s->trace == FT_TR_OK) { char a[8], b[8]; q1(a, sizeof a, s->up4); q1(b, sizeof b, s->down4); snprintf(snr, sizeof snr, "%5s %5s", a, b); }
    else if (s->ok && ft_link4(s, &v)) { char a[8]; q1(a, sizeof a, v); snprintf(snr, sizeof snr, "%5s %5s", a, "-"); }   // who hears me: best answer
    else snprintf(snr, sizeof snr, "%-11s", s->trace == FT_TR_NOROUTE ? "no route" : "no reply");
    if (s->fix && st.have_start) snprintf(d, sizeof d, "%.2f", mi_to_unit(ft_dist_mi(st.lat0, st.lon0, s->lat, s->lon)));
    if (s->heard_total != 0xFF) snprintf(hb, sizeof hb, "%u", s->heard_total);
    snprintf(row, sizeof row, "%-4lu %-9s%s %6s %3s", (unsigned long)s->idx, w, snr, d, hb);
    lv_obj_t *l = text(l_list, &hx_mono14, s->ok ? C_TEXT : C_DIM, 0, 0, row);
    lv_obj_set_height(l, ROW_H); lv_obj_set_style_pad_top(l, 2, 0);
    if (s->ok && ft_link4(s, &v)) text_color_if(l, snr_color(v / 4.0f));
    lv_obj_move_to_index(l, 0);
    uint32_t n = lv_obj_get_child_count(l_list);
    if (n > LIST_MAX) lv_obj_delete(lv_obj_get_child(l_list, (int32_t)n - 1));
}
static int32_t ch_clamp(int v4) { return v4 < CH_LO ? CH_LO : v4 > CH_HI ? CH_HI : v4; }
// One sample into the chart arrays (the oldest drops out past CHART_N). Up = they hear me (trace, or the best
// "who hears me" answer), down = I hear them (trace only); a ping nobody answered is a red mark at the bottom.
static void chart_add(const ft_sample_t *s) {
    if (c_n == CHART_N) {
        memmove(c_up, c_up + 1, sizeof c_up[0] * (CHART_N - 1)); memmove(c_dn, c_dn + 1, sizeof c_dn[0] * (CHART_N - 1));
        memmove(c_nr, c_nr + 1, sizeof c_nr[0] * (CHART_N - 1));
        memmove(c_t, c_t + 1, sizeof c_t[0] * (CHART_N - 1)); memmove(c_el, c_el + 1, sizeof c_el[0] * (CHART_N - 1));
        c_n--;
    }
    int i = c_n++, v;
    bool tr = s->trace == FT_TR_OK, any = s->ok && ft_link4(s, &v);
    c_up[i] = tr ? ch_clamp(s->up4) : any ? ch_clamp(v) : LV_CHART_POINT_NONE;
    c_dn[i] = tr ? ch_clamp(s->down4) : LV_CHART_POINT_NONE;
    c_nr[i] = s->ok ? LV_CHART_POINT_NONE : CH_LO + 4;
    c_t[i] = s->t; c_el[i] = s->el_s;
}
static void chart_show(void) {
    lv_chart_set_point_count(l_chart, (uint32_t)(c_n < CHART_MIN ? CHART_MIN : c_n));   // the arrays hold CHART_N
    lv_chart_refresh(l_chart);
    char w[16] = ""; ft_sample_t x = {};
    if (c_n) { x.t = c_t[0]; x.el_s = c_el[0]; when(w, sizeof w, &x); }
    set_text_if(l_t0, w);
    w[0] = 0;
    if (c_n > 1) { x.t = c_t[c_n - 1]; x.el_s = c_el[c_n - 1]; when(w, sizeof w, &x); }
    set_text_if(l_t1, w);
}
static void live_samples(const ft_status_t &st) {
    static ft_sample_t *b; if (!b) b = (ft_sample_t *)heap_caps_malloc(sizeof(ft_sample_t) * LIST_MAX, MALLOC_CAP_SPIRAM);
    if (!b) return;
    if (st.gen != l_gen || l_last == UINT32_MAX) {             // new session (or first open): start over
        l_gen = st.gen;
        lv_obj_clean(l_list);
        for (int i = 0; i < CHART_N; i++) c_up[i] = c_dn[i] = c_nr[i] = LV_CHART_POINT_NONE;
        c_n = 0; chart_show();
        l_last = 0;
    }
    show_if(l_empty, st.n == 0);
    if (st.n == l_last) return;
    uint32_t since = st.n - l_last > LIST_MAX ? st.n - LIST_MAX : l_last;   // only the newest rows matter
    int k = ft_get_samples(b, LIST_MAX, since);
    for (int i = 0; i < k; i++) { list_add(&b[i], st); if (k - i <= CHART_N) chart_add(&b[i]); }
    if (k) { l_last = b[k - 1].idx; chart_show(); }
}
static void live_tick(const ft_status_t &st, const hx_status_t &hs) {
    if (st.seq == l_seq) return;
    l_seq = st.seq;
    live_samples(st);
    char b[160];
    const ft_sample_t &s = st.last;
    if (s.idx && s.trace == FT_TR_OK) {
        q1(b, sizeof b, s.up4); set_text_if(l_val[T_UP], b); text_color_if(l_val[T_UP], snr_color(s.up4 / 4.0f));
        q1(b, sizeof b, s.down4); set_text_if(l_val[T_DN], b); text_color_if(l_val[T_DN], snr_color(s.down4 / 4.0f));
        set_text_if(l_sub[T_UP], "they hear me"); set_text_if(l_sub[T_DN], "I hear them");
        text_color_if(l_sub[T_UP], C_DIM); text_color_if(l_sub[T_DN], C_DIM);
        char r[16] = "-"; if (s.rssi != INT16_MIN) snprintf(r, sizeof r, "%d dBm", s.rssi);
        snprintf(b, sizeof b, "RSSI %s \xC2\xB7 %u hop%s \xC2\xB7 reply %u ms", r, s.hops, s.hops == 1 ? "" : "s", s.rtt_ms);
    } else {
        // keep the last answered values (greyed) so a single miss doesn't blank the tiles; say this ping missed
        for (int i = T_UP; i <= T_DN; i++) {
            if (!s.idx) set_text_if(l_val[i], "-");
            text_color_if(l_val[i], C_MUTE);
            if (s.idx) { set_text_if(l_sub[i], "last ping: no reply"); text_color_if(l_sub[i], C_WARN); }
        }
        snprintf(b, sizeof b, "%s", !s.idx ? "Waiting for the first ping" : !(s.tests & FT_T_TRACE) && s.trace != FT_TR_NOROUTE ? "No trace this ping" :
                                  s.trace == FT_TR_NOROUTE ? "Can't trace that route (too long)" : s.trace == FT_TR_NOTSENT ? "Trace didn't go out" : "No reply from the target");
    }
    set_text_if(l_line, b);
    if (s.idx && s.heard_total != 0xFF) {
        size_t o = (size_t)snprintf(b, sizeof b, s.heard_total ? "Heard by %u:" : "No repeater answered \"who hears me\"", s.heard_total);
        for (int i = 0; i < s.heard_n && o < sizeof b - 24; i++) {
            const char *nm = reach_hash_name(s.heard[i], 2);
            char q[8], sn[16] = ""; q1(q, sizeof q, s.heard_up4[i]);
            if (nm) { snprintf(sn, sizeof sn, "%.12s", nm); ft_utf8_trim(sn); for (size_t e = strlen(sn); e && sn[e - 1] == ' '; e--) sn[e - 1] = 0; strlcat(sn, " ", sizeof sn); }
            int k = snprintf(b + o, sizeof b - o, "%s %s%02X%02X %s", i ? "," : "", sn, s.heard[i][0], s.heard[i][1], q);
            if (k < 0 || (size_t)k >= sizeof b - o) break;
            o += (size_t)k;
        }
        set_text_if(l_heard, b);
    } else set_text_if(l_heard, s.idx ? "Who hears me: skipped (1 a minute)" : "");
    // state line
    if (o_start_ms && st.state != FT_RUN && st.state != FT_PAUSED) snprintf(b, sizeof b, "Starting...");
    else if (st.state == FT_PAUSED) snprintf(b, sizeof b, "Paused. Tap Resume to carry on.");
    else if (st.wait == FT_W_GPS) snprintf(b, sizeof b, hs.gps_data ? "Waiting for a GPS fix" : "Waiting for GPS data (check the GPS)");
    else if (st.wait == FT_W_AIR) snprintf(b, sizeof b, "Airtime cap (1 %% / 10 min): %lu ping%s skipped", (unsigned long)st.skipped_air, st.skipped_air == 1 ? "" : "s");
    else if (st.wait == FT_W_RATE) snprintf(b, sizeof b, "Waiting: \"who hears me\" goes once a minute at most");
    else if (st.wait == FT_W_MANUAL) snprintf(b, sizeof b, "Waiting: a Trace or Nearby made by hand is on air");
    else if (st.next_s) snprintf(b, sizeof b, "Next ping in %lu s", (unsigned long)st.next_s);
    else snprintf(b, sizeof b, "Pinging...");
    set_text_if(l_state, b);
    text_color_if(l_state, st.state == FT_PAUSED || st.wait ? C_WARN : C_ACC);
    // tiles
    if (st.n) snprintf(b, sizeof b, "%lu%%", (unsigned long)((st.ok * 100 + st.n / 2) / st.n)); else snprintf(b, sizeof b, "-");
    set_text_if(l_val[T_SUCC], b);
    text_color_if(l_val[T_SUCC], !st.n ? C_TEXT : st.ok * 10 >= st.n * 8 ? C_GOOD : st.ok * 2 >= st.n ? C_WARN : C_BAD);
    snprintf(b, sizeof b, "%lu of %lu back", (unsigned long)st.ok, (unsigned long)st.n); set_text_if(l_sub[T_SUCC], st.n ? b : "no pings yet");
    dur(b, sizeof b, st.el_s); set_text_if(l_val[T_EL], b);
    snprintf(b, sizeof b, "%lu sample%s", (unsigned long)st.n, st.n == 1 ? "" : "s"); set_text_if(l_sub[T_EL], b);
    set_text_if(l_unit, dist_unit()); set_text_if(l_lhead, prefs()->km ? "#    TIME        UP  DOWN     KM HRD" : "#    TIME        UP  DOWN     MI HRD");
    if (st.have_start) snprintf(b, sizeof b, "%.2f", mi_to_unit(st.dist_mi)); else snprintf(b, sizeof b, "-");
    set_text_if(l_val[T_DIST], b);
    if (hs.gps_fix) snprintf(b, sizeof b, "GPS \xC2\xB7 %u sats", hs.sats); else snprintf(b, sizeof b, hs.gps_data ? "no GPS fix" : "no GPS data");
    set_text_if(l_sub[T_DIST], b); text_color_if(l_sub[T_DIST], hs.gps_fix ? C_DIM : C_WARN);
    if (st.state == FT_RUN && st.next_s) snprintf(b, sizeof b, "%lu s", (unsigned long)st.next_s); else snprintf(b, sizeof b, "-");
    set_text_if(l_val[T_NEXT], b);
    snprintf(b, sizeof b, "air %.2f %%", st.air_ms / 6000.0); set_text_if(l_sub[T_NEXT], b);   // last 10 min (cap 1 %)
    text_color_if(l_sub[T_NEXT], st.air_ms > FT_AIR_BUDGET_MS * 8 / 10 ? C_WARN : C_DIM);
    // CSV
    if (st.sd == FT_SD_OK) snprintf(b, sizeof b, "CSV %s: %lu saved", st.file, (unsigned long)st.written);
    else if (st.sd == FT_SD_NOCARD) snprintf(b, sizeof b, "No SD card: kept on screen only (newest %d)", FT_MAX_SAMPLES);
    else if (st.sd == FT_SD_FULL) snprintf(b, sizeof b, "SD card full or CSV at 2 MB: not saving now");
    else if (st.sd == FT_SD_ERR) snprintf(b, sizeof b, "SD card write failed (removed?): not saving");
    else snprintf(b, sizeof b, "Preparing the CSV...");
    set_text_if(l_csv, b);
    set_text_if(lv_obj_get_child(b_pause, 0), st.state == FT_PAUSED ? LV_SYMBOL_PLAY "  Resume" : LV_SYMBOL_PAUSE "  Pause");
}

// ---------- summary face ----------
static void new_cb(lv_event_t *) { o_want_setup = true; u_seq = UINT32_MAX; setup_targets(); setup_check(); }
static void build_sum(lv_obj_t *p) {
    lv_obj_t *c = hud_card(p, 0, 0, FACE_W, 416, "SESSION SUMMARY", true);
    static const char *cap[8] = {"SAMPLES", "SUCCESS", "MEDIAN UP", "MEDIAN DOWN", "BEST POINT", "WEAKEST REPLY", "FARTHEST REPLY", "DURATION"};
    for (int i = 0; i < 8; i++) {
        int x = (i % 4) * 222, y = 26 + (i / 4) * 102;
        u_val[i] = cell(c, x, y, cap[i], &hx_ox32);
        u_sub[i] = text(c, &hx_f14, C_DIM, x, y + 62, ""); lv_obj_set_width(u_sub[i], 212); lv_label_set_long_mode(u_sub[i], LV_LABEL_LONG_MODE_WRAP);
    }
    // the whole session: the weaker way of each reply (or the best "who hears me" answer), no replies along the bottom
    hud_label(c, 0, 230, "LINK OVER THE SESSION");
    text(c, &hx_ox14, C_ACC, 620, 230, "WEAKER WAY"); text(c, &hx_f14, C_BAD, 736, 230, LV_SYMBOL_MINUS); text(c, &hx_ox14, C_DIM, 754, 230, "NO REPLY");
    u_chart = snr_chart(c, 0, 252, SUM_CW, 76);
    lv_chart_series_t *nr = lv_chart_add_series(u_chart, C_BAD, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_series_t *lk = lv_chart_add_series(u_chart, C_ACC, LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < SUM_N; i++) u_lk[i] = u_nr[i] = LV_CHART_POINT_NONE;
    lv_chart_set_series_ext_y_array(u_chart, lk, u_lk); lv_chart_set_series_ext_y_array(u_chart, nr, u_nr);
    u_t0 = text(c, &hx_mono12, C_MUTE, 34, 330, "");
    u_t1 = text(c, &hx_mono12, C_MUTE, 34 + SUM_CW - 120, 330, ""); lv_obj_set_width(u_t1, 120); lv_obj_set_style_text_align(u_t1, LV_TEXT_ALIGN_RIGHT, 0);
    u_note = text(c, &hx_f14, C_TEXT, 0, 350, ""); lv_obj_set_width(u_note, FACE_W - 24); lv_label_set_long_mode(u_note, LV_LABEL_LONG_MODE_WRAP);
    button(p, 0, 426, 200, 56, LV_SYMBOL_GPS "  Show on map", map_cb, NULL, false);
    button(p, FACE_W - 200, 426, 200, 56, LV_SYMBOL_PLUS "  New test", new_cb, NULL, true);
}
static void sum_point(int i, const ft_sample_t *s, const ft_status_t &st, float db) {
    char b[64], w[16], d[16] = "";
    if (!s) { set_text_if(u_val[i], "-"); set_text_if(u_sub[i], ""); text_color_if(u_val[i], C_TEXT); return; }
    snprintf(b, sizeof b, "%+.1f dB", db); set_text_if(u_val[i], b); text_color_if(u_val[i], snr_color(db));
    when(w, sizeof w, s);
    if (s->fix && st.have_start) snprintf(d, sizeof d, " \xC2\xB7 %.2f %s", mi_to_unit(ft_dist_mi(st.lat0, st.lon0, s->lat, s->lon)), dist_unit());
    snprintf(b, sizeof b, "sample #%lu at %s%s", (unsigned long)s->idx, w, d); set_text_if(u_sub[i], b);
}
// Summary chart: n samples into at most SUM_N buckets; a bucket shows the mean link of its replies, or a no-reply
// mark if none of its pings got one.
static void sum_chart(const ft_sample_t *all, int n) {
    int nb = n < SUM_N ? n : SUM_N;
    for (int b = 0; b < SUM_N; b++) {
        u_lk[b] = u_nr[b] = LV_CHART_POINT_NONE;
        if (b >= nb) continue;
        int i0 = (int)((int64_t)b * n / nb), i1 = (int)((int64_t)(b + 1) * n / nb), sum = 0, k = 0, v;
        for (int i = i0; i < i1; i++) if (all[i].ok && ft_link4(&all[i], &v)) { sum += v; k++; }
        if (k) u_lk[b] = ch_clamp(sum / k); else u_nr[b] = CH_LO + 4;
    }
    lv_chart_set_point_count(u_chart, (uint32_t)(nb < CHART_MIN ? CHART_MIN : nb));
    lv_obj_set_style_size(u_chart, nb > 60 ? 0 : 6, nb > 60 ? 0 : 6, LV_PART_INDICATOR);   // dots only while they don't crowd
    lv_chart_refresh(u_chart);
    char w[16] = "";
    if (n) when(w, sizeof w, &all[0]);
    set_text_if(u_t0, w);
    w[0] = 0;
    if (n > 1) when(w, sizeof w, &all[n - 1]);
    set_text_if(u_t1, w);
}
static void sum_tick(const ft_status_t &st) {
    if (st.seq == u_seq) return;
    u_seq = st.seq;
    static ft_sample_t *all; static int16_t *scr;
    if (!all) all = (ft_sample_t *)heap_caps_malloc(sizeof(ft_sample_t) * FT_MAX_SAMPLES, MALLOC_CAP_SPIRAM);
    if (!scr) scr = (int16_t *)heap_caps_malloc(sizeof(int16_t) * FT_MAX_SAMPLES, MALLOC_CAP_SPIRAM);
    if (!all || !scr) { set_text_if(u_note, "Not enough memory for the summary."); return; }
    int n = ft_get_samples(all, FT_MAX_SAMPLES, 0);
    ft_stats_t s; ft_stats(all, n, st.have_start, st.lat0, st.lon0, scr, &s);
    char b[256];
    snprintf(b, sizeof b, "%lu", (unsigned long)st.n); set_text_if(u_val[0], b);
    snprintf(b, sizeof b, "%lu with a reply%s", (unsigned long)st.ok, st.n > (uint32_t)n ? " (newest 2000 kept)" : ""); set_text_if(u_sub[0], b);
    if (n) { snprintf(b, sizeof b, "%.0f%%", s.succ_pct); set_text_if(u_val[1], b); } else set_text_if(u_val[1], "-");
    text_color_if(u_val[1], !n ? C_TEXT : s.succ_pct >= 80 ? C_GOOD : s.succ_pct >= 50 ? C_WARN : C_BAD);
    snprintf(b, sizeof b, "%lu traces answered", (unsigned long)s.trace_ok); set_text_if(u_sub[1], b);
    for (int k = 0; k < 2; k++) {
        bool h = k ? s.have_down : s.have_up; float v = k ? s.med_down : s.med_up;
        if (h) { snprintf(b, sizeof b, "%+.1f dB", v); set_text_if(u_val[2 + k], b); text_color_if(u_val[2 + k], snr_color(v)); }
        else { set_text_if(u_val[2 + k], "-"); text_color_if(u_val[2 + k], C_TEXT); }
        set_text_if(u_sub[2 + k], k ? "what you heard the first repeater at" : "what the first repeater heard you at");
    }
    sum_point(4, s.best >= 0 ? &all[s.best] : NULL, st, s.best_db);
    sum_point(5, s.worst >= 0 ? &all[s.worst] : NULL, st, s.worst_db);
    if (s.far >= 0) {
        snprintf(b, sizeof b, "%.2f %s", mi_to_unit(s.far_mi), dist_unit()); set_text_if(u_val[6], b);
        char w[16]; when(w, sizeof w, &all[s.far]); snprintf(b, sizeof b, "from the start, sample #%lu at %s", (unsigned long)all[s.far].idx, w);
        set_text_if(u_sub[6], b);
    } else { set_text_if(u_val[6], "-"); set_text_if(u_sub[6], st.have_start ? "no reply with a GPS fix" : "no GPS fix during the test"); }
    dur(b, sizeof b, st.el_s); set_text_if(u_val[7], b);
    static const char *why[5] = {"", "Stopped by you.", "Reached its time limit.", "Stopped: the radio isn't working.", "Stopped: sample limit."};
    set_text_if(u_sub[7], st.end < 5 ? why[st.end] : "");
    const char *csv = st.sd == FT_SD_OK ? "" : st.sd == FT_SD_NOCARD ? "Not saved: no SD card. " : st.sd == FT_SD_FULL ? "CSV stopped early: card full or size cap. " :
                      st.sd == FT_SD_ERR ? "CSV couldn't be written. " : "";
    if (st.sd == FT_SD_OK) snprintf(b, sizeof b, "Saved to the SD card as fieldtest/%s (%lu rows). Download it from the web dashboard. ", st.file, (unsigned long)st.written);
    else snprintf(b, sizeof b, "%s", csv);
    size_t o = strlen(b);
    if (st.skipped_air && o < sizeof b) snprintf(b + o, sizeof b - o, "%lu ping%s skipped to stay under the 1 %% airtime cap.", (unsigned long)st.skipped_air, st.skipped_air == 1 ? " was" : "s were");
    set_text_if(u_note, b);
    sum_chart(all, n);
}

// ---------- shell ----------
static void tick_cb(lv_timer_t *) {
    if (!o_ov || lv_obj_has_flag(o_ov, LV_OBJ_FLAG_HIDDEN)) return;
    ft_status_t st; ft_get_status(&st);
    hx_status_t hs; hx_get_status(&hs);
    bool live = st.state == FT_RUN || st.state == FT_PAUSED;
    if (live) o_start_ms = 0;
    else if (o_start_ms && now32() - o_start_ms > 2500) { o_start_ms = 0; toast("The test didn't start. Check the target and try again."); setup_check(); }
    int face = (live || o_start_ms) ? 1 : (st.state == FT_DONE && !o_want_setup) ? 2 : 0;
    show_if(v_setup, face == 0); show_if(v_live, face == 1); show_if(v_sum, face == 2);
    static const char *ttl[3] = {"FIELD TEST", "FIELD TEST \xC2\xB7 LIVE", "FIELD TEST \xC2\xB7 RESULTS"};
    set_text_if(o_title, ttl[face]);
    char b[96];
    if (face == 0) snprintf(b, sizeof b, "Walk or drive with the Console and see where a repeater still hears you");
    else snprintf(b, sizeof b, "Target %s \xC2\xB7 every %u s \xC2\xB7 up to %lu min", st.cfg.name[0] ? st.cfg.name : "(none: who hears me only)",
                  st.cfg.interval_s, (unsigned long)(st.cfg.max_s / 60));
    set_text_if(o_sub, b);
    if (face == 1) live_tick(st, hs);
    else if (face == 2) sum_tick(st);
    else {
        static uint32_t last, last_t;
        uint32_t now = now32();
        // repeaters heard while the set-up face is open join the list (not while its list is open under a finger)
        if (now - last_t > 5000 && !lv_dropdown_is_open(s_dd)) { last_t = now; setup_targets(); last = 0; }
        if (now - last > 1000) { last = now; setup_check(); }
    }
}
// Leaving through the rail closes the view (it covers the page area only, so the rail and top bar still work)
static void nav_close_cb(lv_event_t *) { if (o_ov && !lv_obj_has_flag(o_ov, LV_OBJ_FLAG_HIDDEN)) close_cb(NULL); }
static void build(void) {
    o_ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(o_ov);
    lv_obj_set_pos(o_ov, RAIL_W, TOP_H); lv_obj_set_size(o_ov, CONTENT_W, CONTENT_H);
    lv_obj_set_style_bg_color(o_ov, C_BG, 0); lv_obj_set_style_bg_opa(o_ov, LV_OPA_COVER, 0);
    lv_obj_add_flag(o_ov, LV_OBJ_FLAG_CLICKABLE);                   // swallow taps: nothing under it reacts
    lv_obj_remove_flag(o_ov, LV_OBJ_FLAG_SCROLLABLE);
    o_title = text(o_ov, &hx_ox24, C_TEXT, 12, 6, "FIELD TEST");
    lv_obj_set_style_text_letter_space(o_title, 2, 0);
    o_sub = text(o_ov, &hx_f14, C_DIM, 12, 36, ""); one_line(o_sub, 780);
    lv_obj_t *x = button(o_ov, CONTENT_W - 12 - 104, 6, 104, 48, LV_SYMBOL_CLOSE "  Close", close_cb, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(x, 0), &hx_f16, 0);
    const int fy = CONTENT_H - 8 - FACE_H;                         // faces sit under the header
    v_setup = plain(o_ov, 12, fy, FACE_W, FACE_H); build_setup(v_setup);
    v_live = plain(o_ov, 12, fy, FACE_W, FACE_H); build_live(v_live);
    v_sum = plain(o_ov, 12, fy, FACE_W, FACE_H); build_sum(v_sum);
    lv_obj_add_flag(v_live, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(v_sum, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < P_COUNT; i++) if (s_nav[i]) lv_obj_add_event_cb(s_nav[i], nav_close_cb, LV_EVENT_CLICKED, NULL);
    o_tm = lv_timer_create(tick_cb, 250, NULL);
}
extern "C" void ft_ui_open(void) {
    if (!o_ov) build();
    ft_status_t st; ft_get_status(&st);
    if (st.state != FT_RUN && st.state != FT_PAUSED) { setup_targets(); setup_check(); }
    l_seq = u_seq = UINT32_MAX;                                    // redraw everything once
    lv_obj_remove_flag(o_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(o_ov, -1);
    lv_timer_resume(o_tm); tick_cb(o_tm);
}
extern "C" void ft_ui_tick(void) {
    ft_status_t st; ft_get_status(&st);
    mirror_pull(st);
    leg_tick(st);
}
extern "C" bool ft_ui_chip(char *out, size_t n, lv_color_t *dot) {
    ft_status_t st; ft_get_status(&st);
    if (st.state != FT_RUN && st.state != FT_PAUSED) return false;
    snprintf(out, n, "FT %lu%s", (unsigned long)st.n, st.state == FT_PAUSED ? " PAUSED" : st.wait == FT_W_GPS ? " NO FIX" : "");
    *dot = st.state == FT_PAUSED || st.wait ? C_WARN : C_GOOD;
    return true;
}
