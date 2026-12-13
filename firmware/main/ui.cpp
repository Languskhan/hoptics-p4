// Hoptics P4 Console UI v1 (1024x600). Runs entirely in the LVGL task: callbacks and the refresh timer
// already hold the LVGL lock. Data comes only from node.h snapshots; nothing here touches MeshCore.
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "node.h"
#include "hw.h"
#include "ui.h"
#include "esp_attr.h"
#include "esp_app_desc.h"
#include "net.h"
#include "web.h"
#include "map.h"

// ---- look ----
#define C_BG    lv_color_hex(0x0B0F14)
#define C_RAIL  lv_color_hex(0x0E151D)
#define C_CARD  lv_color_hex(0x121A24)
#define C_LINE  lv_color_hex(0x1F2C3A)
#define C_TEXT  lv_color_hex(0xD8E1EA)
#define C_DIM   lv_color_hex(0x7A8A9A)
#define C_ACC   lv_color_hex(0x22D3EE)
#define C_OK    lv_color_hex(0x34D399)
#define C_WARN  lv_color_hex(0xF59E0B)
#define C_BAD   lv_color_hex(0xEF4444)
#define C_MINE  lv_color_hex(0x0E3A4A)

#define RAIL_W 96
#define TOP_H 52
#define CONTENT_W (1024 - RAIL_W)
#define CONTENT_H (600 - TOP_H)
#define KB_H 250

enum { P_HOME, P_CHAT, P_MAP, P_CONTACTS, P_RADIO, P_SETTINGS, P_COUNT };
static const char *NAV[P_COUNT] = {LV_SYMBOL_HOME "\nHome", LV_SYMBOL_ENVELOPE "\nChat", LV_SYMBOL_IMAGE "\nMap", LV_SYMBOL_LIST "\nContacts",
                                   LV_SYMBOL_WIFI "\nRadio", LV_SYMBOL_SETTINGS "\nSettings"};

static lv_obj_t *s_pages[P_COUNT], *s_nav[P_COUNT], *s_kb, *s_top_name, *s_top_right, *s_toast, *s_setup;
static int s_page = P_HOME;

// ---- small helpers ----
static lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h, lv_color_t bg) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, bg, 0); lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_border_color(o, C_LINE, 0);
    lv_obj_set_style_radius(o, 12, 0); lv_obj_set_style_pad_all(o, 12, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static lv_obj_t *text(lv_obj_t *p, const lv_font_t *f, lv_color_t c, int x, int y, const char *t) {
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0); lv_obj_set_style_text_color(l, c, 0);
    lv_obj_set_pos(l, x, y); lv_label_set_text(l, t);
    return l;
}
static lv_obj_t *button(lv_obj_t *p, int x, int y, int w, int h, const char *t, lv_event_cb_t cb, void *ud, bool primary) {
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_pos(b, x, y); lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, primary ? C_ACC : C_LINE, 0); lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t); lv_obj_center(l);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(l, primary ? C_BG : C_TEXT, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}
static lv_obj_t *field(lv_obj_t *p, int x, int y, int w, const char *placeholder, int maxlen);

static void toast(const char *msg) {
    lv_label_set_text(s_toast, msg);
    lv_obj_clear_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_toast);
    lv_obj_set_user_data(s_toast, (void *)(uintptr_t)(esp_timer_get_time() / 1000 + 3500));
}
static void ago(char *out, size_t n, uint32_t now, uint32_t t) {
    if (!t || t > now + 300) { snprintf(out, n, "-"); return; }
    uint32_t d = now - t;
    if (d < 90) snprintf(out, n, "%lus", (unsigned long)d);
    else if (d < 5400) snprintf(out, n, "%lum", (unsigned long)(d / 60));
    else if (d < 172800) snprintf(out, n, "%luh", (unsigned long)(d / 3600));
    else snprintf(out, n, "%lud", (unsigned long)(d / 86400));
}
static double miles(double la1, double lo1, double la2, double lo2) {
    const double R = 3958.8, r = M_PI / 180;
    double a = sin((la2 - la1) * r / 2), b = sin((lo2 - lo1) * r / 2);
    double h = a * a + cos(la1 * r) * cos(la2 * r) * b * b;
    return 2 * R * asin(sqrt(h < 1 ? h : 1));
}
static const char *type_name(uint8_t t) { static const char *n[] = {"?", "Chat", "Repeater", "Room", "Sensor"}; return t <= 4 ? n[t] : "?"; }
static const char *ptype_name(uint8_t t) {
    static const char *n[16] = {"REQ", "RESP", "TXT", "ACK", "ADVERT", "GRP TXT", "GRP DATA", "ANON", "PATH", "TRACE", "MULTI", "CTRL", "?", "?", "?", "RAW"};
    return n[t & 15];
}

// ---- keyboard ----
static void kb_hide(void) { lv_keyboard_set_textarea(s_kb, NULL); lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN); }
static void ta_focus(lv_event_t *e) {
    lv_obj_t *ta = (lv_obj_t *)lv_event_get_target(e);
    lv_keyboard_set_textarea(s_kb, ta);
    lv_obj_clear_flag(s_kb, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(s_kb);
}
static void kb_event(lv_event_t *e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_CANCEL) kb_hide();
}
static lv_obj_t *field(lv_obj_t *p, int x, int y, int w, const char *placeholder, int maxlen) {
    lv_obj_t *ta = lv_textarea_create(p);
    lv_obj_set_pos(ta, x, y); lv_obj_set_size(ta, w, 48);
    lv_textarea_set_one_line(ta, true); lv_textarea_set_max_length(ta, maxlen);
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_obj_set_style_bg_color(ta, C_BG, 0); lv_obj_set_style_text_color(ta, C_TEXT, 0);
    lv_obj_set_style_border_color(ta, C_LINE, 0); lv_obj_set_style_text_font(ta, &lv_font_montserrat_18, 0);
    lv_obj_add_event_cb(ta, ta_focus, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(ta, ta_focus, LV_EVENT_CLICKED, NULL);
    return ta;
}

// ---- navigation ----
static void chat_open_chan(int idx);
static void show_page(int p) {
    if (p < 0 || p >= P_COUNT) return;
    s_page = p; kb_hide();
    map_show(p == P_MAP);
    for (int i = 0; i < P_COUNT; i++) {
        if (i == p) lv_obj_clear_flag(s_pages[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_pages[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(s_nav[i], i == p ? C_LINE : C_RAIL, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s_nav[i], 0), i == p ? C_ACC : C_DIM, 0);
    }
}
static void nav_cb(lv_event_t *e) { show_page((int)(intptr_t)lv_event_get_user_data(e)); }

// ================= HOME =================
static lv_obj_t *h_node, *h_radio, *h_gps, *h_feed, *h_msgs;
static void advert_cb(lv_event_t *e) {
    hx_status_t st; hx_get_status(&st);
    if (!st.named) { toast("Name this node first (Settings)"); return; }
    bool flood = lv_event_get_user_data(e) != NULL;
    hx_cmd_advert(flood);
    toast(flood ? "Advert sent across the mesh" : "Advert sent to nearby nodes (zero hop)");
}
static void build_home(lv_obj_t *pg) {
    lv_obj_t *c1 = box(pg, 12, 12, 440, 170, C_CARD);
    text(c1, &lv_font_montserrat_14, C_DIM, 0, 0, "THIS NODE");
    h_node = text(c1, &lv_font_montserrat_20, C_TEXT, 0, 24, "");
    button(c1, 0, 96, 200, 46, LV_SYMBOL_GPS " Advert (flood)", advert_cb, (void *)1, true);
    button(c1, 212, 96, 200, 46, "Zero-hop advert", advert_cb, NULL, false);

    lv_obj_t *c2 = box(pg, 464, 12, 440, 170, C_CARD);
    text(c2, &lv_font_montserrat_14, C_DIM, 0, 0, "RADIO  SMF");
    h_radio = text(c2, &lv_font_montserrat_18, C_TEXT, 0, 24, "");

    lv_obj_t *c3 = box(pg, 12, 194, 440, 110, C_CARD);
    text(c3, &lv_font_montserrat_14, C_DIM, 0, 0, "GPS");
    h_gps = text(c3, &lv_font_montserrat_18, C_TEXT, 0, 24, "");

    lv_obj_t *c4 = box(pg, 464, 194, 440, 342, C_CARD);
    text(c4, &lv_font_montserrat_14, C_DIM, 0, 0, "LIVE PACKETS");
    h_feed = text(c4, &lv_font_montserrat_14, C_TEXT, 0, 22, "");
    lv_obj_set_width(h_feed, 412); lv_label_set_long_mode(h_feed, LV_LABEL_LONG_CLIP);

    lv_obj_t *c5 = box(pg, 12, 316, 440, 220, C_CARD);
    text(c5, &lv_font_montserrat_14, C_DIM, 0, 0, "LATEST MESSAGES");
    h_msgs = text(c5, &lv_font_montserrat_16, C_TEXT, 0, 22, "No messages yet");
    lv_obj_set_width(h_msgs, 412); lv_label_set_long_mode(h_msgs, LV_LABEL_LONG_CLIP);
}

// ================= CHAT =================
// conversation key: chan >= 0, or chan == -1 with peer prefix
static int c_chan = 0; static uint8_t c_peer[6]; static char c_title[48] = "Public";
static lv_obj_t *c_list, *c_view, *c_input, *c_head;

static bool msg_in_conv(const hx_msg_t *m) {
    if (c_chan >= 0) return m->kind == HX_MSG_CHAN && m->chan == c_chan;
    return m->kind == HX_MSG_DM && !memcmp(m->peer, c_peer, 6);
}
static void chat_render(void) {
    EXT_RAM_BSS_ATTR static hx_msg_t buf[HX_MSG_HIST];
    int n = hx_get_messages(buf, HX_MSG_HIST, 0);
    lv_obj_clean(c_view);
    int shown = 0;
    for (int i = n - 1; i >= 0 && shown < 60; i--) if (msg_in_conv(&buf[i])) shown++;   // count the last 60
    int skip = 0; for (int i = 0; i < n; i++) if (msg_in_conv(&buf[i])) skip++;
    skip -= shown;
    for (int i = 0; i < n; i++) {
        const hx_msg_t *m = &buf[i];
        if (!msg_in_conv(m)) continue;
        if (skip-- > 0) continue;
        lv_obj_t *b = lv_obj_create(c_view);
        lv_obj_set_width(b, LV_PCT(78)); lv_obj_set_height(b, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(b, m->outgoing ? C_MINE : C_CARD, 0); lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_border_width(b, 0, 0); lv_obj_set_style_pad_all(b, 10, 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        if (m->outgoing) lv_obj_set_align(b, LV_ALIGN_TOP_RIGHT);
        char meta[96];
        const char *st = m->outgoing ? (m->state == HX_ST_ACKED ? "  " LV_SYMBOL_OK " delivered" : m->state == HX_ST_FAILED ? "  failed" : "  sent") : "";
        if (m->outgoing) snprintf(meta, sizeof meta, "You%s", st);
        else snprintf(meta, sizeof meta, "%s  -  %u hop%s  SNR %.1f", m->from[0] ? m->from : "?", m->hops, m->hops == 1 ? "" : "s", m->snr);
        lv_obj_t *l1 = text(b, &lv_font_montserrat_14, m->outgoing ? C_ACC : C_DIM, 0, 0, meta);
        lv_obj_t *l2 = lv_label_create(b);
        lv_label_set_text(l2, m->text); lv_obj_set_width(l2, LV_PCT(100)); lv_label_set_long_mode(l2, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(l2, &lv_font_montserrat_18, 0); lv_obj_set_style_text_color(l2, C_TEXT, 0);
        lv_obj_align_to(l2, l1, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 4);
    }
    lv_obj_update_layout(c_view);
    lv_obj_scroll_to_y(c_view, LV_COORD_MAX, LV_ANIM_OFF);
}
static void conv_cb(lv_event_t *e) {
    intptr_t v = (intptr_t)lv_event_get_user_data(e);
    if (v >= 0) chat_open_chan((int)v);
}
static void chat_list_render(void) {
    char names[HX_UI_CHANNELS][HX_NAME_MAX];
    int n = hx_get_channels(names, HX_UI_CHANNELS);
    lv_obj_clean(c_list);
    for (int i = 0; i < n; i++) {
        lv_obj_t *b = lv_button_create(c_list);
        lv_obj_set_size(b, LV_PCT(100), 52);
        lv_obj_set_style_bg_color(b, (c_chan == i) ? C_LINE : C_CARD, 0); lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, names[i]);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_18, 0); lv_obj_set_style_text_color(l, C_TEXT, 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 4, 0);
        lv_obj_add_event_cb(b, conv_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}
static void chat_open_chan(int idx) {
    char names[HX_UI_CHANNELS][HX_NAME_MAX];
    int n = hx_get_channels(names, HX_UI_CHANNELS);
    if (idx < 0 || idx >= n) return;
    c_chan = idx; snprintf(c_title, sizeof c_title, "%s", names[idx]);
    lv_label_set_text(c_head, c_title);
    chat_list_render(); chat_render();
}
void ui_open_dm(const uint8_t pub6[6], const char *name) {
    c_chan = -1; memcpy(c_peer, pub6, 6);
    snprintf(c_title, sizeof c_title, LV_SYMBOL_ENVELOPE " %s", name);
    lv_label_set_text(c_head, c_title);
    chat_list_render(); chat_render(); show_page(P_CHAT);
}
static void send_cb(lv_event_t *e) {
    const char *t = lv_textarea_get_text(c_input);
    if (!t || !t[0]) return;
    hx_status_t st; hx_get_status(&st);
    if (!st.named) { toast("Name this node first (Settings)"); return; }
    if (c_chan >= 0) hx_cmd_send_chan(c_chan, t); else hx_cmd_send_dm(c_peer, t);
    lv_textarea_set_text(c_input, "");
}
static void build_chat(lv_obj_t *pg) {
    c_list = lv_obj_create(pg);
    lv_obj_set_pos(c_list, 12, 12); lv_obj_set_size(c_list, 220, CONTENT_H - 24);
    lv_obj_set_style_bg_color(c_list, C_CARD, 0); lv_obj_set_style_border_color(c_list, C_LINE, 0); lv_obj_set_style_radius(c_list, 12, 0);
    lv_obj_set_flex_flow(c_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(c_list, 6, 0); lv_obj_set_style_pad_all(c_list, 8, 0);

    lv_obj_t *right = box(pg, 244, 12, CONTENT_W - 256, CONTENT_H - 24, C_CARD);
    c_head = text(right, &lv_font_montserrat_20, C_ACC, 0, 0, c_title);
    c_view = lv_obj_create(right);
    lv_obj_set_pos(c_view, 0, 34); lv_obj_set_size(c_view, LV_PCT(100), CONTENT_H - 24 - 24 - 34 - 64);
    lv_obj_set_style_bg_opa(c_view, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(c_view, 0, 0); lv_obj_set_style_pad_all(c_view, 0, 0);
    lv_obj_set_flex_flow(c_view, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(c_view, 8, 0);
    lv_obj_set_scroll_dir(c_view, LV_DIR_VER);
    c_input = field(right, 0, CONTENT_H - 24 - 24 - 52, CONTENT_W - 256 - 24 - 132, "Message", 150);
    lv_obj_add_event_cb(c_input, send_cb, LV_EVENT_READY, NULL);
    button(right, CONTENT_W - 256 - 24 - 120, CONTENT_H - 24 - 24 - 52, 120, 48, LV_SYMBOL_RIGHT " Send", send_cb, NULL, true);
}

// ================= CONTACTS =================
static lv_obj_t *k_list, *k_count;
EXT_RAM_BSS_ATTR static hx_contact_t k_buf[HX_UI_CONTACTS]; static int k_n;
static void contact_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= k_n) return;
    if (k_buf[i].type != 1) { toast("Messages go to chat nodes. Repeater login comes in a later build."); return; }
    ui_open_dm(k_buf[i].pub, k_buf[i].name);
}
static void contacts_render(void) {
    hx_status_t st; hx_get_status(&st);
    k_n = hx_get_contacts(k_buf, HX_UI_CONTACTS);
    char hdr[48]; snprintf(hdr, sizeof hdr, "%d contacts heard", k_n); lv_label_set_text(k_count, hdr);
    lv_obj_clean(k_list);
    int show = k_n < 120 ? k_n : 120;                               // keep the widget count sane
    for (int i = 0; i < show; i++) {
        const hx_contact_t *c = &k_buf[i];
        lv_obj_t *b = lv_button_create(k_list);
        lv_obj_set_size(b, LV_PCT(100), 56);
        lv_obj_set_style_bg_color(b, C_CARD, 0); lv_obj_set_style_shadow_width(b, 0, 0);
        char a[16]; ago(a, sizeof a, st.clock, c->last_heard);
        char dist[24] = "";
        if (st.gps_fix && (c->lat || c->lon)) snprintf(dist, sizeof dist, "  %.1f mi", miles(st.lat, st.lon, c->lat / 1e6, c->lon / 1e6));
        char route[24];
        if (c->path_len == 0xFF) snprintf(route, sizeof route, "flood");
        else snprintf(route, sizeof route, "%u hop%s", c->path_len & 63, (c->path_len & 63) == 1 ? "" : "s");
        char line[128];
        snprintf(line, sizeof line, "%s", c->name[0] ? c->name : "(no name)");
        lv_obj_t *l = text(b, &lv_font_montserrat_18, C_TEXT, 4, 2, line);
        snprintf(line, sizeof line, "%s  -  %02X%02X  -  %s  -  heard %s ago%s", type_name(c->type), c->pub[0], c->pub[1], route, a, dist);
        text(b, &lv_font_montserrat_14, C_DIM, 4, 26, line);
        (void)l;
        lv_obj_add_event_cb(b, contact_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}
static void build_contacts(lv_obj_t *pg) {
    k_count = text(pg, &lv_font_montserrat_20, C_ACC, 16, 12, "");
    k_list = lv_obj_create(pg);
    lv_obj_set_pos(k_list, 12, 48); lv_obj_set_size(k_list, CONTENT_W - 24, CONTENT_H - 60);
    lv_obj_set_style_bg_opa(k_list, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(k_list, 0, 0); lv_obj_set_style_pad_all(k_list, 0, 0);
    lv_obj_set_flex_flow(k_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(k_list, 6, 0);
}

// ================= RADIO =================
static lv_obj_t *r_stats, *r_table, *r_chart; static lv_chart_series_t *r_ser;
static void build_radio(lv_obj_t *pg) {
    lv_obj_t *c = box(pg, 12, 12, CONTENT_W - 24, 160, C_CARD);
    text(c, &lv_font_montserrat_14, C_DIM, 0, 0, "SMF  909.875 MHz  -  62.5 kHz  -  SF9  -  CR 4/5  -  22 dBm  -  2-byte path hashes");
    r_stats = text(c, &lv_font_montserrat_18, C_TEXT, 0, 24, "");
    r_chart = lv_chart_create(c);
    lv_obj_set_pos(r_chart, 520, 22); lv_obj_set_size(r_chart, 360, 100);
    lv_chart_set_type(r_chart, LV_CHART_TYPE_LINE); lv_chart_set_point_count(r_chart, 90);
    lv_chart_set_range(r_chart, LV_CHART_AXIS_PRIMARY_Y, -130, -90);
    lv_obj_set_style_bg_color(r_chart, C_BG, 0); lv_obj_set_style_border_width(r_chart, 0, 0);
    lv_obj_set_style_size(r_chart, 0, 0, LV_PART_INDICATOR);
    r_ser = lv_chart_add_series(r_chart, C_ACC, LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < 90; i++) lv_chart_set_value_by_id(r_chart, r_ser, i, LV_CHART_POINT_NONE);
    text(c, &lv_font_montserrat_14, C_DIM, 520, 124, "noise floor, last 90 s (-130..-90 dBm)");

    lv_obj_t *t = box(pg, 12, 184, CONTENT_W - 24, CONTENT_H - 196, C_CARD);
    text(t, &lv_font_montserrat_14, C_DIM, 0, 0, "   when    dir  type        route   hops  via     RSSI    SNR   bytes");
    r_table = text(t, &lv_font_montserrat_16, C_TEXT, 0, 22, "");
    lv_obj_set_width(r_table, CONTENT_W - 48); lv_label_set_long_mode(r_table, LV_LABEL_LONG_CLIP);
}

static void build_wifi_card(lv_obj_t *pg);
// ================= SETTINGS =================
static lv_obj_t *s_name_ta, *s_tag_ta, *s_about;
static bool s_sound = true;
static void save_name_cb(lv_event_t *) {
    const char *t = lv_textarea_get_text(s_name_ta);
    if (!t || strlen(t) < 2) { toast("Use at least 2 characters"); return; }
    hx_cmd_set_name(t); kb_hide(); toast("Name saved. Tap Advert on Home to announce it.");
}
static void add_tag_cb(lv_event_t *) {
    const char *t = lv_textarea_get_text(s_tag_ta);
    if (!t || t[0] != '#' || strlen(t) < 2) { toast("Hashtag channels start with #, like #test"); return; }
    hx_cmd_add_hashtag(t); lv_textarea_set_text(s_tag_ta, ""); kb_hide(); toast("Channel added");
}
static void bright_cb(lv_event_t *e) { hw_backlight((uint8_t)lv_slider_get_value((lv_obj_t *)lv_event_get_target(e))); }
static void sound_cb(lv_event_t *e) { s_sound = lv_obj_has_state((lv_obj_t *)lv_event_get_target(e), LV_STATE_CHECKED); if (s_sound) hw_beep(1200, 80); }
static void build_settings(lv_obj_t *pg) {
    lv_obj_t *c1 = box(pg, 12, 12, 440, 150, C_CARD);
    text(c1, &lv_font_montserrat_14, C_DIM, 0, 0, "NODE NAME (shown to the mesh)");
    s_name_ta = field(c1, 0, 26, 290, "e.g. BLUFFS CONSOLE", 31);
    button(c1, 302, 26, 110, 48, "Save", save_name_cb, NULL, true);

    lv_obj_t *c2 = box(pg, 464, 12, 440, 150, C_CARD);
    text(c2, &lv_font_montserrat_14, C_DIM, 0, 0, "ADD #HASHTAG CHANNEL");
    s_tag_ta = field(c2, 0, 26, 290, "#test", 31);
    button(c2, 302, 26, 110, 48, "Add", add_tag_cb, NULL, true);

    lv_obj_t *c3 = box(pg, 12, 174, 440, 150, C_CARD);
    text(c3, &lv_font_montserrat_14, C_DIM, 0, 0, "SCREEN AND SOUND");
    text(c3, &lv_font_montserrat_16, C_TEXT, 0, 32, "Brightness");
    lv_obj_t *sl = lv_slider_create(c3); lv_obj_set_pos(sl, 110, 36); lv_obj_set_width(sl, 290);
    lv_slider_set_range(sl, 5, 100); lv_slider_set_value(sl, 80, LV_ANIM_OFF);
    lv_obj_add_event_cb(sl, bright_cb, LV_EVENT_VALUE_CHANGED, NULL);
    text(c3, &lv_font_montserrat_16, C_TEXT, 0, 82, "Message chime");
    lv_obj_t *sw = lv_switch_create(c3); lv_obj_set_pos(sw, 140, 78); lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, sound_cb, LV_EVENT_VALUE_CHANGED, NULL);

    build_wifi_card(pg);

    lv_obj_t *c4 = box(pg, 464, 174, 440, 362, C_CARD);
    text(c4, &lv_font_montserrat_14, C_DIM, 0, 0, "ABOUT");
    s_about = text(c4, &lv_font_montserrat_16, C_TEXT, 0, 26, "");
    lv_obj_set_width(s_about, 412); lv_label_set_long_mode(s_about, LV_LABEL_LONG_WRAP);
}


// ================= Wi-Fi + web =================
static lv_obj_t *w_status, *w_code, *w_switch, *s_wifi, *w_list, *w_sel, *w_pass, *w_scanlbl, *s_ota, *o_text, *o_btns;
static net_ap_t w_aps[NET_SCAN_MAX];
static int w_ap_n;
static bool w_scan_wait;
static char w_ssid[33];

static void wifi_switch_cb(lv_event_t *e) { net_set_enabled(lv_obj_has_state((lv_obj_t *)lv_event_get_target(e), LV_STATE_CHECKED)); }
static void new_code_cb(lv_event_t *) { web_new_code(); toast("New access code. All browsers are signed out."); }
static void wifi_scan_start(void) {
    net_scan(); w_scan_wait = true;
    lv_label_set_text(w_scanlbl, "Scanning...");
    lv_obj_clean(w_list);
}
static void wifi_open_cb(lv_event_t *) {
    w_ssid[0] = 0; lv_label_set_text(w_sel, "Tap a network on the left");
    lv_textarea_set_text(w_pass, "");
    lv_obj_clear_flag(s_wifi, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(s_wifi);
    lv_obj_add_state(w_switch, LV_STATE_CHECKED);
    wifi_scan_start();
}
static void wifi_close_cb(lv_event_t *) { kb_hide(); lv_textarea_set_text(w_pass, ""); lv_obj_add_flag(s_wifi, LV_OBJ_FLAG_HIDDEN); }
static void wifi_rescan_cb(lv_event_t *) { wifi_scan_start(); }
static void wifi_pick_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= w_ap_n) return;
    if (!w_aps[i].secure_ok) { toast("Only WPA2 or WPA3 networks are supported"); return; }
    strlcpy(w_ssid, w_aps[i].ssid, sizeof w_ssid);
    char b[64]; snprintf(b, sizeof b, "Network: %s", w_ssid); lv_label_set_text(w_sel, b);
    lv_obj_send_event(w_pass, LV_EVENT_CLICKED, NULL);
}
static void wifi_join_cb(lv_event_t *) {
    const char *p = lv_textarea_get_text(w_pass);
    if (!w_ssid[0]) { toast("Pick a network first"); return; }
    size_t n = p ? strlen(p) : 0;
    if (n < 8 || n > 63) { toast("Wi-Fi passwords are 8 to 63 characters"); return; }
    net_connect(w_ssid, p);
    lv_textarea_set_text(w_pass, "");
    kb_hide(); lv_obj_add_flag(s_wifi, LV_OBJ_FLAG_HIDDEN);
    toast("Joining Wi-Fi...");
}
static void wifi_forget_cb(lv_event_t *) { net_forget(); toast("Wi-Fi network forgotten"); }
static void build_wifi_card(lv_obj_t *pg) {
    lv_obj_t *c = box(pg, 12, 336, 440, 200, C_CARD);
    text(c, &lv_font_montserrat_14, C_DIM, 0, 0, "WI-FI AND WEB DASHBOARD");
    w_switch = lv_switch_create(c); lv_obj_set_pos(w_switch, 352, -4);
    lv_obj_add_event_cb(w_switch, wifi_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);
    w_status = text(c, &lv_font_montserrat_16, C_TEXT, 0, 26, "");
    lv_obj_set_width(w_status, 412); lv_label_set_long_mode(w_status, LV_LABEL_LONG_WRAP);
    w_code = text(c, &lv_font_montserrat_18, C_ACC, 0, 76, "");
    button(c, 0, 122, 150, 44, "Choose network", wifi_open_cb, NULL, false);
    button(c, 160, 122, 110, 44, "Forget", wifi_forget_cb, NULL, false);
    button(c, 280, 122, 132, 44, "New code", new_code_cb, NULL, false);
}
static void build_wifi_picker(lv_obj_t *scr) {
    s_wifi = lv_obj_create(scr);
    lv_obj_set_size(s_wifi, 1024, 600); lv_obj_set_pos(s_wifi, 0, 0);
    lv_obj_set_style_bg_color(s_wifi, C_BG, 0); lv_obj_set_style_border_width(s_wifi, 0, 0); lv_obj_set_style_radius(s_wifi, 0, 0);
    lv_obj_clear_flag(s_wifi, LV_OBJ_FLAG_SCROLLABLE);
    text(s_wifi, &lv_font_montserrat_24, C_ACC, 20, 14, "Choose a Wi-Fi network");
    w_scanlbl = text(s_wifi, &lv_font_montserrat_16, C_DIM, 20, 50, "");
    w_list = lv_list_create(s_wifi);
    lv_obj_set_pos(w_list, 20, 80); lv_obj_set_size(w_list, 480, 500);
    lv_obj_set_style_bg_color(w_list, C_CARD, 0); lv_obj_set_style_border_color(w_list, C_LINE, 0);
    w_sel = text(s_wifi, &lv_font_montserrat_18, C_TEXT, 520, 84, "");
    lv_obj_set_width(w_sel, 480); lv_label_set_long_mode(w_sel, LV_LABEL_LONG_DOT);
    w_pass = field(s_wifi, 520, 120, 330, "Wi-Fi password", 63);
    lv_textarea_set_password_mode(w_pass, true);
    lv_obj_add_event_cb(w_pass, wifi_join_cb, LV_EVENT_READY, NULL);
    button(s_wifi, 862, 120, 140, 48, "Join", wifi_join_cb, NULL, true);
    button(s_wifi, 520, 190, 140, 48, "Rescan", wifi_rescan_cb, NULL, false);
    button(s_wifi, 862, 14, 140, 48, "Close", wifi_close_cb, NULL, false);
    text(s_wifi, &lv_font_montserrat_14, C_DIM, 680, 196, "2.4 GHz, WPA2/WPA3 only");
    lv_obj_add_flag(s_wifi, LV_OBJ_FLAG_HIDDEN);
}
static void wifi_fill_list(void) {
    lv_obj_clean(w_list);
    if (!w_ap_n) { lv_label_set_text(w_scanlbl, "No networks found. Tap Rescan."); return; }
    lv_label_set_text(w_scanlbl, "Tap your network, then type its password");
    for (int i = 0; i < w_ap_n; i++) {
        char t[96];
        if (!w_aps[i].secure_ok) snprintf(t, sizeof t, "%.32s  (not supported)", w_aps[i].ssid);
        else if (w_aps[i].rssi) snprintf(t, sizeof t, "%.32s  (%d dBm)", w_aps[i].ssid, w_aps[i].rssi);
        else snprintf(t, sizeof t, "%.32s", w_aps[i].ssid);
        lv_obj_t *b = lv_list_add_button(w_list, w_aps[i].secure_ok ? LV_SYMBOL_WIFI : LV_SYMBOL_CLOSE, t);
        lv_obj_set_style_text_font(b, &lv_font_montserrat_18, 0);
        lv_obj_set_style_bg_color(b, C_CARD, 0); lv_obj_set_style_text_color(b, w_aps[i].secure_ok ? C_TEXT : C_DIM, 0);
        lv_obj_add_event_cb(b, wifi_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}
// update prompt: only a touch on this screen can install an uploaded update
static void ota_btn_cb(lv_event_t *e) { web_ota_confirm(lv_event_get_user_data(e) != NULL); }
static void build_ota_prompt(lv_obj_t *scr) {
    s_ota = lv_obj_create(scr);
    lv_obj_set_size(s_ota, 1024, 600); lv_obj_set_pos(s_ota, 0, 0);
    lv_obj_set_style_bg_color(s_ota, lv_color_hex(0x000000), 0); lv_obj_set_style_bg_opa(s_ota, LV_OPA_80, 0);
    lv_obj_set_style_border_width(s_ota, 0, 0); lv_obj_set_style_radius(s_ota, 0, 0); lv_obj_clear_flag(s_ota, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *c = box(s_ota, 212, 150, 600, 300, C_CARD);
    lv_obj_set_style_border_color(c, C_WARN, 0); lv_obj_set_style_border_width(c, 2, 0);
    text(c, &lv_font_montserrat_24, C_WARN, 0, 0, "Install firmware update?");
    o_text = text(c, &lv_font_montserrat_18, C_TEXT, 0, 44, "");
    lv_obj_set_width(o_text, 570); lv_label_set_long_mode(o_text, LV_LABEL_LONG_WRAP);
    o_btns = lv_obj_create(c); lv_obj_set_pos(o_btns, 0, 196); lv_obj_set_size(o_btns, 572, 60);
    lv_obj_set_style_bg_opa(o_btns, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o_btns, 0, 0); lv_obj_set_style_pad_all(o_btns, 0, 0);
    button(o_btns, 0, 0, 270, 56, "Cancel", ota_btn_cb, NULL, false);
    button(o_btns, 300, 0, 270, 56, LV_SYMBOL_DOWNLOAD " Install", ota_btn_cb, (void *)1, true);
    lv_obj_add_flag(s_ota, LV_OBJ_FLAG_HIDDEN);
}
static void wifi_refresh(uint64_t now_ms) {
    static uint64_t last = 0;
    if (w_scan_wait) {
        int n = net_scan_results(w_aps, NET_SCAN_MAX);
        if (n >= 0) { w_scan_wait = false; w_ap_n = n; wifi_fill_list(); }
    }
    web_ota_t o; web_get_ota(&o);
    bool show = o.state == OTA_CONFIRM || o.state == OTA_INSTALLING;
    if (show) {
        char b[256];
        if (o.state == OTA_CONFIRM) {
            snprintf(b, sizeof b, "Version %s was uploaded from the web dashboard and passed its checks.\n\nOnly install it if you started this update.", o.version);
            lv_obj_clear_flag(o_btns, LV_OBJ_FLAG_HIDDEN);
        } else {
            snprintf(b, sizeof b, "Installing %s.\nRestarting now...", o.version);
            lv_obj_add_flag(o_btns, LV_OBJ_FLAG_HIDDEN);
        }
        if (strcmp(lv_label_get_text(o_text), b)) lv_label_set_text(o_text, b);
        if (lv_obj_has_flag(s_ota, LV_OBJ_FLAG_HIDDEN)) { kb_hide(); lv_obj_clear_flag(s_ota, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(s_ota); hw_beep(880, 120); }
    } else if (!lv_obj_has_flag(s_ota, LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(s_ota, LV_OBJ_FLAG_HIDDEN);

    if (now_ms - last < 1000) return;
    last = now_ms;
    net_status_t ns; net_get_status(&ns);
    if (ns.enabled != lv_obj_has_state(w_switch, LV_STATE_CHECKED)) { if (ns.enabled) lv_obj_add_state(w_switch, LV_STATE_CHECKED); else lv_obj_clear_state(w_switch, LV_STATE_CHECKED); }
    char b[160], code[12];
    if (!ns.enabled) snprintf(b, sizeof b, "Wi-Fi is off.");
    else if (ns.connected) snprintf(b, sizeof b, "Connected to %s\nDashboard: https://%s", ns.ssid, ns.ip);
    else if (!ns.have_creds) snprintf(b, sizeof b, "No network chosen yet.");
    else snprintf(b, sizeof b, "%s\n%s", ns.ssid, ns.note[0] ? ns.note : "Joining...");
    lv_label_set_text(w_status, b);
    web_get_code(code, sizeof code);
    snprintf(b, sizeof b, "Access code  %s", code);
    lv_label_set_text(w_code, b);
    memset(code, 0, sizeof code);
}

// ================= first boot =================
static lv_obj_t *setup_ta;
static void setup_save_cb(lv_event_t *) {
    const char *t = lv_textarea_get_text(setup_ta);
    if (!t || strlen(t) < 2) { toast("Use at least 2 characters"); return; }
    hx_cmd_set_name(t); kb_hide();
    lv_obj_add_flag(s_setup, LV_OBJ_FLAG_HIDDEN);
    toast("Welcome! Tap Advert (flood) to announce this node.");
}
static void build_setup(lv_obj_t *scr) {
    s_setup = lv_obj_create(scr);
    lv_obj_set_size(s_setup, 1024, 600); lv_obj_set_pos(s_setup, 0, 0);
    lv_obj_set_style_bg_color(s_setup, C_BG, 0); lv_obj_set_style_border_width(s_setup, 0, 0); lv_obj_set_style_radius(s_setup, 0, 0);
    lv_obj_clear_flag(s_setup, LV_OBJ_FLAG_SCROLLABLE);
    text(s_setup, &lv_font_montserrat_36, C_ACC, 300, 40, "HOPTICS");
    text(s_setup, &lv_font_montserrat_20, C_TEXT, 300, 96, "Name this node to join the mesh");
    text(s_setup, &lv_font_montserrat_14, C_DIM, 300, 128, "Others will see this name. Nothing is transmitted until you send an advert.");
    setup_ta = field(s_setup, 300, 170, 300, "e.g. BLUFFS CONSOLE", 31);
    button(s_setup, 612, 170, 112, 48, "Start", setup_save_cb, NULL, true);
    lv_obj_add_event_cb(setup_ta, setup_save_cb, LV_EVENT_READY, NULL);
}

// ================= refresh =================
static uint32_t s_seen_change = 0, s_seen_msg = 0;
static void refresh(lv_timer_t *) {
    hx_status_t st; hx_get_status(&st);
    uint64_t now_ms = esp_timer_get_time() / 1000;
    if (!lv_obj_has_flag(s_toast, LV_OBJ_FLAG_HIDDEN) && now_ms > (uintptr_t)lv_obj_get_user_data(s_toast)) lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    // top bar
    char buf[512], tbuf[32] = "--:--";
    if (st.clock_set) { time_t t = st.clock; struct tm tm; localtime_r(&t, &tm); strftime(tbuf, sizeof tbuf, "%a %H:%M", &tm); }
    lv_label_set_text(s_top_name, st.named ? st.name : "(unnamed)");
    net_status_t nst; net_get_status(&nst);
    snprintf(buf, sizeof buf, "%s%s   " LV_SYMBOL_GPS " %s   " LV_SYMBOL_DOWNLOAD " %lu  " LV_SYMBOL_UPLOAD " %lu   %s",
             nst.connected ? LV_SYMBOL_WIFI "  " : "", st.radio_ok ? "SMF" : "RADIO FAIL", st.gps_fix ? "fix" : "no fix", (unsigned long)st.rx, (unsigned long)st.tx, tbuf);
    lv_label_set_text(s_top_right, buf);
    if (!st.named && lv_obj_has_flag(s_setup, LV_OBJ_FLAG_HIDDEN) == false) {} // setup stays up until named

    wifi_refresh(now_ms);
    { static uint64_t mt = 0; if (now_ms - mt >= 1000) { mt = now_ms; map_tick(); } }
    uint32_t ch = hx_change_counter();
    bool changed = ch != s_seen_change; s_seen_change = ch;

    // new incoming messages: chime + mark
    static hx_msg_t nm[16];
    int nn = hx_get_messages(nm, 16, s_seen_msg);
    for (int i = 0; i < nn; i++) {
        s_seen_msg = nm[i].id;
        if (!nm[i].outgoing && s_sound) { if (nm[i].kind == HX_MSG_DM) { hw_beep(988, 90); hw_beep(1319, 140); } else hw_beep(1047, 70); }
    }

    // home
    uint32_t up = st.uptime_s;
    float busy = up ? 100.0f * st.airtime_ms / (up * 1000.0f) : 0;
    snprintf(buf, sizeof buf, "%s\nID %s", st.named ? st.name : "(unnamed: set in Settings)", st.pub_hex);
    lv_label_set_text(h_node, buf);
    snprintf(buf, sizeof buf, "Received %lu   Sent %lu   Errors %lu\nNoise floor %d dBm\nAirtime used %.2f%%\nUp %luh %02lum",
             (unsigned long)st.rx, (unsigned long)st.tx, (unsigned long)st.rx_err, st.noise_floor, busy,
             (unsigned long)(up / 3600), (unsigned long)(up / 60 % 60));
    lv_label_set_text(h_radio, buf);
    if (st.gps_fix) snprintf(buf, sizeof buf, "Fix, %u satellites, HDOP %.1f\n%.4f, %.4f", st.sats, st.hdop, st.lat, st.lon);
    else snprintf(buf, sizeof buf, "No fix yet (%u satellites)", st.sats);
    lv_label_set_text(h_gps, buf);

    if (changed) {
        EXT_RAM_BSS_ATTR static hx_pkt_t pk[HX_PKT_HIST];
        int pn = hx_get_packets(pk, HX_PKT_HIST);
        // home feed (14 lines) and radio table (16 lines)
        size_t o = 0; buf[0] = 0;
        for (int i = 0; i < pn && i < 14 && o < sizeof buf - 64; i++) {
            const hx_pkt_t *p = &pk[i];
            if (p->tx) o += snprintf(buf + o, sizeof buf - o, "TX  %-8s\n", ptype_name(p->ptype));
            else o += snprintf(buf + o, sizeof buf - o, "RX  %-8s h%-2u via %-4s %4.0f dBm  %5.1f dB\n", ptype_name(p->ptype), p->hops, p->via[0] ? p->via : "-", p->rssi, p->snr);
        }
        lv_label_set_text(h_feed, pn ? buf : "Listening on SMF...");
        static char tb[2048]; o = 0; tb[0] = 0;
        for (int i = 0; i < pn && i < 16 && o < sizeof tb - 100; i++) {
            const hx_pkt_t *p = &pk[i];
            uint32_t age = (uint32_t)((now_ms - p->t_ms) / 1000);
            static const char *rt[4] = {"T-FLOOD", "FLOOD", "DIRECT", "T-DIRECT"};
            if (p->tx) o += snprintf(tb + o, sizeof tb - o, "%6lus   TX   %-10s  %-8s %3u\n", (unsigned long)age, ptype_name(p->ptype), rt[p->route & 3], p->hops);
            else o += snprintf(tb + o, sizeof tb - o, "%6lus   RX   %-10s  %-8s %3u   %-6s %6.1f %6.1f %5u\n", (unsigned long)age, ptype_name(p->ptype), rt[p->route & 3], p->hops, p->via[0] ? p->via : "-", p->rssi, p->snr, p->len);
        }
        lv_label_set_text(r_table, tb);

        EXT_RAM_BSS_ATTR static hx_msg_t mm[HX_MSG_HIST];
        int mn = hx_get_messages(mm, HX_MSG_HIST, 0);
        o = 0; buf[0] = 0;
        char names[HX_UI_CHANNELS][HX_NAME_MAX]; int cn = hx_get_channels(names, HX_UI_CHANNELS);
        for (int i = mn - 1, k = 0; i >= 0 && k < 6 && o < sizeof buf - 80; i--, k++) {
            const hx_msg_t *m = &mm[i];
            const char *where = m->kind == HX_MSG_DM ? "DM" : (m->chan >= 0 && m->chan < cn ? names[m->chan] : "?");
            o += snprintf(buf + o, sizeof buf - o, "[%s] %s: %.60s\n", where, m->outgoing ? "You" : (m->from[0] ? m->from : "?"), m->text);
        }
        if (mn) lv_label_set_text(h_msgs, buf);

        if (s_page == P_CHAT) chat_render();
        if (s_page == P_CONTACTS) contacts_render();
    }
    // radio stats + noise chart every second
    static uint64_t last_chart = 0;
    if (now_ms - last_chart >= 1000) {
        last_chart = now_ms;
        snprintf(buf, sizeof buf, "Received %lu  -  Sent %lu  -  CRC/other errors %lu\nNoise floor %d dBm  -  Airtime used %.2f%%",
                 (unsigned long)st.rx, (unsigned long)st.tx, (unsigned long)st.rx_err, st.noise_floor, busy);
        lv_label_set_text(r_stats, buf);
        lv_chart_set_next_value(r_chart, r_ser, st.noise_floor ? st.noise_floor : LV_CHART_POINT_NONE);
        snprintf(buf, sizeof buf, "Hoptics P4 Console %s\nBoard: CrowPanel Advanced 10.1 (ESP32-P4 rev v1.3)\n"
                 "Node ID: %s\nRadio: SX1262, SMF preset, 22 dBm, TCXO 1.6 V\n"
                 "MeshCore 75b04ef running natively on ESP-IDF\nMode: companion (does not repeat)\n\nKeys stay on this device.",
                 esp_app_get_description()->version, st.pub_hex);
        lv_label_set_text(s_about, buf);
    }
    // re-render chat/contacts when you switch to them
    static int last_page = -1;
    if (s_page != last_page) { last_page = s_page; if (s_page == P_CHAT) { chat_list_render(); chat_render(); } if (s_page == P_CONTACTS) contacts_render(); }
}

// ================= build =================
void ui_start(void) {
    lvgl_port_lock(0);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, C_BG, 0); lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // top bar
    lv_obj_t *top = lv_obj_create(scr);
    lv_obj_set_pos(top, 0, 0); lv_obj_set_size(top, 1024, TOP_H);
    lv_obj_set_style_bg_color(top, C_RAIL, 0); lv_obj_set_style_border_width(top, 0, 0); lv_obj_set_style_radius(top, 0, 0);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    text(top, &lv_font_montserrat_24, C_ACC, 0, -2, "HOPTICS");
    s_top_name = text(top, &lv_font_montserrat_18, C_TEXT, 150, 2, "");
    s_top_right = text(top, &lv_font_montserrat_16, C_DIM, 520, 4, "");

    // rail
    lv_obj_t *rail = lv_obj_create(scr);
    lv_obj_set_pos(rail, 0, TOP_H); lv_obj_set_size(rail, RAIL_W, 600 - TOP_H);
    lv_obj_set_style_bg_color(rail, C_RAIL, 0); lv_obj_set_style_border_width(rail, 0, 0); lv_obj_set_style_radius(rail, 0, 0);
    lv_obj_set_style_pad_all(rail, 6, 0); lv_obj_clear_flag(rail, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < P_COUNT; i++) {
        lv_obj_t *b = lv_button_create(rail);
        lv_obj_set_pos(b, 0, i * 90); lv_obj_set_size(b, RAIL_W - 12, 84);
        lv_obj_set_style_bg_color(b, C_RAIL, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_radius(b, 12, 0);
        lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, NAV[i]); lv_obj_center(l);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_nav[i] = b;
    }
    // pages
    for (int i = 0; i < P_COUNT; i++) {
        lv_obj_t *pg = lv_obj_create(scr);
        lv_obj_set_pos(pg, RAIL_W, TOP_H); lv_obj_set_size(pg, CONTENT_W, CONTENT_H);
        lv_obj_set_style_bg_opa(pg, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(pg, 0, 0);
        lv_obj_set_style_pad_all(pg, 0, 0); lv_obj_clear_flag(pg, LV_OBJ_FLAG_SCROLLABLE);
        s_pages[i] = pg;
    }
    build_home(s_pages[P_HOME]); build_chat(s_pages[P_CHAT]); build_contacts(s_pages[P_CONTACTS]);
    build_radio(s_pages[P_RADIO]); build_settings(s_pages[P_SETTINGS]);
    map_build(s_pages[P_MAP], CONTENT_W, CONTENT_H);

    // keyboard (shared)
    s_kb = lv_keyboard_create(scr);
    lv_obj_set_size(s_kb, 1024, KB_H); lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_event_cb(s_kb, kb_event, LV_EVENT_ALL, NULL);
    lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);

    build_wifi_picker(scr);
    build_ota_prompt(scr);
    build_setup(scr);
    hx_status_t st; hx_get_status(&st);
    if (st.named) lv_obj_add_flag(s_setup, LV_OBJ_FLAG_HIDDEN);
    if (!st.radio_ok) { lv_obj_add_flag(s_setup, LV_OBJ_FLAG_HIDDEN); }

    s_toast = lv_label_create(scr);
    lv_obj_set_style_bg_color(s_toast, C_ACC, 0); lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(s_toast, C_BG, 0); lv_obj_set_style_text_font(s_toast, &lv_font_montserrat_18, 0);
    lv_obj_set_style_pad_all(s_toast, 12, 0); lv_obj_set_style_radius(s_toast, 10, 0);
    lv_obj_align(s_toast, LV_ALIGN_TOP_MID, 0, 60); lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    show_page(P_HOME);
    lv_keyboard_set_textarea(s_kb, NULL);
    if (!st.radio_ok) toast("Radio not found: check the SX1262 module");
    lv_timer_create(refresh, 250, NULL);
    lvgl_port_unlock();
}
