// Top bar and navigation rail (see ui_int.h). Everything is built once; the 1 Hz update only touches labels
// whose text changed (set_text_if) and the colours of four status dots.
#include "ui_int.h"
LV_IMAGE_DECLARE(hx_logo);
#include "net.h"
#include "ui_fieldtest.h"   // [FT]

static const char *NAV_ICON[P_COUNT] = {LV_SYMBOL_HOME, LV_SYMBOL_GPS, LV_SYMBOL_LIST, LV_SYMBOL_ENVELOPE,
                                        LV_SYMBOL_SHUFFLE, LV_SYMBOL_WIFI, LV_SYMBOL_WARNING, LV_SYMBOL_SETTINGS};
static const char *NAV_TEXT[P_COUNT] = {"HOME", "MAP", "FLEET", "CHATS", "REGION", "RADIO", "ALERTS", "SETTINGS"};
#define NAV_STEP 68
#define NAV_H 64
#define CHIPS_W 680                     // chip row: x 330..1010, so the node name keeps at least 120 px

typedef struct { lv_obj_t *box, *dot, *lbl; } chip_t;
static lv_obj_t *s_top, *s_top_name, *s_top_sub, *s_clock, *s_rail_bar, *s_chips;
static lv_obj_t *s_nav_icon[P_COUNT], *s_nav_text[P_COUNT];
static chip_t s_wifi, s_gps, s_rxtx, s_mqtt, s_ft;   // [FT] s_ft: field test running

static void nav_cb(lv_event_t *e) { show_page((int)(intptr_t)lv_event_get_user_data(e)); }

static chip_t chip_new(lv_obj_t *row, bool dot) {
    chip_t c = {};
    c.box = lv_obj_create(row);
    lv_obj_set_size(c.box, LV_SIZE_CONTENT, 28);
    lv_obj_set_style_bg_color(c.box, C_CARD, 0); lv_obj_set_style_bg_opa(c.box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(c.box, 1, 0); lv_obj_set_style_border_color(c.box, C_LINE, 0); lv_obj_set_style_radius(c.box, 4, 0);
    lv_obj_set_style_pad_hor(c.box, 9, 0); lv_obj_set_style_pad_ver(c.box, 0, 0); lv_obj_set_style_pad_column(c.box, 7, 0);
    lv_obj_set_flex_flow(c.box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c.box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    no_click(c.box);
    if (dot) {
        c.dot = lv_obj_create(c.box);
        lv_obj_set_size(c.dot, 8, 8); lv_obj_set_style_radius(c.dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(c.dot, 0, 0); lv_obj_set_style_bg_opa(c.dot, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(c.dot, C_FAINT, 0);
        no_click(c.dot);
    }
    c.lbl = lv_label_create(c.box);
    lv_obj_set_style_text_font(c.lbl, &hx_mono12, 0); lv_obj_set_style_text_color(c.lbl, C_SOFT, 0);
    lv_label_set_text(c.lbl, "");
    return c;
}
static void dot_color(const chip_t *c, lv_color_t col) {
    if (c->dot && !lv_color_eq(lv_obj_get_style_bg_color(c->dot, 0), col)) lv_obj_set_style_bg_color(c->dot, col, 0);
}
static void thousands(char *out, size_t n, uint32_t v) {          // 1284 -> "1,284"
    char d[12]; int len = snprintf(d, sizeof d, "%lu", (unsigned long)v), o = 0;
    for (int i = 0; i < len && o + 2 < (int)n; i++) { out[o++] = d[i]; if ((len - 1 - i) % 3 == 0 && i != len - 1) out[o++] = ','; }
    out[o] = 0;
}

void build_chrome(lv_obj_t *scr) {
    lv_obj_t *top = s_top = lv_obj_create(scr);
    lv_obj_set_pos(top, 0, 0); lv_obj_set_size(top, 1024, TOP_H);
    lv_obj_set_style_bg_color(top, C_RAIL, 0); lv_obj_set_style_bg_opa(top, LV_OPA_COVER, 0); lv_obj_set_style_radius(top, 0, 0);
    lv_obj_set_style_border_width(top, 1, 0); lv_obj_set_style_border_side(top, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(top, C_LINE, 0);
    lv_obj_set_style_pad_all(top, 0, 0);
    no_click(top);

    lv_obj_t *g = lv_image_create(top);                              // logo: the Hoptics mark (hx_logo.c) + HOPTICS
    lv_image_set_src(g, &hx_logo); lv_obj_set_pos(g, 12, 9); no_click(g);
    if (hx_th()->night) {                                            // Night red: the mark in the theme's red, no cyan
        lv_obj_set_style_image_recolor(g, C_ACC, 0); lv_obj_set_style_image_recolor_opa(g, LV_OPA_COVER, 0);
    }
    lv_obj_t *logo = text(top, &hx_ox24, C_ACC, 52, 11, "HOPTICS");
    lv_obj_set_style_text_letter_space(logo, 3, 0);

    s_top_name = text(top, &hx_f18, C_TEXT, 200, 5, "");
    one_line(s_top_name, 300);   // never runs into the chips
    s_top_sub = text(top, &hx_mono12, C_DIM, 200, 30, "");
    one_line(s_top_sub, 300);

    // status chips + clock, right-aligned in a fixed-width row: a content-sized row with END alignment measured only
    // the clock and clipped the chips that grew to its left
    lv_obj_t *row = lv_obj_create(top);
    lv_obj_set_size(row, CHIPS_W, TOP_H - 1);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(row, 0, 0); lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(row, LV_ALIGN_RIGHT_MID, -14, 0);
    no_click(row); s_chips = row;
    s_wifi = chip_new(row, true); s_gps = chip_new(row, true); s_rxtx = chip_new(row, false); s_mqtt = chip_new(row, true);
    s_ft = chip_new(row, true);                                      // [FT] tap: open the field test view
    lv_obj_add_flag(s_ft.box, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(s_ft.box, 10);
    lv_obj_set_style_border_color(s_ft.box, C_ACC, LV_STATE_PRESSED);
    lv_obj_add_event_cb(s_ft.box, [](lv_event_t *) { ft_ui_open(); }, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(s_ft.box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_to_index(s_ft.box, 0);                               // leftmost chip
    lv_obj_add_flag(s_mqtt.box, LV_OBJ_FLAG_HIDDEN);
    s_clock = lv_label_create(row);
    lv_obj_set_style_text_font(s_clock, &hx_ox24, 0); lv_obj_set_style_text_color(s_clock, C_TEXT, 0);
    lv_obj_set_style_pad_left(s_clock, 6, 0);
    lv_label_set_text(s_clock, "--:--");
    lv_obj_add_flag(s_clock, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(s_clock, 10);   // tap the clock: Shack page
    lv_obj_add_event_cb(s_clock, [](lv_event_t *) { shack_open(); }, LV_EVENT_CLICKED, NULL);

    lv_obj_t *rail = lv_obj_create(scr);
    lv_obj_set_pos(rail, 0, TOP_H); lv_obj_set_size(rail, RAIL_W, 600 - TOP_H);
    lv_obj_set_style_bg_color(rail, C_RAIL, 0); lv_obj_set_style_bg_opa(rail, LV_OPA_COVER, 0); lv_obj_set_style_radius(rail, 0, 0);
    lv_obj_set_style_border_width(rail, 1, 0); lv_obj_set_style_border_side(rail, LV_BORDER_SIDE_RIGHT, 0); lv_obj_set_style_border_color(rail, C_LINE, 0);
    lv_obj_set_style_pad_all(rail, 0, 0); lv_obj_remove_flag(rail, LV_OBJ_FLAG_SCROLLABLE);
    lv_color_t tint = lv_color_mix(C_ACC, C_RAIL, 40);
    for (int i = 0; i < P_COUNT; i++) {
        lv_obj_t *b = lv_button_create(rail);
        lv_obj_set_pos(b, 7, 4 + i * NAV_STEP); lv_obj_set_size(b, RAIL_W - 14, NAV_H);
        lv_obj_set_style_bg_color(b, tint, 0); lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(b, 0, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_radius(b, 6, 0);
        lv_obj_set_style_pad_all(b, 0, 0);
        s_nav_icon[i] = text(b, &hx_f20, C_DIM, 0, 0, NAV_ICON[i]);
        lv_obj_align(s_nav_icon[i], LV_ALIGN_TOP_MID, 0, 9);
        s_nav_text[i] = text(b, &hx_ox14, C_DIM, 0, 0, NAV_TEXT[i]);
        lv_obj_set_style_text_letter_space(s_nav_text[i], 1, 0);
        lv_obj_align(s_nav_text[i], LV_ALIGN_BOTTOM_MID, 0, -8);
        lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_nav[i] = b;
        if (i == P_CHAT || i == P_ALERTS) {                                // count bubble: unread chats / open alerts
            lv_obj_t *bd = lv_label_create(b);
            lv_obj_set_style_bg_color(bd, i == P_CHAT ? C_ACC : C_WARN, 0); lv_obj_set_style_bg_opa(bd, LV_OPA_COVER, 0);
            lv_obj_set_style_text_color(bd, C_ON_ACC, 0); lv_obj_set_style_text_font(bd, &hx_ox14, 0);
            lv_obj_set_style_radius(bd, 9, 0); lv_obj_set_style_pad_hor(bd, 6, 0); lv_obj_set_style_pad_ver(bd, 1, 0);
            lv_obj_align(bd, LV_ALIGN_TOP_RIGHT, -8, 4); lv_obj_add_flag(bd, LV_OBJ_FLAG_HIDDEN);
            s_badge[i] = bd;
        }
    }
    s_rail_bar = lv_obj_create(rail);                                  // accent bar on the left edge of the active item
    lv_obj_set_size(s_rail_bar, 3, NAV_H - 16);
    lv_obj_set_style_bg_color(s_rail_bar, C_ACC, 0); lv_obj_set_style_bg_opa(s_rail_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_rail_bar, 0, 0); lv_obj_set_style_radius(s_rail_bar, 1, 0);
    no_click(s_rail_bar);
}

// Called once the pages exist: the top bar goes above them (still below the keyboard and the full-screen
// overlays built later), so a page slid up for the keyboard passes under the bar instead of over it.
void chrome_raise(void) { if (s_top) lv_obj_move_foreground(s_top); }

void chrome_page(int p) {
    for (int i = 0; i < P_COUNT; i++) {
        bool on = i == p;
        lv_obj_set_style_bg_opa(s_nav[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(s_nav_icon[i], on ? C_ACC : C_DIM, 0);
        lv_obj_set_style_text_color(s_nav_text[i], on ? C_TEXT : C_DIM, 0);
    }
    if (p >= 0 && p < P_COUNT) lv_obj_set_pos(s_rail_bar, 0, 4 + p * NAV_STEP + 8);
}

void badges_update(void) {
    int u = chat_unread_total(), a = s_attn_n;
    lv_obj_t *bc = s_badge[P_CHAT], *ba = s_badge[P_ALERTS];
    char t[12];
    if (bc) { if (u) { snprintf(t, sizeof t, "%d", u > 99 ? 99 : u); set_text_if(bc, t); } show_if(bc, u != 0); }
    if (ba) { if (a) { snprintf(t, sizeof t, "%d", a > 99 ? 99 : a); set_text_if(ba, t); } show_if(ba, a != 0); }
}

void chrome_tick(const ui_ctx_t *c) {
    if (!c->second && !c->page_new) return;                            // everything here changes at most once a second
    const hx_status_t &st = c->st;
    char b[64], n1[16], n2[16];
    set_text_if(s_top_name, st.named ? st.name : "(unnamed)");

    net_status_t nst; net_get_status(&nst);
    if (!nst.enabled) { set_text_if(s_wifi.lbl, "WIFI OFF"); dot_color(&s_wifi, C_FAINT); }
    else if (nst.connected) {
        if (nst.rssi < 0) snprintf(b, sizeof b, "WIFI %d", nst.rssi); else snprintf(b, sizeof b, "WIFI");
        set_text_if(s_wifi.lbl, b); dot_color(&s_wifi, C_GOOD);
    } else { set_text_if(s_wifi.lbl, nst.have_creds ? "WIFI JOINING" : "WIFI NOT SET"); dot_color(&s_wifi, nst.have_creds ? C_WARN : C_FAINT); }

    if (st.gps_fix) { snprintf(b, sizeof b, "GPS %u SAT", st.sats); set_text_if(s_gps.lbl, b); dot_color(&s_gps, C_GOOD); }
    else if (st.gps_data) { set_text_if(s_gps.lbl, "GPS SEARCHING"); dot_color(&s_gps, C_WARN); }
    else { set_text_if(s_gps.lbl, "NO GPS"); dot_color(&s_gps, C_FAINT); }

    thousands(n1, sizeof n1, st.rx); thousands(n2, sizeof n2, st.tx);
    snprintf(b, sizeof b, "RX %s  TX %s", n1, n2); set_text_if(s_rxtx.lbl, b);

    { ft_ui_tick(); lv_color_t fc; bool on = ft_ui_chip(b, sizeof b, &fc); show_if(s_ft.box, on); if (on) { set_text_if(s_ft.lbl, b); dot_color(&s_ft, fc); } }   // [FT]
    show_if(s_mqtt.box, s_ops.up_on > 0);
    if (s_ops.up_on) {
        snprintf(b, sizeof b, "MQTT %d/%d", s_ops.up_ok, s_ops.up_on); set_text_if(s_mqtt.lbl, b);
        dot_color(&s_mqtt, s_ops.up_ok == s_ops.up_on ? C_GOOD : (nst.connected && s_ops.up_late) ? C_BAD : C_WARN);
    }

    char tb[8] = "--:--";
    if (st.clock_set) { time_t t = st.clock; struct tm tm; localtime_r(&t, &tm); strftime(tb, sizeof tb, "%H:%M", &tm); }
    set_text_if(s_clock, tb);
    // name and sub line end where the chips start (the chips grow with "WIFI JOINING", MQTT, big RX counts)
    int32_t cx = lv_obj_get_x(s_clock);                                // leftmost shown chip (layout from the last tick)
    for (uint32_t i = 0; i < lv_obj_get_child_count(s_chips); i++) {
        lv_obj_t *ch = lv_obj_get_child(s_chips, (int32_t)i);
        if (!lv_obj_has_flag(ch, LV_OBJ_FLAG_HIDDEN)) { cx = lv_obj_get_x(ch); break; }
    }
    int32_t nw = lv_obj_get_x(s_chips) + cx - 200 - 12; nw = nw < 120 ? 120 : nw > 300 ? 300 : nw;
    if (lv_obj_get_width(s_top_name) != nw) { lv_obj_set_width(s_top_name, nw); lv_obj_set_width(s_top_sub, nw); }
    // sub line: drop "COMPANION" when the chips leave less than its 259 px (mono12), so the frequency still shows
    const char *tag = st.preset < HX_PRESET_N ? HX_PRESETS[st.preset].tag : "CUSTOM";
    int need = 262 + ((int)strlen(tag) - 3) * 8;                       // mono12 is about 7.2 px a character
    if (st.radio_ok) snprintf(b, sizeof b, nw >= need ? "%.8s \xC2\xB7 COMPANION \xC2\xB7 %s %.3f" : "%.8s \xC2\xB7 %s %.3f", st.pub_hex, tag, st.freq);
    else snprintf(b, sizeof b, "%.8s \xC2\xB7 LORA RADIO NOT FOUND", st.pub_hex);
    set_text_if(s_top_sub, b);
    text_color_if(s_top_sub, st.radio_ok ? C_DIM : C_BAD);
    badges_update();
}
