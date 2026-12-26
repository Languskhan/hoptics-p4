// Hoptics P4 Console UI core (1024x600): shared helpers, keyboard, navigation, fleet store, ops picture,
// refresh loop and build order. Screens live in ui_*.cpp (see ui_int.h for who owns what).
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
#include "ui_int.h"
#include "diag.h"
#include "tones.h"
#include "area.h"
#include <time.h>
#include "net.h"
#include "map.h"
#include "fonts.h"
#include "mqtt_obs.h"
#include "nvs.h"

void chrome_raise(void);                               // ui_chrome.cpp
lv_obj_t *s_pages[P_COUNT], *s_nav[P_COUNT], *s_kb, *s_toast, *s_setup, *s_badge[P_COUNT];
int s_page = P_HOME;
// Only touch a label when its text really changed: LVGL redraws the area on every set, even with the same text
void set_text_if(lv_obj_t *l, const char *t) { if (l && strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }
void show_if(lv_obj_t *o, bool show) {
    if (o && show == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) { if (show) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }
}
void text_color_if(lv_obj_t *o, lv_color_t c) { if (!lv_color_eq(lv_obj_get_style_text_color(o, 0), c)) lv_obj_set_style_text_color(o, c, 0); }
void bg_color_if(lv_obj_t *o, lv_color_t c) { if (!lv_color_eq(lv_obj_get_style_bg_color(o, 0), c)) lv_obj_set_style_bg_color(o, c, 0); }
lv_color_t snr_color(float snr) { return snr >= 0 ? C_GOOD : snr >= -7 ? C_WARN : C_BAD; }

// ---- small helpers ----
// Cards: 1 px line border, radius 6, card fill at the theme's card opacity (solid in Classic), HUD corner brackets.
// A card whose content changes every second redraws faster with a solid fill: lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0).
lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h, lv_color_t bg) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_opa(o, lv_color_eq(bg, C_CARD) ? hx_th()->card_opa : (lv_opa_t)LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_border_color(o, C_LINE, 0);
    lv_obj_set_style_radius(o, 6, 0); lv_obj_set_style_pad_all(o, 12, 0); lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    hx_hud_corners(o);
    return o;
}
lv_obj_t *text(lv_obj_t *p, const lv_font_t *f, lv_color_t c, int x, int y, const char *t) {
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0); lv_obj_set_style_text_color(l, c, 0);
    lv_obj_set_pos(l, x, y); lv_label_set_text(l, t);
    return l;
}
void one_line(lv_obj_t *l, int32_t w) {
    lv_obj_set_size(l, w, lv_font_get_line_height(lv_obj_get_style_text_font(l, LV_PART_MAIN)));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
}
lv_obj_t *button(lv_obj_t *p, int x, int y, int w, int h, const char *t, lv_event_cb_t cb, void *ud, bool primary) {
    // primary = accent fill; secondary = outlined on a dark fill. Pressed: darker accent / accent outline + tint.
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_pos(b, x, y); lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, 6, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    if (primary) {
        lv_obj_set_style_bg_color(b, C_ACC, 0); lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_mix(C_ACC, C_BG, 170), LV_STATE_PRESSED);
    } else {
        lv_obj_set_style_bg_color(b, C_BG, 0); lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_border_color(b, C_LINE, 0);
        lv_obj_set_style_bg_color(b, lv_color_mix(C_ACC, C_BG, 60), LV_STATE_PRESSED); lv_obj_set_style_border_color(b, C_ACC, LV_STATE_PRESSED);
    }
    // disabled (lv_obj_add_state(b, LV_STATE_DISABLED)): flat line-coloured fill, muted text; say why next to it
    lv_obj_set_style_bg_color(b, C_LINE, LV_STATE_DISABLED); lv_obj_set_style_border_color(b, C_LINE, LV_STATE_DISABLED);
    lv_obj_set_style_text_color(b, primary ? C_ON_ACC : C_TEXT, 0); lv_obj_set_style_text_color(b, C_MUTE, LV_STATE_DISABLED);
    lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t); lv_obj_center(l);   // label inherits the button's text colour
    lv_obj_set_style_text_font(l, &hx_f18, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

void toast(const char *msg) {
    lv_label_set_text(s_toast, msg);
    lv_obj_remove_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_to_index(s_toast, -1);
    lv_obj_set_user_data(s_toast, (void *)(uintptr_t)(uint32_t)(esp_timer_get_time() / 1000 + 3500));   // 32-bit ms deadline
}
// Two-button confirmation for actions that can't be undone with one tap
typedef void (*confirm_fn)(void);
static void confirm_yes(lv_event_t *e) {
    confirm_fn fn = (confirm_fn)lv_event_get_user_data(e);
    lv_obj_t *mb = (lv_obj_t *)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
    if (mb) lv_msgbox_close(mb);
    if (fn) fn();
}
static void confirm_no(lv_event_t *e) {
    lv_obj_t *mb = (lv_obj_t *)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
    if (mb) lv_msgbox_close(mb);
}
// danger: the action deletes or stops something (Forget, Stop): the action button and the frame in the bad colour
static void confirm_ex(const char *title, const char *msg, const char *yes, confirm_fn fn, bool danger) {
    lv_color_t ac = danger ? C_BAD : C_ACC;
    lv_obj_t *mb = lv_msgbox_create(NULL);                         // NULL parent = modal on top of everything
    lv_msgbox_add_title(mb, title);
    lv_msgbox_add_text(mb, msg);
    lv_obj_t *b1 = lv_msgbox_add_footer_button(mb, "Cancel");
    lv_obj_t *b2 = lv_msgbox_add_footer_button(mb, yes);
    lv_obj_set_user_data(b1, mb); lv_obj_set_user_data(b2, mb);
    lv_obj_set_height(b1, 48); lv_obj_set_height(b2, 48);
    // look: card with an accent border, Oxanium title, outlined Cancel and an accent action button
    lv_obj_t *ti = lv_msgbox_get_title(mb);
    if (ti) { lv_obj_set_style_text_font(ti, &hx_ox18, 0); lv_obj_set_style_text_color(ti, C_TEXT, 0); }
    lv_obj_t *hd = lv_msgbox_get_header(mb), *ft = lv_msgbox_get_footer(mb), *ct = lv_msgbox_get_content(mb);
    if (hd) { lv_obj_set_style_bg_opa(hd, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(hd, 0, 0); }
    if (ft) {   // the footer is LV_DPI_DEF/3 (43 px) tall by default: grow it to the 48 px buttons plus a gap above them
        lv_obj_set_style_bg_opa(ft, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(ft, 0, 0); lv_obj_set_style_pad_column(ft, 12, 0);
        lv_obj_set_height(ft, LV_SIZE_CONTENT); lv_obj_set_style_pad_top(ft, 16, 0); lv_obj_set_style_pad_bottom(ft, 4, 0);
        lv_obj_set_flex_align(ft, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_remove_flag(ft, LV_OBJ_FLAG_SCROLLABLE);
    }
    if (ct) { lv_obj_set_style_text_font(ct, &hx_f16, 0); lv_obj_set_style_text_color(ct, C_DIM, 0); lv_obj_remove_flag(ct, LV_OBJ_FLAG_SCROLLABLE); }
    lv_obj_t *bs[2] = { b1, b2 };
    for (int i = 0; i < 2; i++) {
        lv_obj_set_style_radius(bs[i], 6, 0); lv_obj_set_style_shadow_width(bs[i], 0, 0); lv_obj_set_style_text_font(bs[i], &hx_f18, 0);
        lv_obj_set_style_min_width(bs[i], 130, 0); lv_obj_set_style_bg_opa(bs[i], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(bs[i], i ? ac : C_BG, 0); lv_obj_set_style_text_color(bs[i], i ? C_ON_ACC : C_TEXT, 0);
        lv_obj_set_style_border_width(bs[i], i ? 0 : 1, 0); lv_obj_set_style_border_color(bs[i], C_LINE, 0);
        lv_obj_set_style_bg_color(bs[i], i ? lv_color_mix(ac, C_BG, 170) : lv_color_mix(C_ACC, C_BG, 60), LV_STATE_PRESSED);
    }
    if (danger) lv_obj_set_style_border_color(mb, C_BAD, 0);
    hx_hud_corners(mb);
    lv_obj_add_event_cb(b1, confirm_no, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(b2, confirm_yes, LV_EVENT_CLICKED, (void *)fn);
    lv_obj_set_width(mb, 460); lv_obj_center(mb);
}
void confirm(const char *title, const char *msg, const char *yes, confirm_fn fn) { confirm_ex(title, msg, yes, fn, false); }
void confirm_danger(const char *title, const char *msg, const char *yes, confirm_fn fn) { confirm_ex(title, msg, yes, fn, true); }
void ago(char *out, size_t n, uint32_t now, uint32_t t) {
    if (!t || t > now + 300) { snprintf(out, n, "-"); return; }
    uint32_t d = t > now ? 0 : now - t;                    // a clock slightly ahead of ours: "0s", not a wrapped age
    if (d < 90) snprintf(out, n, "%lus", (unsigned long)d);
    else if (d < 5400) snprintf(out, n, "%lum", (unsigned long)(d / 60));
    else if (d < 172800) snprintf(out, n, "%luh", (unsigned long)(d / 3600));
    else snprintf(out, n, "%lud", (unsigned long)(d / 86400));
}
double miles(double, double, double, double);
double dist_shown(double la1, double lo1, double la2, double lo2) { return mi_to_unit(miles(la1, lo1, la2, lo2)); }
double miles(double la1, double lo1, double la2, double lo2) {
    const double R = 3958.8, r = M_PI / 180;
    double a = sin((la2 - la1) * r / 2), b = sin((lo2 - lo1) * r / 2);
    double h = a * a + cos(la1 * r) * cos(la2 * r) * b * b;
    return 2 * R * asin(sqrt(h < 1 ? h : 1));
}
const char *type_name(uint8_t t) { static const char *n[] = {"?", "Chat", "Repeater", "Room", "Sensor"}; return t <= 4 ? n[t] : "?"; }
const char *ptype_name(uint8_t t) {
    static const char *n[16] = {"REQ", "RESP", "TXT", "ACK", "ADVERT", "GRP TXT", "GRP DATA", "ANON", "PATH", "TRACE", "MULTI", "CTRL", "?", "?", "?", "RAW"};
    return n[t & 15];
}

// ---- keyboard ----
// When the keyboard would cover the field being typed in, slide that field's page (or pop-up) up so the
// text stays visible; slide it back when the keyboard closes.
static lv_obj_t *s_kb_lifted;
void kb_hide(void) {
    lv_keyboard_set_textarea(s_kb, NULL); lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    if (s_kb_lifted) { lv_obj_set_style_translate_y(s_kb_lifted, 0, 0); s_kb_lifted = NULL; }
}
static void ta_focus(lv_event_t *e) {
    lv_obj_t *ta = (lv_obj_t *)lv_event_get_target(e);
    if (s_kb_lifted) { lv_obj_set_style_translate_y(s_kb_lifted, 0, 0); s_kb_lifted = NULL; }
    lv_keyboard_set_textarea(s_kb, ta);
    lv_obj_remove_flag(s_kb, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(s_kb, -1);
    lv_obj_update_layout(ta);
    lv_area_t a; lv_obj_get_coords(ta, &a);
    int32_t need = a.y2 + 10 - (600 - KB_H);
    if (need > 0) {
        lv_obj_t *root = ta, *scr = lv_obj_get_screen(ta);
        while (lv_obj_get_parent(root) && lv_obj_get_parent(root) != scr) root = lv_obj_get_parent(root);
        lv_obj_set_style_translate_y(root, -need, 0); s_kb_lifted = root;
    }
}
static void kb_event(lv_event_t *e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_CANCEL) kb_hide();
}
lv_obj_t *field(lv_obj_t *p, int x, int y, int w, const char *placeholder, int maxlen) {
    lv_obj_t *ta = lv_textarea_create(p);
    lv_obj_set_pos(ta, x, y); lv_obj_set_size(ta, w, 48);
    lv_textarea_set_one_line(ta, true); lv_textarea_set_max_length(ta, maxlen);
    lv_obj_set_scrollbar_mode(ta, LV_SCROLLBAR_MODE_OFF);           // one line: a scroll bar only draws over the text
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_obj_set_style_bg_color(ta, C_BG, 0); lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0); lv_obj_set_style_text_color(ta, C_TEXT, 0);
    lv_obj_set_style_border_width(ta, 1, 0); lv_obj_set_style_radius(ta, 6, 0);
    lv_obj_set_style_border_color(ta, C_LINE, 0); lv_obj_set_style_text_font(ta, &hx_f18, 0);
    lv_obj_set_style_border_color(ta, C_ACC, LV_STATE_FOCUSED);                     // accent outline while typing
    lv_obj_set_style_border_color(ta, C_ACC, (lv_style_selector_t)LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_text_color(ta, C_MUTE, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_add_event_cb(ta, ta_focus, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(ta, ta_focus, LV_EVENT_CLICKED, NULL);
    return ta;
}

// ---- navigation ----
void show_page(int p) {
    if (p < 0 || p >= P_COUNT) return;
    s_page = p; kb_hide();
    map_show(p == P_MAP);
    for (int i = 0; i < P_COUNT; i++)
        if (i == p) lv_obj_remove_flag(s_pages[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_pages[i], LV_OBJ_FLAG_HIDDEN);
    chrome_page(p);
}

// ================= FLEET STORE: your own devices (NVS "hxui"/"mine", 6-byte key prefixes) =================
uint8_t s_mine[MINE_MAX][6]; int s_mine_n;
uint32_t s_mine_relay[MINE_MAX];   // our clock when we last heard it relay a packet (NVS "mrel")
static uint32_t s_mine_relay_saved_at;   // our clock when relay times were last written to NVS
static void mine_load(void) {
    nvs_handle_t h; size_t n = sizeof s_mine;
    s_mine_n = 0; memset(s_mine_relay, 0, sizeof s_mine_relay);
    if (nvs_open("hxui", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, "mine", s_mine, &n) == ESP_OK && n <= sizeof s_mine && n % 6 == 0) s_mine_n = (int)(n / 6);
        size_t rn = sizeof s_mine_relay;                    // relay times survive a restart (same order as "mine")
        if (nvs_get_blob(h, "mrel", s_mine_relay, &rn) != ESP_OK || rn != (size_t)s_mine_n * sizeof s_mine_relay[0])
            memset(s_mine_relay, 0, sizeof s_mine_relay);
        nvs_close(h);
    }
    map_set_mine(s_mine, s_mine_n);
    hx_set_watch(s_mine, s_mine_n);
}
static void mine_relay_save(void) {
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READWRITE, &h) != ESP_OK) return;
    if (s_mine_n > 0) nvs_set_blob(h, "mrel", s_mine_relay, (size_t)s_mine_n * sizeof s_mine_relay[0]); else nvs_erase_key(h, "mrel");
    nvs_commit(h); nvs_close(h);
}
void mine_flush(void) { if (s_mine_n) mine_relay_save(); }
static void mine_save(void) {
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READWRITE, &h) != ESP_OK) return;
    map_set_mine(s_mine, s_mine_n);
    hx_set_watch(s_mine, s_mine_n);
    if (s_mine_n > 0) nvs_set_blob(h, "mine", s_mine, (size_t)s_mine_n * 6); else nvs_erase_key(h, "mine");
    nvs_commit(h); nvs_close(h);
    mine_relay_save();                                       // keep the relay times lined up with the list
}
int mine_find(const uint8_t p[6]) { for (int i = 0; i < s_mine_n; i++) if (!memcmp(s_mine[i], p, 6)) return i; return -1; }
bool mine_toggle(const uint8_t p[6]) {           // returns the new state
    int i = mine_find(p);
    if (i >= 0) {
        memmove(s_mine[i], s_mine[i + 1], (size_t)(s_mine_n - i - 1) * 6);
        memmove(&s_mine_relay[i], &s_mine_relay[i + 1], (size_t)(s_mine_n - i - 1) * sizeof s_mine_relay[0]);
        s_mine_n--; mine_save(); return false;
    }
    if (s_mine_n >= MINE_MAX) { toast("Fleet is full (16 devices)"); return false; }
    s_mine_relay[s_mine_n] = 0; memcpy(s_mine[s_mine_n++], p, 6); mine_save(); return true;
}
// seconds since t by our clock; UINT32_MAX when unknown, 0 if t is slightly ahead of our clock
uint32_t age_s(const hx_status_t *st, uint32_t t) { return (!st->clock_set || !t) ? UINT32_MAX : (t > st->clock ? 0 : st->clock - t); }
// Pull the relay sightings from the mesh task (it checks every hop of every path, not just the last one).
// Saved to NVS at most every 15 minutes so a restart doesn't forget them, without wearing the flash.
static void mine_relay_pull(const hx_status_t *st) {
    if (!s_mine_n) return;
    uint32_t seen[MINE_MAX]; hx_get_watch_seen(s_mine, s_mine_n, seen);
    bool newer = false;
    for (int m = 0; m < s_mine_n; m++) if (seen[m] > s_mine_relay[m]) { s_mine_relay[m] = seen[m]; newer = true; }
    if (newer && st->clock_set && st->clock - s_mine_relay_saved_at >= 900) { s_mine_relay_saved_at = st->clock; mine_relay_save(); }
}
bool infra(uint8_t type) { return type == 2 || type == 3 || type == 4; }   // repeater, room, sensor: should always be on

// ================= OPS STATE (computed once a second, shown on Home and Map) =================
EXT_RAM_BSS_ATTR attn_t s_attn[ATTN_MAX]; int s_attn_n;
EXT_RAM_BSS_ATTR fview_t s_fv[MINE_MAX]; int s_fv_n, s_fv_bad;
ops_t s_ops;
EXT_RAM_BSS_ATTR hx_contact_t s_oc[HX_CONTACTS_MAX]; int s_oc_n;

static void attn_add(lv_color_t c, const char *tag, const char *title, const char *sub, int page) {
    if (s_attn_n >= ATTN_MAX) return;
    if (alerts_muted(tag, title)) return;                // ==== [C] muted for 24 h on the Alerts page ==== [/C]
    attn_t *a = &s_attn[s_attn_n++];
    a->c = c; a->page = page;
    snprintf(a->tag, sizeof a->tag, "%s", tag); snprintf(a->title, sizeof a->title, "%s", title); snprintf(a->sub, sizeof a->sub, "%s", sub);
}

static void ops_update(const hx_status_t *st, uint64_t now_ms) {
    // packets per minute from the RX counter, plus per-minute history for the hour average
    static uint32_t rxs[60]; static int ri, rn;
    static uint16_t pm[60]; static int32_t nfsum; static int nfcnt; static int16_t nm[60]; static int mi, mn, sec;
    rxs[ri] = st->rx; ri = (ri + 1) % 60; if (rn < 60) rn++;
    uint32_t oldest = rn < 60 ? rxs[0] : rxs[ri];
    s_ops.ppm = st->rx - oldest;
    if (st->noise_floor) { nfsum += st->noise_floor; nfcnt++; }
    s_ops.nf = st->noise_floor;
    if (++sec >= 60) {
        sec = 0;
        pm[mi] = (uint16_t)(s_ops.ppm > 65535 ? 65535 : s_ops.ppm);
        nm[mi] = nfcnt ? (int16_t)(nfsum / nfcnt) : 0; nfsum = 0; nfcnt = 0;
        mi = (mi + 1) % 60; if (mn < 60) mn++;
    }
    s_ops.mins = mn;
    uint32_t ps = 0; int32_t ns = 0; int nk = 0;
    for (int i = 0; i < mn; i++) { ps += pm[i]; if (nm[i]) { ns += nm[i]; nk++; } }
    s_ops.ppm_avg = mn ? ps / mn : 0;
    s_ops.nf_avg = nk ? (int16_t)(ns / nk) : 0;

    // contacts: repeaters heard in the last hour, and the fleet view
    s_oc_n = hx_get_contacts(s_oc, HX_CONTACTS_MAX);
    s_ops.rpt_heard = s_ops.rpt_total = 0;
    for (int i = 0; i < s_oc_n; i++) if (s_oc[i].type == 2) {
        s_ops.rpt_total++;
        if (age_s(st, s_oc[i].last_heard) <= 3600) s_ops.rpt_heard++;
    }
    s_attn_n = 0; s_fv_n = 0; s_fv_bad = 0;
    if (!st->radio_ok) attn_add(C_BAD, "RADIO", "LoRa radio not found", "Check the SX1262 module", P_RADIO);
    for (int m = 0; m < s_mine_n; m++) {
        const hx_contact_t *c = NULL;
        for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, s_mine[m], 6)) { c = &s_oc[i]; break; }
        fview_t *f = &s_fv[s_fv_n++];
        if (!c) {                                                     // marked but not in contacts any more
            snprintf(f->name, sizeof f->name, "%02X%02X%02X", s_mine[m][0], s_mine[m][1], s_mine[m][2]);
            snprintf(f->sub, sizeof f->sub, "Not in contacts"); snprintf(f->st, sizeof f->st, "?"); f->c = C_MUTE; continue;
        }
        bool relayed = s_mine_relay[m] > c->last_heard;
        uint32_t heard = relayed ? s_mine_relay[m] : c->last_heard;
        char a[16]; ago(a, sizeof a, st->clock, heard);
        snprintf(f->name, sizeof f->name, "%s", c->name[0] ? c->name : "(no name)");
        snprintf(f->sub, sizeof f->sub, "%s \xC2\xB7 %s %s ago", type_name(c->type), relayed ? "relayed" : "heard", a);
        uint32_t ag = age_s(st, heard);
        bool known = ag != UINT32_MAX;
        if (infra(c->type) && known && ag > MINE_DOWN_S) {
            snprintf(f->st, sizeof f->st, "Not heard"); f->c = C_BAD; s_fv_bad++;
            char sub[64]; snprintf(sub, sizeof sub, "%s \xC2\xB7 nothing heard for %s", type_name(c->type), a);
            attn_add(C_BAD, "NOT HEARD", f->name, sub, P_CONTACTS);
        } else if (infra(c->type) && known && ag > MINE_QUIET_S) {
            snprintf(f->st, sizeof f->st, "Quiet"); f->c = C_WARN;      // information only: not counted as needing you
        } else { snprintf(f->st, sizeof f->st, !infra(c->type) ? "" : known ? "OK" : "?"); f->c = C_MUTE; }   // no clock: can't say it's OK
    }
    // uplinks (Wi-Fi + MQTT); give them two minutes after boot to connect before calling it a problem
    net_status_t nst; net_get_status(&nst);
    mqtt_slot_state_t ms[MQTT_SLOTS]; uint32_t drop; mqtt_obs_get_state(ms, &drop);
    s_ops.up_on = s_ops.up_ok = 0;
    for (int i = 0; i < MQTT_SLOTS; i++) if (ms[i].enabled) { s_ops.up_on++; if (ms[i].connected) s_ops.up_ok++; }
    bool settled = st->uptime_s > 120;
    if (settled && nst.enabled && nst.have_creds && !nst.connected)
        attn_add(C_WARN, "WI-FI", "Wi-Fi not connected", nst.note[0] ? nst.note : "Trying again", P_SETTINGS);
    else if (nst.connected)
        for (int i = 0; i < MQTT_SLOTS; i++) if (ms[i].enabled && !ms[i].connected && ms[i].down_s > 120) {
            char t[40]; snprintf(t, sizeof t, "%s \xC2\xB7 %lu min", i == 0 ? "LetsMesh MQTT" : "Custom MQTT server", (unsigned long)(ms[i].down_s / 60));
            attn_add(C_WARN, "UPLINK DOWN", t, ms[i].note[0] ? ms[i].note : "Retrying", P_SETTINGS);
        }
    s_ops.up_late = false;
    for (int i = 0; i < MQTT_SLOTS; i++) if (ms[i].enabled && !ms[i].connected && ms[i].down_s > 120) s_ops.up_late = true;
    // noise floor clearly above its own hour average (needs 10 minutes of history)
    if (s_ops.mins >= 10 && s_ops.nf && s_ops.nf_avg && s_ops.nf >= s_ops.nf_avg + 6) {
        char sub[64]; snprintf(sub, sizeof sub, "%d dBm now, usually %d dBm", s_ops.nf, s_ops.nf_avg);
        attn_add(C_WARN, "NOISE", "Noise floor is up", sub, P_RADIO);
    }
    if (!st->named) attn_add(C_ACC, "SET UP", "Name this node", "Settings, then Advert on the Radio page", P_SETTINGS);
    // area desk: severe weather, a strong nearby quake in the last 6 h, a wildfire within 50 km, a geomagnetic storm
    {
        static ar_snap_t ar; static uint32_t arv = (uint32_t)-1; static bool arh;
        uint32_t v = area_version(); if (v != arv) { arv = v; arh = area_get(&ar); }
        int64_t now = st->clock_set ? (int64_t)st->clock : 0;                // 0: clock unknown, skip the time checks
        if (arh) {
            for (int i = 0; i < ar.al_n; i++) if (ar.al[i].sev >= AR_SEV_MODERATE && (!ar.al[i].ends || !now || ar.al[i].ends > now)) {
                attn_add(ar.al[i].sev >= AR_SEV_SEVERE ? C_BAD : C_WARN, "WEATHER", ar.al[i].event, ar.al[i].headline, P_ALERTS); break;   // the worst one
            }
            for (int i = 0; i < ar.q_n; i++) if (ar.q[i].mag >= 4.0f && ar.q[i].km <= 200 && now && now - ar.q[i].t < 6 * 3600) {
                char t[72], sb[64]; snprintf(t, sizeof t, "M%.1f earthquake, %.0f km away", ar.q[i].mag, ar.q[i].km); snprintf(sb, sizeof sb, "%s", ar.q[i].place);
                attn_add(C_WARN, "QUAKE", t, sb, P_ALERTS); break;
            }
            for (int i = 0; i < ar.f_n; i++) if (ar.f[i].km <= 50) {
                char t[72], sb[64]; snprintf(t, sizeof t, "%.24s fire, %.0f km away", ar.f[i].name, ar.f[i].km);
                if (ar.f[i].pct >= 0) snprintf(sb, sizeof sb, "%.0f acres, %d%% contained", ar.f[i].acres, ar.f[i].pct); else snprintf(sb, sizeof sb, "Active wildfire nearby");
                attn_add(C_WARN, "FIRE", t, sb, P_ALERTS); break;
            }
            if (ar.kp_ok && ar_g(ar.kp) >= 2) { char t[72]; snprintf(t, sizeof t, "Geomagnetic storm G%d (Kp %.1f)", ar_g(ar.kp), ar.kp); attn_add(C_WARN, "SPACE WX", t, "HF degraded, GPS may wander", P_ALERTS); }
        }
    }
    // alert tone: a red item that wasn't there a second ago (not in the first minute: everything is new at start)
    {
        static uint32_t prev[ATTN_MAX]; static int prev_n;
        uint32_t cur[ATTN_MAX]; int cn = 0; bool fresh = false;
        for (int i = 0; i < s_attn_n && cn < ATTN_MAX; i++) {
            if (!lv_color_eq(s_attn[i].c, C_BAD)) continue;
            uint32_t h = 2166136261u;
            for (const char *p = s_attn[i].tag; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
            for (const char *p = s_attn[i].title; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
            bool seen = false; for (int k = 0; k < prev_n; k++) if (prev[k] == h) seen = true;
            if (!seen) fresh = true;
            cur[cn++] = h;
        }
        if (fresh && st->uptime_s > 60) tone_event(TE_ALERT);
        memcpy(prev, cur, sizeof cur); prev_n = cn;
    }
    (void)now_ms;
}

void pkt_when(char *out, size_t n, const hx_status_t *st, uint32_t age_s) {
    if (st->clock_set) { time_t t = st->clock - age_s; struct tm tm; localtime_r(&t, &tm); prefs_time(out, n, "%H:%M:%S", &tm); }
    else snprintf(out, n, "%lus ago", (unsigned long)age_s);
}
void pkt_line(char *out, size_t n, const hx_pkt_t *p, const hx_status_t *st, uint64_t now_ms, bool brief) {
    char when[16];
    pkt_when(when, sizeof when, st, ((uint32_t)now_ms - p->t_ms) / 1000);   // t_ms is a 32-bit ms clock
    if (p->tx) snprintf(out, n, "%s \xC2\xB7 TX \xC2\xB7 %s", when, ptype_name(p->ptype));
    else if (brief) snprintf(out, n, "%s  %s  h%u  %.0f dBm", when, ptype_name(p->ptype), p->hops, p->rssi);
    else snprintf(out, n, "%s \xC2\xB7 %s \xC2\xB7 %u hop%s%s%s \xC2\xB7 %.0f dBm \xC2\xB7 SNR %.1f", when, ptype_name(p->ptype), p->hops, p->hops == 1 ? "" : "s",
                  p->via[0] ? " via " : "", p->via, p->rssi, p->snr);
}

// ================= shared widgets =================
lv_obj_t *panel(lv_obj_t *p, int x, int y, int w, int h) {
    lv_obj_t *o = box(p, x, y, w, h, C_CARD);            // same card look as box(), a little less padding
    lv_obj_set_style_pad_all(o, 10, 0);
    return o;
}
void no_click(lv_obj_t *o) { lv_obj_remove_flag(o, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE)); }
static void diamond(lv_obj_t *p, int x, int y) {
    static const lv_point_precise_t pts[5] = {{4, 1}, {7, 4}, {4, 7}, {1, 4}, {4, 1}};
    lv_obj_t *l = lv_line_create(p);
    lv_line_set_points(l, pts, 5); lv_obj_set_pos(l, x, y);
    lv_obj_set_style_line_color(l, C_ACC, 0); lv_obj_set_style_line_width(l, 3, 0);
    no_click(l);
}
lv_obj_t *card_title(lv_obj_t *o, int x, int y, const char *title) {
    bool hud = hx_th()->hud;
    if (hud) diamond(o, x, y + 3);
    lv_obj_t *t = text(o, &hx_ox14, C_DIM, x + (hud ? 14 : 0), y, title);
    lv_obj_set_style_text_letter_space(t, 2, 0);
    return t;
}
lv_obj_t *hud_card(lv_obj_t *p, int x, int y, int w, int h, const char *title, bool solid) {
    lv_obj_t *o = panel(p, x, y, w, h);
    lv_obj_set_style_radius(o, 4, 0);
    if (solid) lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);      // else the theme's translucent card fill (from box())
    if (title) card_title(o, 0, 0, title);
    return o;
}
void frows_build(lv_obj_t *p, frow_t *r, int n, int y, int w) {
    for (int i = 0; i < n; i++) {
        lv_obj_t *o = lv_obj_create(p);
        lv_obj_set_pos(o, 0, y + i * 46); lv_obj_set_size(o, w, 44);
        lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0); lv_obj_set_style_pad_all(o, 0, 0);
        no_click(o);
        r[i].row = o;
        r[i].name = text(o, &hx_f16, C_TEXT, 0, 0, ""); one_line(r[i].name, w - 100);
        r[i].sub = text(o, &hx_mono12, C_MUTE, 0, 23, ""); one_line(r[i].sub, w - 4);
        r[i].st = text(o, &hx_ox14, C_DIM, 0, 2, ""); lv_obj_align(r[i].st, LV_ALIGN_TOP_RIGHT, 0, 2);
        lv_obj_set_style_text_letter_space(r[i].st, 1, 0);
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}
void frows_fill(frow_t *r, int n, lv_obj_t *empty) {
    // problems first, then the rest in the order you marked them
    int k = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < s_fv_n && k < n; i++) {
            bool bad = lv_color_eq(s_fv[i].c, C_BAD);
            if ((pass == 0) != bad) continue;
            set_text_if(r[k].name, s_fv[i].name); set_text_if(r[k].sub, s_fv[i].sub);
            char up[sizeof s_fv[i].st]; size_t j = 0;                            // status word in HUD caps ("NOT HEARD")
            for (; s_fv[i].st[j] && j + 1 < sizeof up; j++) { char ch = s_fv[i].st[j]; up[j] = (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch; }
            up[j] = 0;
            set_text_if(r[k].st, up);
            lv_color_t sc = bad ? C_BAD : s_fv[i].c; const lv_font_t *sf = bad ? &hx_ox18 : &hx_ox14;   // restyle only on change
            text_color_if(r[k].st, sc);
            if (lv_obj_get_style_text_font(r[k].st, 0) != sf) lv_obj_set_style_text_font(r[k].st, sf, 0);
            show_if(r[k].row, true); k++;
        }
    for (; k < n; k++) lv_obj_add_flag(r[k].row, LV_OBJ_FLAG_HIDDEN);
    show_if(empty, !s_fv_n);
}
void goto_cb(lv_event_t *e) { show_page((int)(intptr_t)lv_event_get_user_data(e)); }
void attn_cb(lv_event_t *e) { int i = (int)(intptr_t)lv_event_get_user_data(e); if (i >= 0 && i < s_attn_n) show_page(s_attn[i].page); }
// The mesh task waits 60 s after a flood advert and 10 s after a zero-hop one, for both kinds. Both buttons are
// registered when the Radio page is built and show the wait ("Wait 24 s", greyed) until either can be used again
// (advert_btns_tick, every tick).
static struct { lv_obj_t *b; bool flood; char lab[24]; } s_adv[2];
void advert_btn_register(lv_obj_t *b, bool flood) {
    int k = flood ? 0 : 1;
    if (!b || !lv_obj_get_child(b, 0)) return;
    s_adv[k].b = b; s_adv[k].flood = flood; snprintf(s_adv[k].lab, sizeof s_adv[k].lab, "%s", lv_label_get_text(lv_obj_get_child(b, 0)));
}
static void advert_btns_tick(void) {
    for (int i = 0; i < 2; i++) {
        if (!s_adv[i].b) continue;
        uint32_t w = hx_advert_wait_ms(s_adv[i].flood); char t[24];
        if (w) snprintf(t, sizeof t, "Wait %lu s", (unsigned long)((w + 999) / 1000));
        set_text_if(lv_obj_get_child(s_adv[i].b, 0), w ? t : s_adv[i].lab);
        if ((w != 0) != lv_obj_has_state(s_adv[i].b, LV_STATE_DISABLED)) { if (w) lv_obj_add_state(s_adv[i].b, LV_STATE_DISABLED); else lv_obj_remove_state(s_adv[i].b, LV_STATE_DISABLED); }
    }
}
void advert_cb(lv_event_t *e) {
    hx_status_t st; hx_get_status(&st);
    if (!st.named) { toast("Name this node first (Settings)"); return; }
    bool flood = lv_event_get_user_data(e) != NULL;
    lv_obj_t *b = (lv_obj_t *)lv_event_get_current_target(e);
    int k = flood ? 0 : 1;
    if (!s_adv[k].b && b && lv_obj_get_child(b, 0)) {
        s_adv[k].b = b; s_adv[k].flood = flood; snprintf(s_adv[k].lab, sizeof s_adv[k].lab, "%s", lv_label_get_text(lv_obj_get_child(b, 0)));
    }
    uint32_t w = hx_advert_wait_ms(flood);
    if (w) { char m[64]; snprintf(m, sizeof m, "Advert already sent. Next one in %lu s", (unsigned long)((w + 999) / 1000)); toast(m); return; }
    hx_cmd_advert(flood);
    toast(flood ? "Advert sent across the mesh" : "Advert sent to nearby nodes (zero hop)");
}
// ================= placeholders for areas still being built =================
void build_note(lv_obj_t *pg, const char *title, const char *body) {
    lv_obj_t *c = panel(pg, 12, 12, CONTENT_W - 24, 200);
    text(c, &hx_ox24, C_TEXT, 0, 0, title);
    lv_obj_t *l = text(c, &hx_f16, C_DIM, 0, 44, body);
    lv_obj_set_width(l, CONTENT_W - 60); lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
}

// ==== [C] HUD section label ====
// Oxanium caps with letter spacing; in HUD themes a small accent diamond sits in the label's left padding,
// drawn by the label itself (no extra object).
static void hud_diamond_draw(lv_event_t *e) {
    lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
    lv_area_t a; lv_obj_get_coords(o, &a);
    int32_t cx = a.x1 + 4, cy = (a.y1 + a.y2) / 2, r = 4;
    lv_draw_triangle_dsc_t d; lv_draw_triangle_dsc_init(&d);
    d.color = C_ACC; d.opa = LV_OPA_COVER;
    d.p[0].x = cx - r; d.p[0].y = cy; d.p[1].x = cx; d.p[1].y = cy - r; d.p[2].x = cx + r; d.p[2].y = cy;
    lv_draw_triangle(lv_event_get_layer(e), &d);
    d.p[1].y = cy + r;
    lv_draw_triangle(lv_event_get_layer(e), &d);
}
lv_obj_t *hud_label(lv_obj_t *p, int x, int y, const char *caps) {
    lv_obj_t *l = text(p, &hx_ox14, C_DIM, x, y, caps);
    lv_obj_set_style_text_letter_space(l, 2, 0);
    if (hx_th()->hud) { lv_obj_set_style_pad_left(l, 15, 0); lv_obj_add_event_cb(l, hud_diamond_draw, LV_EVENT_DRAW_MAIN_END, NULL); }
    return l;
}
// ==== [/C] ====

// ================= refresh =================
// One 250 ms timer drives every screen. Screens only do real work when they are visible or their data changed.
static uint32_t s_seen_change = 0, s_seen_msg = 0;
// True when something covering the whole screen is open above the pages (everything built after the pages on
// the screen, plus LVGL's top layer: packet details, dialogs). The page underneath can't be seen, so its
// timers and 1 Hz redraws only cost time (and re-blending of the translucent overlay).
bool ui_covered(void) {
    lv_obj_t *top = lv_layer_top();
    for (uint32_t i = 0; i < lv_obj_get_child_count(top); i++) if (!lv_obj_has_flag(lv_obj_get_child(top, (int32_t)i), LV_OBJ_FLAG_HIDDEN)) return true;
    lv_obj_t *scr = lv_obj_get_parent(s_pages[P_COUNT - 1]);
    uint32_t n = lv_obj_get_child_count(scr);
    for (uint32_t i = (uint32_t)lv_obj_get_index(s_pages[P_COUNT - 1]) + 1; i < n; i++) {
        lv_obj_t *o = lv_obj_get_child(scr, (int32_t)i);
        if (!lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) && lv_obj_get_width(o) >= 1024 && lv_obj_get_height(o) >= 600) return true;
    }
    return false;
}
static void refresh(lv_timer_t *) {
    diag_ui_alive();
    static ui_ctx_t c;
    EXT_RAM_BSS_ATTR static hx_pkt_t pk[HX_PKT_HIST];
    static int last_page = -1; static uint64_t last_sec = 0;
    hx_get_status(&c.st);
    uint32_t ch = hx_change_counter();
    c.changed = ch != s_seen_change; s_seen_change = ch;
    c.page_new = s_page != last_page; last_page = s_page;
    if (c.changed || c.page_new || !c.pk) { c.pn = hx_get_packets(pk, HX_PKT_HIST); c.pk = pk; }
    // read the clock after the packet snapshot: every packet in it is then older than now_ms (a packet logged
    // between the two reads would otherwise get a negative age, shown as ~49 days)
    c.now_ms = esp_timer_get_time() / 1000;
    // wrap-safe: the deadline is a 32-bit ms clock (a plain compare hid every toast at once after 49.7 days up)
    if (!lv_obj_has_flag(s_toast, LV_OBJ_FLAG_HIDDEN) && (int32_t)((uint32_t)c.now_ms - (uint32_t)(uintptr_t)lv_obj_get_user_data(s_toast)) > 0)
        lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    c.second = c.now_ms - last_sec >= 1000; if (c.second) last_sec = c.now_ms;
    c.msgs_v = hx_msgs_version(); c.contacts_v = hx_contacts_version();

    // new incoming messages: chime
    EXT_RAM_BSS_ATTR static hx_msg_t nm[16];
    int nn = hx_get_messages(nm, 16, s_seen_msg);
    for (int i = 0; i < nn; i++) {
        s_seen_msg = nm[i].id;
        if (!nm[i].outgoing && (nm[i].kind == HX_MSG_DM || !prefs()->dm_only)) tone_event(nm[i].kind == HX_MSG_DM ? TE_DM : TE_CHAN);   // respects the chime switch
    }
    if (c.second) { map_tick(); ops_update(&c.st, c.now_ms); devices_tick(); area_tick(); updates_tick(); backup_tick(); chasqui_tick(); }
    if (c.changed) mine_relay_pull(&c.st);

    advert_btns_tick();
    chrome_tick(&c);
    home_tick(&c); map_extras_tick(&c); radio_tick(&c); chat_tick(&c);
    contacts_tick(&c); alerts_tick(&c); settings_tick(&c);
    region_tick(&c);                                   // [R]
}

// ================= build =================
void ui_start(void) {
    lvgl_port_lock(0);
#if LV_USE_PERF_MONITOR
    lv_sysmon_hide_performance(NULL);                  // LVGL 9.3 shows it as soon as the display exists; the Settings switch shows it
#endif
    prefs_load();                                      // units, clock, animations: read by everything below
    hx_theme_load();                                   // palette first: every widget reads it
    hx_fonts_init();                                   // before any label is created
    // ==== [C] LVGL widgets in the palette ====
    hx_theme_lvgl(&hx_f14, &hx_f20);                   // keyboard, message boxes, switches, sliders, lists, fields
    // ==== [/C] ====
    lv_obj_t *scr = lv_screen_active();
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    hx_theme_paint_bg(scr);

    build_chrome(scr);                                 // top bar + rail (creates s_nav, s_badge)
    for (int i = 0; i < P_COUNT; i++) {
        lv_obj_t *pg = lv_obj_create(scr);
        lv_obj_set_pos(pg, RAIL_W, TOP_H); lv_obj_set_size(pg, CONTENT_W, CONTENT_H);
        lv_obj_set_style_bg_opa(pg, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(pg, 0, 0);
        lv_obj_set_style_pad_all(pg, 0, 0); lv_obj_remove_flag(pg, LV_OBJ_FLAG_SCROLLABLE);
        s_pages[i] = pg;
    }
    chrome_raise();                                    // top bar above the pages (ui_chrome.cpp)
    mine_load();
    build_home(s_pages[P_HOME]); build_chat(s_pages[P_CHAT]); build_contacts(s_pages[P_CONTACTS]);
    build_radio(s_pages[P_RADIO]); build_settings(s_pages[P_SETTINGS]);
    map_build(s_pages[P_MAP], CONTENT_W - MAP_DRAWER, CONTENT_H);
    build_map_extras(s_pages[P_MAP]);
    build_region(s_pages[P_REGION]);                   // [R] region feed from CoreScope (ui_region.cpp)
    build_alerts(s_pages[P_ALERTS]);
    build_chasqui(s_pages[P_CHQ]);                     // Hoptics Chasqui: the team over the mesh

    // keyboard (shared)
    s_kb = lv_keyboard_create(scr);
    lv_obj_set_size(s_kb, 1024, KB_H); lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_event_cb(s_kb, kb_event, LV_EVENT_ALL, NULL);
    lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);

    build_overlays(scr);                               // Wi-Fi picker, OTA prompt, first-boot setup (creates s_setup)
    radioset_build(scr);                               // radio presets pop-up (above the setup screen when opened from it)
    tones_build(scr);                                  // notification tones pop-up + editor
    devices_build(scr);                                // I2C add-ons pop-up
    area_build(scr);                                   // area desk pop-up
    reachpg_build(scr);                                // Reach page (opened from Map, Radio, packet details)
    updates_build(scr);                                // firmware updates from GitHub
    backup_build(scr);                                 // Settings > Backup
    hx_status_t st; hx_get_status(&st);
    if (st.named || !st.radio_ok) lv_obj_add_flag(s_setup, LV_OBJ_FLAG_HIDDEN);

    // On the system layer: above the pop-ups on the top layer (packet details, trace, who hears me), whose own
    // messages ("one trace per 15 s") would otherwise show behind them; and not counted by ui_covered().
    s_toast = lv_label_create(lv_layer_sys());
    lv_obj_set_style_bg_color(s_toast, C_CARD, 0); lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_toast, 1, 0); lv_obj_set_style_border_color(s_toast, C_ACC, 0);
    lv_obj_set_style_text_color(s_toast, C_TEXT, 0); lv_obj_set_style_text_font(s_toast, &hx_f18, 0);
    lv_obj_set_style_pad_hor(s_toast, 18, 0); lv_obj_set_style_pad_ver(s_toast, 12, 0); lv_obj_set_style_radius(s_toast, 6, 0);
    lv_obj_set_style_max_width(s_toast, 900, 0); lv_label_set_long_mode(s_toast, LV_LABEL_LONG_MODE_WRAP);   // long messages wrap on screen
    hx_hud_corners(s_toast);
    lv_obj_align(s_toast, LV_ALIGN_TOP_MID, 0, 60); lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    show_page(P_HOME);
    lv_keyboard_set_textarea(s_kb, NULL);
    if (!st.radio_ok) toast("Radio not found: check the SX1262 module");
    lv_timer_create(refresh, 250, NULL);
    power_init();                                      // [D] screen sleep / night dim, wake-only first touch
    lvgl_port_unlock();
}
