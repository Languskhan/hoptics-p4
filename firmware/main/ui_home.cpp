#include "ui_int.h"
#include "map.h"
#include "net.h"
#include "mqtt_obs.h"

// ================= HOME: ops overview =================
#define H_DOTS 80
typedef struct { lv_obj_t *val, *sub; } kpi_t;
static kpi_t h_k[5];
static lv_obj_t *h_att_hdr, *h_att_btn[3], *h_att_tag[3], *h_att_title[3], *h_att_sub[3], *h_att_foot;
static lv_obj_t *h_radar, *h_dot[H_DOTS], *h_me, *h_rlbl;
static frow_t h_fr[6]; static lv_obj_t *h_fhdr, *h_fempty;
static lv_obj_t *h_tick[3];

void build_home(lv_obj_t *pg) {
    static const char *kt[5] = {"Packets / min", "Repeaters heard", "Noise floor", "My airtime", "Uplinks"};
    for (int i = 0; i < 5; i++) {
        lv_obj_t *t = panel(pg, 10 + i * 182, 10, 172, 96);
        text(t, &hx_f14, C_DIM, 0, 0, kt[i]);
        h_k[i].val = text(t, &hx_f24, C_TEXT, 0, 19, "-");
        h_k[i].sub = text(t, &hx_f14, C_MUTE, 0, 54, "");
        lv_obj_set_width(h_k[i].sub, 152); lv_label_set_long_mode(h_k[i].sub, LV_LABEL_LONG_DOT);
    }
    // needs attention
    lv_obj_t *a = panel(pg, 10, 116, 280, 348);
    h_att_hdr = text(a, &hx_f16, C_TEXT, 0, 0, "");
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = lv_button_create(a);
        lv_obj_set_pos(b, 0, 28 + i * 86); lv_obj_set_size(b, 260, 78);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x262B31), 0); lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_radius(b, 8, 0); lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_pad_all(b, 8, 0);
        h_att_tag[i] = text(b, &hx_f14, C_BAD, 0, 0, "");
        h_att_title[i] = text(b, &hx_f16, C_TEXT, 0, 18, ""); lv_obj_set_width(h_att_title[i], 242); lv_label_set_long_mode(h_att_title[i], LV_LABEL_LONG_DOT);
        h_att_sub[i] = text(b, &hx_f14, C_DIM, 0, 41, ""); lv_obj_set_width(h_att_sub[i], 242); lv_label_set_long_mode(h_att_sub[i], LV_LABEL_LONG_DOT);
        lv_obj_add_event_cb(b, attn_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
        h_att_btn[i] = b;
    }
    h_att_foot = text(a, &hx_f14, C_MUTE, 0, 308, "");
    lv_obj_add_flag(h_att_foot, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(h_att_foot, 16);
    lv_obj_add_event_cb(h_att_foot, goto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)P_ALERTS);
    lv_obj_set_width(h_att_foot, 260); lv_label_set_long_mode(h_att_foot, LV_LABEL_LONG_WRAP);
    // radar: contacts with a position, around you
    h_radar = panel(pg, 300, 116, 330, 348);
    lv_obj_set_style_bg_color(h_radar, lv_color_hex(0x1A2026), 0); lv_obj_set_style_pad_all(h_radar, 0, 0);
    lv_obj_add_event_cb(h_radar, goto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)P_MAP);
    for (int r = 75; r <= 150; r += 75) {
        lv_obj_t *c = lv_obj_create(h_radar);
        lv_obj_set_size(c, r * 2, r * 2); lv_obj_set_pos(c, 165 - r, 174 - r);
        lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(c, C_LINE, 0); lv_obj_set_style_border_width(c, 1, 0); no_click(c);
    }
    for (int i = 0; i < H_DOTS; i++) {
        lv_obj_t *d = lv_obj_create(h_radar);
        lv_obj_set_size(d, 10, 10); lv_obj_set_style_radius(d, 5, 0); lv_obj_set_style_border_width(d, 0, 0);
        no_click(d); lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN); h_dot[i] = d;
    }
    h_me = lv_obj_create(h_radar);
    lv_obj_set_size(h_me, 16, 16); lv_obj_set_pos(h_me, 157, 166); lv_obj_set_style_radius(h_me, 8, 0);
    lv_obj_set_style_bg_color(h_me, C_ACC, 0); lv_obj_set_style_border_color(h_me, C_BG, 0); lv_obj_set_style_border_width(h_me, 3, 0); no_click(h_me);
    h_rlbl = text(h_radar, &hx_f14, C_TEXT, 10, 8, "");
    lv_obj_t *op = text(h_radar, &hx_f14, C_DIM, 0, 0, "Tap to open map"); lv_obj_align(op, LV_ALIGN_BOTTOM_RIGHT, -10, -8);
    // my fleet
    lv_obj_t *f = panel(pg, 640, 116, 278, 348);
    h_fhdr = text(f, &hx_f16, C_TEXT, 0, 0, "My fleet");
    frows_build(f, h_fr, 6, 28, 258);
    h_fempty = text(f, &hx_f14, C_DIM, 0, 30, "No devices marked yet.\n\nOpen Fleet and tap Add next to your own repeaters and radios. They show up here with their status.");
    lv_obj_set_width(h_fempty, 258); lv_label_set_long_mode(h_fempty, LV_LABEL_LONG_WRAP);
    // live packets
    lv_obj_t *t = panel(pg, 10, 474, 908, 64); lv_obj_set_style_pad_ver(t, 5, 0);
    text(t, &hx_f14, C_DIM, 0, 0, "LIVE");
    for (int i = 0; i < 3; i++) {
        h_tick[i] = text(t, &hx_f14, i ? C_DIM : C_SOFT, 56, i * 18, "");
        lv_obj_set_width(h_tick[i], 820); lv_label_set_long_mode(h_tick[i], LV_LABEL_LONG_CLIP);
    }
    lv_label_set_text(h_tick[0], "Listening on SMF...");
}

static void home_render(const hx_status_t *st) {
    char b[96];
    // KPIs
    snprintf(b, sizeof b, "%lu", (unsigned long)s_ops.ppm); lv_label_set_text(h_k[0].val, b);
    if (s_ops.mins >= 5) snprintf(b, sizeof b, "avg %lu over %d min", (unsigned long)s_ops.ppm_avg, s_ops.mins);
    else snprintf(b, sizeof b, "last 60 s");
    lv_label_set_text(h_k[0].sub, b);
    if (st->clock_set) snprintf(b, sizeof b, "%d of %d", s_ops.rpt_heard, s_ops.rpt_total); else snprintf(b, sizeof b, "%d known", s_ops.rpt_total);
    lv_label_set_text(h_k[1].val, b); lv_label_set_text(h_k[1].sub, st->clock_set ? "in the last hour" : "waiting for clock");
    if (st->noise_floor) snprintf(b, sizeof b, "%d dBm", st->noise_floor); else snprintf(b, sizeof b, "-");
    lv_label_set_text(h_k[2].val, b);
    bool noisy = s_ops.mins >= 10 && s_ops.nf && s_ops.nf_avg && s_ops.nf >= s_ops.nf_avg + 6;
    lv_obj_set_style_text_color(h_k[2].val, noisy ? C_WARN : C_TEXT, 0);
    if (s_ops.nf_avg) snprintf(b, sizeof b, "usually %d dBm", s_ops.nf_avg); else snprintf(b, sizeof b, "building a baseline");
    lv_label_set_text(h_k[2].sub, b);
    float busy = st->uptime_s ? 100.0f * st->airtime_ms / (st->uptime_s * 1000.0f) : 0;
    snprintf(b, sizeof b, "%.2f%%", busy); lv_label_set_text(h_k[3].val, b);
    lv_label_set_text(h_k[3].sub, "of time, since start");
    net_status_t nst; net_get_status(&nst);
    if (!nst.connected) { lv_label_set_text(h_k[4].val, "Offline"); lv_label_set_text(h_k[4].sub, nst.enabled ? "Wi-Fi connecting" : "Wi-Fi off"); }
    else { snprintf(b, sizeof b, "%d of %d", s_ops.up_ok, s_ops.up_on); lv_label_set_text(h_k[4].val, s_ops.up_on ? b : "Wi-Fi"); lv_label_set_text(h_k[4].sub, !s_ops.up_on ? "no MQTT servers on" : s_ops.up_ok == s_ops.up_on ? "MQTT servers up" : s_ops.up_late ? "a server is down" : "MQTT connecting"); }
    lv_obj_set_style_text_color(h_k[4].val, (nst.connected && s_ops.up_late) ? C_WARN : C_TEXT, 0);

    // needs attention
    if (s_attn_n) snprintf(b, sizeof b, "Needs attention \xC2\xB7 %d", s_attn_n); else snprintf(b, sizeof b, "Needs attention");
    lv_label_set_text(h_att_hdr, b);
    for (int i = 0; i < 3; i++) {
        if (i >= s_attn_n) { lv_obj_add_flag(h_att_btn[i], LV_OBJ_FLAG_HIDDEN); continue; }
        const attn_t *a = &s_attn[i];
        lv_label_set_text(h_att_tag[i], a->tag); lv_obj_set_style_text_color(h_att_tag[i], a->c, 0);
        lv_label_set_text(h_att_title[i], a->title); lv_label_set_text(h_att_sub[i], a->sub);
        lv_obj_set_style_border_color(h_att_btn[i], a->c, 0); lv_obj_set_style_border_opa(h_att_btn[i], LV_OPA_50, 0);
        lv_obj_clear_flag(h_att_btn[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (!s_attn_n) lv_label_set_text(h_att_foot, "All normal. Nothing needs you right now.");
    else if (s_attn_n > 3) { snprintf(b, sizeof b, "+%d more  \xC2\xB7  tap to see all", s_attn_n - 3); lv_label_set_text(h_att_foot, b); }
    else lv_label_set_text(h_att_foot, "Everything else is normal");
    lv_obj_set_y(h_att_foot, s_attn_n ? 308 : 30);

    // radar: centre on our GPS fix, else on the average of positioned contacts
    double la0 = 0, lo0 = 0; int np = 0;
    if (st->gps_fix) { la0 = st->lat; lo0 = st->lon; }
    else { for (int i = 0; i < s_oc_n; i++) if (s_oc[i].lat || s_oc[i].lon) { la0 += s_oc[i].lat / 1e6; lo0 += s_oc[i].lon / 1e6; np++; } if (np) { la0 /= np; lo0 /= np; } }
    static const int R[] = {3, 5, 10, 25, 50, 100};                 // ring radius in miles (US users)
    double kx = cos(la0 * M_PI / 180) * 111.32;
    EXT_RAM_BSS_ATTR static float dist[HX_CONTACTS_MAX]; int nd = 0;
    for (int i = 0; i < s_oc_n; i++) if ((s_oc[i].lat || s_oc[i].lon) && (!st->clock_set || age_s(st, s_oc[i].last_heard) <= 86400)) {   // no clock yet: ages unknown, use all
        double dx = (s_oc[i].lon / 1e6 - lo0) * kx, dy = (s_oc[i].lat / 1e6 - la0) * 110.57;
        float d = (float)sqrt(dx * dx + dy * dy);
        int j = nd++; while (j > 0 && dist[j - 1] > d) { dist[j] = dist[j - 1]; j--; } dist[j] = d;   // keep sorted
    }
    double far = nd ? dist[(nd * 8) / 10 < nd ? (nd * 8) / 10 : nd - 1] : 0;
    far /= 1.609344;                                             // km -> miles
    int rk = R[5]; for (int i = 0; i < 6; i++) if (far <= R[i]) { rk = R[i]; break; }
    double scale = 150.0 / (rk * 1.609344);                      // px per km
    int k = 0;
    for (int pass = 0; pass < 2; pass++)                         // fleet last so it draws on top
        for (int i = 0; i < s_oc_n && k < H_DOTS; i++) {
            const hx_contact_t *c = &s_oc[i];
            if (!c->lat && !c->lon) continue;
            bool mine = mine_find(c->pub) >= 0;
            if ((pass == 1) != mine) continue;
            double dx = (c->lon / 1e6 - lo0) * kx * scale, dy = (c->lat / 1e6 - la0) * 110.57 * scale;
            if (dx * dx + dy * dy > 160.0 * 160.0) continue;
            int mi = mine_find(c->pub);
            uint32_t ag = age_s(st, (mi >= 0 && s_mine_relay[mi] > c->last_heard) ? s_mine_relay[mi] : c->last_heard);
            bool recent = ag <= 3600, known = ag != UINT32_MAX;
            lv_color_t col = !mine ? (recent ? C_SOFT : C_FAINT)
                           : (infra(c->type) && known && ag > MINE_DOWN_S) ? C_BAD
                           : (infra(c->type) && known && ag > MINE_QUIET_S) ? C_WARN : C_ACC;
            int sz = mine ? 14 : 10;
            lv_obj_t *d = h_dot[k++];
            lv_obj_set_size(d, sz, sz); lv_obj_set_style_radius(d, sz / 2, 0);
            lv_obj_set_pos(d, 165 + (int)dx - sz / 2, 174 - (int)dy - sz / 2);
            lv_obj_set_style_bg_color(d, col, 0); lv_obj_clear_flag(d, LV_OBJ_FLAG_HIDDEN);
        }
    for (; k < H_DOTS; k++) lv_obj_add_flag(h_dot[k], LV_OBJ_FLAG_HIDDEN);
    if (st->gps_fix) { lv_obj_clear_flag(h_me, LV_OBJ_FLAG_HIDDEN); snprintf(b, sizeof b, "Around you \xC2\xB7 %d mi", rk); }
    else { lv_obj_add_flag(h_me, LV_OBJ_FLAG_HIDDEN); snprintf(b, sizeof b, np ? "No GPS fix \xC2\xB7 %d mi" : "No positions yet", rk); }
    lv_label_set_text(h_rlbl, b);

    // fleet
    if (!s_fv_n) snprintf(b, sizeof b, "My fleet");
    else if (s_fv_bad) snprintf(b, sizeof b, "My fleet \xC2\xB7 %d need%s you", s_fv_bad, s_fv_bad == 1 ? "s" : "");
    else snprintf(b, sizeof b, "My fleet \xC2\xB7 all OK");
    lv_label_set_text(h_fhdr, b);
    frows_fill(h_fr, 6, h_fempty);
}

static void home_packets(const hx_pkt_t *pk, int pn, const hx_status_t *st, uint64_t now_ms) {
    char line[128];
    for (int i = 0; i < 3; i++) {
        if (i < pn) { pkt_line(line, sizeof line, &pk[i], st, now_ms, false); lv_label_set_text(h_tick[i], line); }
        else if (i) lv_label_set_text(h_tick[i], "");
    }
}

// ================= MAP extras: side drawer (Fleet / Packets) and attention banner =================
#define MAP_DRAWER 300
static lv_obj_t *m_kpi, *m_tab[2], *m_fleet, *m_fempty, *m_pk, *m_banner, *m_banner_l;
static frow_t m_fr[9]; static int m_tabsel;
static void map_tab_set(int sel) {
    m_tabsel = sel;
    for (int i = 0; i < 2; i++) {
        lv_obj_set_style_bg_color(m_tab[i], i == m_tabsel ? C_LINE : C_CARD, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(m_tab[i], 0), i == m_tabsel ? C_TEXT : C_DIM, 0);
    }
    if (m_tabsel == 0) { lv_obj_clear_flag(m_fleet, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(m_pk, LV_OBJ_FLAG_HIDDEN); }
    else { lv_obj_add_flag(m_fleet, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(m_pk, LV_OBJ_FLAG_HIDDEN); }
}
static void map_tab_cb(lv_event_t *e) { map_tab_set((int)(intptr_t)lv_event_get_user_data(e)); }
void build_map_extras(lv_obj_t *pg) {
    int mw = CONTENT_W - MAP_DRAWER;
    lv_obj_t *d = box(pg, mw, 0, MAP_DRAWER, CONTENT_H, C_CARD);
    lv_obj_set_style_radius(d, 0, 0); lv_obj_set_style_border_width(d, 0, 0); lv_obj_set_style_pad_all(d, 10, 0);
    m_kpi = text(d, &hx_f14, C_SOFT, 0, 0, ""); lv_obj_set_width(m_kpi, 280);
    for (int i = 0; i < 2; i++) {
        m_tab[i] = button(d, i * 142, 44, 138, 44, i ? "Packets" : "Fleet", map_tab_cb, (void *)(intptr_t)i, false);
        lv_obj_set_style_text_font(lv_obj_get_child(m_tab[i], 0), &hx_f16, 0);
    }
    m_fleet = lv_obj_create(d);
    lv_obj_set_pos(m_fleet, 0, 100); lv_obj_set_size(m_fleet, 280, 428);
    lv_obj_set_style_bg_opa(m_fleet, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(m_fleet, 0, 0); lv_obj_set_style_pad_all(m_fleet, 0, 0); no_click(m_fleet);
    frows_build(m_fleet, m_fr, 9, 0, 280);
    m_fempty = text(m_fleet, &hx_f14, C_DIM, 0, 0, "No devices marked yet. Open Fleet and tap Add next to your own nodes.");
    lv_obj_set_width(m_fempty, 280); lv_label_set_long_mode(m_fempty, LV_LABEL_LONG_WRAP);
    m_pk = text(d, &hx_f14, C_SOFT, 0, 100, "Listening on SMF...");
    lv_obj_set_size(m_pk, 280, 428); lv_label_set_long_mode(m_pk, LV_LABEL_LONG_CLIP);
    map_tab_set(0);
    m_banner = lv_button_create(pg);
    lv_obj_set_pos(m_banner, 12, CONTENT_H - 48 - 36); lv_obj_set_size(m_banner, mw - 24 - 220, 48);
    lv_obj_set_style_bg_color(m_banner, lv_color_hex(0x262B31), 0); lv_obj_set_style_shadow_width(m_banner, 0, 0);
    lv_obj_set_style_border_width(m_banner, 1, 0); lv_obj_set_style_radius(m_banner, 10, 0);
    m_banner_l = text(m_banner, &hx_f16, C_TEXT, 0, 0, ""); lv_obj_set_width(m_banner_l, mw - 24 - 220 - 32);
    lv_label_set_long_mode(m_banner_l, LV_LABEL_LONG_DOT); lv_obj_align(m_banner_l, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_add_event_cb(m_banner, goto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)P_ALERTS);   // full list
    lv_obj_add_flag(m_banner, LV_OBJ_FLAG_HIDDEN);
}
static void map_extras_render(const hx_status_t *st) {
    char b[160];
    snprintf(b, sizeof b, "%lu pkt/min \xC2\xB7 %d/%d repeaters\nnoise %d dBm \xC2\xB7 uplinks %d/%d", (unsigned long)s_ops.ppm, s_ops.rpt_heard, s_ops.rpt_total,
             st->noise_floor, s_ops.up_ok, s_ops.up_on);
    lv_label_set_text(m_kpi, b);
    frows_fill(m_fr, 9, m_fempty);
    if (s_attn_n) {
        if (s_attn_n == 1) snprintf(b, sizeof b, "%s: %s", s_attn[0].tag, s_attn[0].title);
        else snprintf(b, sizeof b, "%d need attention \xC2\xB7 %s \xC2\xB7 %s", s_attn_n, s_attn[0].title, s_attn[1].title);
        lv_label_set_text(m_banner_l, b);
        lv_obj_set_style_border_color(m_banner, s_attn[0].c, 0);
        lv_obj_clear_flag(m_banner, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(m_banner);
    } else lv_obj_add_flag(m_banner, LV_OBJ_FLAG_HIDDEN);
}
static void map_packets(const hx_pkt_t *pk, int pn, const hx_status_t *st, uint64_t now_ms) {
    EXT_RAM_BSS_ATTR static char buf[2400]; size_t o = 0; buf[0] = 0;
    char line[128];
    for (int i = 0; i < pn && i < 22 && o < sizeof buf - 130; i++) { pkt_line(line, sizeof line, &pk[i], st, now_ms, true); o += snprintf(buf + o, sizeof buf - o, "%s\n", line); }
    lv_label_set_text(m_pk, pn ? buf : "Listening on SMF...");
}
// ---- ticks (called every 250 ms by ui.cpp) ----
void home_tick(const ui_ctx_t *c) {
    if (c->changed || c->page_new) home_packets(c->pk, c->pn, &c->st, c->now_ms);
    if (s_page == P_HOME && (c->second || c->page_new)) home_render(&c->st);
}
void map_extras_tick(const ui_ctx_t *c) {
    if (s_page != P_MAP) return;
    if (c->changed || c->page_new) map_packets(c->pk, c->pn, &c->st, c->now_ms);
    if (c->second || c->page_new) map_extras_render(&c->st);
}
