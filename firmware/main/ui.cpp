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
#include "fonts.h"
#include "mqtt_obs.h"
#include "nvs.h"

// ---- look ----
// High-performance HMI style (ISA-101): calm grays when things are normal, color only for what needs you.
#define C_BG    lv_color_hex(0x15181C)
#define C_RAIL  lv_color_hex(0x101316)
#define C_CARD  lv_color_hex(0x1F2328)
#define C_LINE  lv_color_hex(0x2E343B)
#define C_TEXT  lv_color_hex(0xE8EAED)
#define C_DIM   lv_color_hex(0xA0A8B2)
#define C_MUTE  lv_color_hex(0x8A939D)
#define C_SOFT  lv_color_hex(0xC3C9D0)
#define C_FAINT lv_color_hex(0x5A636D)
#define C_ACC   lv_color_hex(0x5CC8F0)
#define C_OK    lv_color_hex(0xA0A8B2)
#define C_WARN  lv_color_hex(0xF2A93B)
#define C_BAD   lv_color_hex(0xF0616D)
#define C_MINE  lv_color_hex(0x0E3A4A)

#define RAIL_W 96
#define TOP_H 52
#define CONTENT_W (1024 - RAIL_W)
#define CONTENT_H (600 - TOP_H)
#define KB_H 250

enum { P_HOME, P_MAP, P_CONTACTS, P_CHAT, P_REGION, P_RADIO, P_ALERTS, P_SETTINGS, P_COUNT };   // P_CONTACTS = Fleet, P_RADIO = Tools
static const char *NAV[P_COUNT] = {LV_SYMBOL_HOME "\nHome", LV_SYMBOL_IMAGE "\nMap", LV_SYMBOL_LIST "\nFleet", LV_SYMBOL_ENVELOPE "\nChats",
                                   LV_SYMBOL_SHUFFLE "\nRegion", LV_SYMBOL_EDIT "\nTools", LV_SYMBOL_BELL "\nAlerts", LV_SYMBOL_SETTINGS "\nSettings"};

static lv_obj_t *s_pages[P_COUNT], *s_nav[P_COUNT], *s_kb, *s_top_name, *s_top_right, *s_toast, *s_setup;
static int s_page = P_HOME;
// Only touch a label when its text really changed: LVGL redraws the area on every set, even with the same text
static void set_text_if(lv_obj_t *l, const char *t) { if (l && strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }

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
    lv_obj_set_style_text_font(l, &hx_f18, 0);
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
static void confirm(const char *title, const char *msg, const char *yes, confirm_fn fn) {
    lv_obj_t *mb = lv_msgbox_create(NULL);                         // NULL parent = modal on top of everything
    lv_msgbox_add_title(mb, title);
    lv_msgbox_add_text(mb, msg);
    lv_obj_t *b1 = lv_msgbox_add_footer_button(mb, "Cancel");
    lv_obj_t *b2 = lv_msgbox_add_footer_button(mb, yes);
    lv_obj_set_user_data(b1, mb); lv_obj_set_user_data(b2, mb);
    lv_obj_set_height(b1, 48); lv_obj_set_height(b2, 48);
    lv_obj_add_event_cb(b1, confirm_no, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(b2, confirm_yes, LV_EVENT_CLICKED, (void *)fn);
    lv_obj_set_width(mb, 460); lv_obj_center(mb);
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
// When the keyboard would cover the field being typed in, slide that field's page (or pop-up) up so the
// text stays visible; slide it back when the keyboard closes.
static lv_obj_t *s_kb_lifted;
static void kb_hide(void) {
    lv_keyboard_set_textarea(s_kb, NULL); lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    if (s_kb_lifted) { lv_obj_set_style_translate_y(s_kb_lifted, 0, 0); s_kb_lifted = NULL; }
}
static void ta_focus(lv_event_t *e) {
    lv_obj_t *ta = (lv_obj_t *)lv_event_get_target(e);
    if (s_kb_lifted) { lv_obj_set_style_translate_y(s_kb_lifted, 0, 0); s_kb_lifted = NULL; }
    lv_keyboard_set_textarea(s_kb, ta);
    lv_obj_clear_flag(s_kb, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(s_kb);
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
static lv_obj_t *field(lv_obj_t *p, int x, int y, int w, const char *placeholder, int maxlen) {
    lv_obj_t *ta = lv_textarea_create(p);
    lv_obj_set_pos(ta, x, y); lv_obj_set_size(ta, w, 48);
    lv_textarea_set_one_line(ta, true); lv_textarea_set_max_length(ta, maxlen);
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_obj_set_style_bg_color(ta, C_BG, 0); lv_obj_set_style_text_color(ta, C_TEXT, 0);
    lv_obj_set_style_border_color(ta, C_LINE, 0); lv_obj_set_style_text_font(ta, &hx_f18, 0);
    lv_obj_add_event_cb(ta, ta_focus, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(ta, ta_focus, LV_EVENT_CLICKED, NULL);
    return ta;
}

// ---- navigation ----
static void chat_open_chan(int idx);
static void mark_conv_read(void); static void badges_update(void);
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

// ================= FLEET STORE: your own devices (NVS "hxui"/"mine", 6-byte key prefixes) =================
#define MINE_MAX 16
// A repeater is only heard directly when it adverts or relays a packet we can hear. Stock MeshCore repeaters
// flood an advert every 47 h by default, so silence on its own isn't proof of a fault.
#define MINE_QUIET_S 21600           // 6 h with no advert or relay seen: "Quiet" (amber, just information)
#define MINE_DOWN_S  (49 * 3600)     // past one full default advert interval: "Not heard" (red, needs you)
static uint8_t s_mine[MINE_MAX][6]; static int s_mine_n;
static uint32_t s_mine_relay[MINE_MAX];   // our clock when we last heard it relay a packet (NVS "mrel")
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
static void mine_save(void) {
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READWRITE, &h) != ESP_OK) return;
    map_set_mine(s_mine, s_mine_n);
    hx_set_watch(s_mine, s_mine_n);
    if (s_mine_n > 0) nvs_set_blob(h, "mine", s_mine, (size_t)s_mine_n * 6); else nvs_erase_key(h, "mine");
    nvs_commit(h); nvs_close(h);
    mine_relay_save();                                       // keep the relay times lined up with the list
}
static int mine_find(const uint8_t p[6]) { for (int i = 0; i < s_mine_n; i++) if (!memcmp(s_mine[i], p, 6)) return i; return -1; }
static bool mine_toggle(const uint8_t p[6]) {           // returns the new state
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
static uint32_t age_s(const hx_status_t *st, uint32_t t) { return (!st->clock_set || !t) ? UINT32_MAX : (t > st->clock ? 0 : st->clock - t); }
// Pull the relay sightings from the mesh task (it checks every hop of every path, not just the last one).
// Saved to NVS at most every 15 minutes so a restart doesn't forget them, without wearing the flash.
static void mine_relay_pull(const hx_status_t *st) {
    if (!s_mine_n) return;
    uint32_t seen[MINE_MAX]; hx_get_watch_seen(s_mine, s_mine_n, seen);
    bool newer = false;
    for (int m = 0; m < s_mine_n; m++) if (seen[m] > s_mine_relay[m]) { s_mine_relay[m] = seen[m]; newer = true; }
    if (newer && st->clock_set && st->clock - s_mine_relay_saved_at >= 900) { s_mine_relay_saved_at = st->clock; mine_relay_save(); }
}
static bool infra(uint8_t type) { return type == 2 || type == 3 || type == 4; }   // repeater, room, sensor: should always be on

// ================= OPS STATE (computed once a second, shown on Home and Map) =================
typedef struct { lv_color_t c; char tag[16]; char title[40]; char sub[64]; int page; } attn_t;
typedef struct { char name[HX_NAME_MAX]; char sub[48]; char st[16]; lv_color_t c; } fview_t;
#define ATTN_MAX 16
EXT_RAM_BSS_ATTR static attn_t s_attn[ATTN_MAX]; static int s_attn_n;
EXT_RAM_BSS_ATTR static fview_t s_fv[MINE_MAX]; static int s_fv_n, s_fv_bad;
static struct { uint32_t ppm, ppm_avg; int16_t nf, nf_avg; int rpt_heard, rpt_total; int up_on, up_ok; bool up_late; int mins; } s_ops;
EXT_RAM_BSS_ATTR static hx_contact_t s_oc[HX_CONTACTS_MAX]; static int s_oc_n;

static void attn_add(lv_color_t c, const char *tag, const char *title, const char *sub, int page) {
    if (s_attn_n >= ATTN_MAX) return;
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
        } else { snprintf(f->st, sizeof f->st, infra(c->type) ? "OK" : ""); f->c = C_MUTE; }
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
    if (!st->named) attn_add(C_ACC, "SET UP", "Name this node", "Settings, then send an advert", P_SETTINGS);
    (void)now_ms;
}

static void pkt_line(char *out, size_t n, const hx_pkt_t *p, const hx_status_t *st, uint64_t now_ms, bool brief) {
    char when[16];
    uint32_t age = (uint32_t)((now_ms - p->t_ms) / 1000);
    if (st->clock_set) { time_t t = st->clock - age; struct tm tm; localtime_r(&t, &tm); strftime(when, sizeof when, "%H:%M:%S", &tm); }
    else snprintf(when, sizeof when, "%lus ago", (unsigned long)age);
    if (p->tx) snprintf(out, n, "%s \xC2\xB7 TX \xC2\xB7 %s", when, ptype_name(p->ptype));
    else if (brief) snprintf(out, n, "%s  %s  h%u  %.0f dBm", when, ptype_name(p->ptype), p->hops, p->rssi);
    else snprintf(out, n, "%s \xC2\xB7 %s \xC2\xB7 %u hop%s%s%s \xC2\xB7 %.0f dBm \xC2\xB7 SNR %.1f", when, ptype_name(p->ptype), p->hops, p->hops == 1 ? "" : "s",
                  p->via[0] ? " via " : "", p->via, p->rssi, p->snr);
}

// ================= shared widgets =================
static lv_obj_t *panel(lv_obj_t *p, int x, int y, int w, int h) {
    lv_obj_t *o = box(p, x, y, w, h, C_CARD);
    lv_obj_set_style_border_width(o, 0, 0); lv_obj_set_style_radius(o, 8, 0); lv_obj_set_style_pad_all(o, 10, 0);
    return o;
}
static void no_click(lv_obj_t *o) { lv_obj_clear_flag(o, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE)); }
typedef struct { lv_obj_t *row, *name, *sub, *st; } frow_t;
static void frows_build(lv_obj_t *p, frow_t *r, int n, int y, int w) {
    for (int i = 0; i < n; i++) {
        lv_obj_t *o = lv_obj_create(p);
        lv_obj_set_pos(o, 0, y + i * 46); lv_obj_set_size(o, w, 44);
        lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0); lv_obj_set_style_pad_all(o, 0, 0);
        no_click(o);
        r[i].row = o;
        r[i].name = text(o, &hx_f16, C_TEXT, 0, 0, ""); lv_obj_set_width(r[i].name, w - 90); lv_label_set_long_mode(r[i].name, LV_LABEL_LONG_DOT);
        r[i].sub = text(o, &hx_f14, C_MUTE, 0, 21, ""); lv_obj_set_width(r[i].sub, w - 4); lv_label_set_long_mode(r[i].sub, LV_LABEL_LONG_DOT);
        r[i].st = text(o, &hx_f14, C_DIM, 0, 2, ""); lv_obj_align(r[i].st, LV_ALIGN_TOP_RIGHT, 0, 2);
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}
static void frows_fill(frow_t *r, int n, lv_obj_t *empty) {
    // problems first, then the rest in the order you marked them
    int k = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < s_fv_n && k < n; i++) {
            bool bad = lv_color_eq(s_fv[i].c, C_BAD);
            if ((pass == 0) != bad) continue;
            lv_label_set_text(r[k].name, s_fv[i].name); lv_label_set_text(r[k].sub, s_fv[i].sub);
            lv_label_set_text(r[k].st, s_fv[i].st); lv_obj_set_style_text_color(r[k].st, s_fv[i].c, 0);
            lv_obj_set_style_text_font(r[k].st, bad ? &hx_f16 : &hx_f14, 0);
            lv_obj_clear_flag(r[k].row, LV_OBJ_FLAG_HIDDEN); k++;
        }
    for (; k < n; k++) lv_obj_add_flag(r[k].row, LV_OBJ_FLAG_HIDDEN);
    if (s_fv_n) lv_obj_add_flag(empty, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(empty, LV_OBJ_FLAG_HIDDEN);
}
static void goto_cb(lv_event_t *e) { show_page((int)(intptr_t)lv_event_get_user_data(e)); }
static void attn_cb(lv_event_t *e) { int i = (int)(intptr_t)lv_event_get_user_data(e); if (i >= 0 && i < s_attn_n) show_page(s_attn[i].page); }
static void advert_cb(lv_event_t *e) {
    hx_status_t st; hx_get_status(&st);
    if (!st.named) { toast("Name this node first (Settings)"); return; }
    bool flood = lv_event_get_user_data(e) != NULL;
    hx_cmd_advert(flood);
    toast(flood ? "Advert sent across the mesh" : "Advert sent to nearby nodes (zero hop)");
}

// ================= HOME: ops overview =================
#define H_DOTS 80
typedef struct { lv_obj_t *val, *sub; } kpi_t;
static kpi_t h_k[5];
static lv_obj_t *h_att_hdr, *h_att_btn[3], *h_att_tag[3], *h_att_title[3], *h_att_sub[3], *h_att_foot;
static lv_obj_t *h_radar, *h_dot[H_DOTS], *h_me, *h_rlbl;
static frow_t h_fr[6]; static lv_obj_t *h_fhdr, *h_fempty;
static lv_obj_t *h_tick[3];

static void build_home(lv_obj_t *pg) {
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
static void build_map_extras(lv_obj_t *pg) {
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

// ================= placeholders for areas still being built =================
static void build_note(lv_obj_t *pg, const char *title, const char *body) {
    lv_obj_t *c = panel(pg, 10, 10, CONTENT_W - 20, 200);
    text(c, &hx_f24, C_TEXT, 0, 0, title);
    lv_obj_t *l = text(c, &hx_f16, C_DIM, 0, 44, body);
    lv_obj_set_width(l, CONTENT_W - 60); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}

// ================= ALERTS: the full attention list (Home shows the top 3) =================
static lv_obj_t *al_list, *al_head; static uint32_t al_sig = 1;
static void build_alerts(lv_obj_t *pg) {
    lv_obj_t *c = panel(pg, 10, 10, CONTENT_W - 20, CONTENT_H - 20);
    al_head = text(c, &hx_f24, C_TEXT, 0, 0, "Alerts");
    lv_obj_t *n = text(c, &hx_f14, C_DIM, 0, 34, "Things on your mesh that need a look. Tap one to jump to it. Weather and outage alerts come later and are never sent to the mesh without your OK.");
    lv_obj_set_width(n, CONTENT_W - 60); lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    al_list = lv_obj_create(c);
    lv_obj_set_pos(al_list, 0, 80); lv_obj_set_size(al_list, CONTENT_W - 48, CONTENT_H - 120);
    lv_obj_set_style_bg_opa(al_list, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(al_list, 0, 0); lv_obj_set_style_pad_all(al_list, 0, 0);
    lv_obj_set_flex_flow(al_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(al_list, 8, 0);
}
static void alerts_render(void) {
    uint32_t sig = 2166136261u;                                       // rebuild only when the list really changed
    for (int i = 0; i < s_attn_n; i++) { const char *f[3] = { s_attn[i].tag, s_attn[i].title, s_attn[i].sub };
        for (int k = 0; k < 3; k++) for (const char *q = f[k]; *q; q++) sig = (sig ^ (uint8_t)*q) * 16777619u; }
    sig ^= (uint32_t)s_attn_n;
    if (sig == al_sig) return;
    al_sig = sig;
    char h[40]; snprintf(h, sizeof h, s_attn_n ? "Alerts  (%d)" : "Alerts", s_attn_n); lv_label_set_text(al_head, h);
    lv_obj_clean(al_list);
    if (!s_attn_n) { lv_obj_t *l = text(al_list, &hx_f18, C_OK, 0, 0, LV_SYMBOL_OK "  All clear. Your repeaters and uplinks look good."); (void)l; return; }
    for (int i = 0; i < s_attn_n; i++) {
        const attn_t *a = &s_attn[i];
        lv_obj_t *b = lv_button_create(al_list);
        lv_obj_set_size(b, LV_PCT(100), 64); lv_obj_set_style_bg_color(b, C_CARD, 0); lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_border_side(b, LV_BORDER_SIDE_LEFT, 0); lv_obj_set_style_border_width(b, 4, 0); lv_obj_set_style_border_color(b, a->c, 0);
        lv_obj_t *t = text(b, &hx_f14, a->c, 4, 0, a->tag); (void)t;
        lv_obj_t *ti = text(b, &hx_f18, C_TEXT, 110, -2, a->title); lv_obj_set_width(ti, 520); lv_label_set_long_mode(ti, LV_LABEL_LONG_DOT);
        lv_obj_t *su = text(b, &hx_f14, C_DIM, 110, 24, a->sub); lv_obj_set_width(su, 640); lv_label_set_long_mode(su, LV_LABEL_LONG_DOT);
        lv_obj_add_event_cb(b, goto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)a->page);
    }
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
    // keep the reader's place: only jump to the newest message if they were already at the bottom
    bool at_bottom = lv_obj_get_scroll_bottom(c_view) < 24;
    int32_t keep_y = lv_obj_get_scroll_y(c_view);
    hx_status_t cst; hx_get_status(&cst);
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
        char hm[8] = "";                                                  // time sent/received, once the clock is set
        if (cst.clock_set && m->t > 1700000000u) { time_t tt = m->t; struct tm tm; localtime_r(&tt, &tm); strftime(hm, sizeof hm, "%H:%M", &tm); }
        if (m->outgoing) snprintf(meta, sizeof meta, "%s%sYou%s", hm, hm[0] ? "  " : "", st);
        else snprintf(meta, sizeof meta, "%s%s%s  -  %u hop%s  SNR %.1f", hm, hm[0] ? "  " : "", m->from[0] ? m->from : "?", m->hops, m->hops == 1 ? "" : "s", m->snr);
        lv_obj_t *l1 = text(b, &hx_f14, m->outgoing ? C_ACC : C_DIM, 0, 0, meta);
        lv_obj_t *l2 = lv_label_create(b);
        lv_label_set_text(l2, m->text); lv_obj_set_width(l2, LV_PCT(100)); lv_label_set_long_mode(l2, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(l2, &hx_f18, 0); lv_obj_set_style_text_color(l2, C_TEXT, 0);
        lv_obj_align_to(l2, l1, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 4);
    }
    lv_obj_update_layout(c_view);
    lv_obj_scroll_to_y(c_view, at_bottom ? LV_COORD_MAX : keep_y, LV_ANIM_OFF);
    if (s_page == P_CHAT) { mark_conv_read(); badges_update(); }    // what's on screen counts as read
}
// ---- unread tracking: channels by index, DMs by peer (newest 8 conversations) ----
#define DM_PEERS 8
typedef struct { uint8_t pub[6]; char name[HX_NAME_MAX]; uint32_t recent, last_in, read; } dmpeer_t;
static dmpeer_t s_dm[DM_PEERS]; static int s_dm_n;
static uint32_t s_chan_last[HX_UI_CHANNELS], s_chan_read[HX_UI_CHANNELS];
static lv_obj_t *s_badge[P_COUNT];
static int unread_total(void) {
    int n = 0;
    for (int i = 0; i < HX_UI_CHANNELS; i++) if (s_chan_last[i] > s_chan_read[i]) n++;
    for (int i = 0; i < s_dm_n; i++) if (s_dm[i].last_in > s_dm[i].read) n++;
    return n;
}
static void unread_scan(void) {
    EXT_RAM_BSS_ATTR static hx_msg_t all[HX_MSG_HIST];
    int n = hx_get_messages(all, HX_MSG_HIST, 0);
    for (int i = 0; i < n; i++) {
        const hx_msg_t *m = &all[i];
        if (m->kind == HX_MSG_CHAN) {
            if (!m->outgoing && m->chan >= 0 && m->chan < HX_UI_CHANNELS && m->id > s_chan_last[m->chan]) s_chan_last[m->chan] = m->id;
            continue;
        }
        int k = 0; while (k < s_dm_n && memcmp(s_dm[k].pub, m->peer, 6)) k++;
        if (k == s_dm_n) {
            if (s_dm_n < DM_PEERS) s_dm_n++;
            else { k = 0; for (int j = 1; j < DM_PEERS; j++) if (s_dm[j].recent < s_dm[k].recent) k = j; }   // replace the oldest
            memset(&s_dm[k], 0, sizeof s_dm[k]); memcpy(s_dm[k].pub, m->peer, 6);
        }
        if (m->id > s_dm[k].recent) s_dm[k].recent = m->id;
        if (!m->outgoing) { if (m->id > s_dm[k].last_in) s_dm[k].last_in = m->id; if (m->from[0]) memcpy(s_dm[k].name, m->from, HX_NAME_MAX); }
    }
}
static void mark_conv_read(void) {
    if (c_chan >= 0 && c_chan < HX_UI_CHANNELS) s_chan_read[c_chan] = s_chan_last[c_chan];
    else for (int i = 0; i < s_dm_n; i++) if (!memcmp(s_dm[i].pub, c_peer, 6)) s_dm[i].read = s_dm[i].last_in;
}
static void badges_update(void) {
    int u = unread_total(), a = s_attn_n;
    lv_obj_t *bc = s_badge[P_CHAT], *ba = s_badge[P_ALERTS];
    if (bc) { if (u) { char t[12]; snprintf(t, sizeof t, "%d", u > 99 ? 99 : u); lv_label_set_text(bc, t); lv_obj_clear_flag(bc, LV_OBJ_FLAG_HIDDEN); } else lv_obj_add_flag(bc, LV_OBJ_FLAG_HIDDEN); }
    if (ba) { if (a) { char t[12]; snprintf(t, sizeof t, "%d", a > 99 ? 99 : a); lv_label_set_text(ba, t); lv_obj_clear_flag(ba, LV_OBJ_FLAG_HIDDEN); } else lv_obj_add_flag(ba, LV_OBJ_FLAG_HIDDEN); }
}
static void dm_cb(lv_event_t *e) {
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (k >= 0 && k < s_dm_n) ui_open_dm(s_dm[k].pub, s_dm[k].name[0] ? s_dm[k].name : "Direct message");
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
        bool un = i < HX_UI_CHANNELS && s_chan_last[i] > s_chan_read[i];
        char t[HX_NAME_MAX + 8]; snprintf(t, sizeof t, "%.*s%s", HX_NAME_MAX - 1, names[i], un ? "  \xE2\x80\xA2" : "");   // dot = unread
        lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_set_width(l, 180);
        lv_obj_set_style_text_font(l, &hx_f18, 0); lv_obj_set_style_text_color(l, un ? C_ACC : C_TEXT, 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 4, 0);
        lv_obj_add_event_cb(b, conv_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    if (s_dm_n) {                                                     // recent direct-message conversations, newest first
        lv_obj_t *h = lv_label_create(c_list); lv_label_set_text(h, "DIRECT");
        lv_obj_set_style_text_font(h, &hx_f14, 0); lv_obj_set_style_text_color(h, C_DIM, 0);
        int ord[DM_PEERS]; for (int i = 0; i < s_dm_n; i++) ord[i] = i;
        for (int i = 1; i < s_dm_n; i++) { int v = ord[i], j = i; while (j > 0 && s_dm[ord[j - 1]].recent < s_dm[v].recent) { ord[j] = ord[j - 1]; j--; } ord[j] = v; }
        for (int q = 0; q < s_dm_n; q++) {
            int k = ord[q]; const dmpeer_t *d = &s_dm[k];
            bool cur = c_chan < 0 && !memcmp(d->pub, c_peer, 6), un = d->last_in > d->read;
            lv_obj_t *b = lv_button_create(c_list);
            lv_obj_set_size(b, LV_PCT(100), 52);
            lv_obj_set_style_bg_color(b, cur ? C_LINE : C_CARD, 0); lv_obj_set_style_shadow_width(b, 0, 0);
            char t[HX_NAME_MAX + 16];
            if (d->name[0]) snprintf(t, sizeof t, LV_SYMBOL_ENVELOPE " %s%s", d->name, un ? "  \xE2\x80\xA2" : "");
            else snprintf(t, sizeof t, LV_SYMBOL_ENVELOPE " %02X%02X%s", d->pub[0], d->pub[1], un ? "  \xE2\x80\xA2" : "");
            lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_set_width(l, 180);
            lv_obj_set_style_text_font(l, &hx_f16, 0); lv_obj_set_style_text_color(l, un ? C_ACC : C_TEXT, 0);
            lv_obj_align(l, LV_ALIGN_LEFT_MID, 4, 0);
            lv_obj_add_event_cb(b, dm_cb, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        }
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
    // MeshCore sends at most 160 bytes, and a channel post also carries "YourName: ". Refuse instead of letting
    // the radio cut the message (possibly mid-letter) while the screen shows it whole.
    size_t lim = 160, len = strlen(t);
    if (c_chan >= 0) { size_t pre = strnlen(st.name, HX_NAME_MAX) + 2; lim = pre < lim ? lim - pre : 0; }
    if (len > lim) {
        char m[72]; snprintf(m, sizeof m, "Too long for one mesh message (%u of %u; emoji count as 4)", (unsigned)len, (unsigned)lim);
        toast(m); return;
    }
    if (c_chan >= 0) hx_cmd_send_chan(c_chan, t); else hx_cmd_send_dm(c_peer, t);
    lv_textarea_set_text(c_input, "");
}
static void build_chat(lv_obj_t *pg) {
    c_list = lv_obj_create(pg);
    lv_obj_set_pos(c_list, 12, 12); lv_obj_set_size(c_list, 220, CONTENT_H - 24);
    lv_obj_set_style_bg_color(c_list, C_CARD, 0); lv_obj_set_style_border_color(c_list, C_LINE, 0); lv_obj_set_style_radius(c_list, 12, 0);
    lv_obj_set_flex_flow(c_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(c_list, 6, 0); lv_obj_set_style_pad_all(c_list, 8, 0);

    lv_obj_t *right = box(pg, 244, 12, CONTENT_W - 256, CONTENT_H - 24, C_CARD);
    c_head = text(right, &hx_f20, C_ACC, 0, 0, c_title);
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
static void contacts_render(void);
static void mine_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= k_n) return;
    bool on = mine_toggle(k_buf[i].pub);
    toast(on ? "Added to your fleet" : "Removed from your fleet");
    contacts_render();
}
static void contacts_render(void) {
    hx_status_t st; hx_get_status(&st);
    k_n = hx_get_contacts(k_buf, HX_UI_CONTACTS);
    char hdr[112]; snprintf(hdr, sizeof hdr, "My fleet: %d marked  \xC2\xB7  %d contacts heard%s", s_mine_n, k_n, k_n > 120 ? "  \xC2\xB7  showing 120" : "");
    lv_label_set_text(k_count, hdr);
    int32_t keep_y = lv_obj_get_scroll_y(k_list);                     // a refresh must not throw the reader back to the top
    lv_obj_clean(k_list);
    int shown = 0;
    for (int pass = 0; pass < 2; pass++)                            // your own devices first
    for (int i = 0; i < k_n && shown < 120; i++) {                  // keep the widget count sane
        const hx_contact_t *c = &k_buf[i];
        bool mine = mine_find(c->pub) >= 0;
        if ((pass == 0) != mine) continue;
        shown++;
        lv_obj_t *b = lv_button_create(k_list);
        lv_obj_set_size(b, LV_PCT(100), 56);
        lv_obj_set_style_bg_color(b, C_CARD, 0); lv_obj_set_style_shadow_width(b, 0, 0);
        int mi = mine_find(c->pub);
        bool relayed = mi >= 0 && s_mine_relay[mi] > c->last_heard;
        uint32_t heard = relayed ? s_mine_relay[mi] : c->last_heard;
        char a[16]; ago(a, sizeof a, st.clock, heard);
        char dist[24] = "";
        if (st.gps_fix && (c->lat || c->lon)) snprintf(dist, sizeof dist, "  %.1f mi", miles(st.lat, st.lon, c->lat / 1e6, c->lon / 1e6));
        char route[24];
        if (c->path_len == 0xFF) snprintf(route, sizeof route, "flood");
        else snprintf(route, sizeof route, "%u hop%s", c->path_len & 63, (c->path_len & 63) == 1 ? "" : "s");
        char line[128];
        snprintf(line, sizeof line, "%s", c->name[0] ? c->name : "(no name)");
        lv_obj_t *l = text(b, &hx_f18, C_TEXT, 4, 2, line);
        snprintf(line, sizeof line, "%s  -  %02X%02X  -  %s  -  %s %s ago%s", type_name(c->type), c->pub[0], c->pub[1], route, relayed ? "relayed" : "heard", a, dist);
        text(b, &hx_f14, C_DIM, 4, 26, line);
        (void)l;
        if (mine) lv_obj_set_style_border_color(b, C_ACC, 0), lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_t *mb = lv_button_create(b);
        lv_obj_set_size(mb, 120, 44); lv_obj_align(mb, LV_ALIGN_RIGHT_MID, 0, 0); lv_obj_set_style_shadow_width(mb, 0, 0);
        lv_obj_set_style_bg_color(mb, mine ? C_LINE : C_BG, 0); lv_obj_set_style_radius(mb, 8, 0);
        lv_obj_t *ml = lv_label_create(mb); lv_label_set_text(ml, mine ? LV_SYMBOL_OK " Mine" : "Add"); lv_obj_center(ml);
        lv_obj_set_style_text_font(ml, &hx_f16, 0); lv_obj_set_style_text_color(ml, mine ? C_ACC : C_DIM, 0);
        lv_obj_add_event_cb(mb, mine_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, contact_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    lv_obj_update_layout(k_list);
    lv_obj_scroll_to_y(k_list, keep_y, LV_ANIM_OFF);
}
static void build_contacts(lv_obj_t *pg) {
    k_count = text(pg, &hx_f20, C_ACC, 16, 12, "");
    k_list = lv_obj_create(pg);
    lv_obj_set_pos(k_list, 12, 48); lv_obj_set_size(k_list, CONTENT_W - 24, CONTENT_H - 60);
    lv_obj_set_style_bg_opa(k_list, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(k_list, 0, 0); lv_obj_set_style_pad_all(k_list, 0, 0);
    lv_obj_set_flex_flow(k_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(k_list, 6, 0);
}

// ================= RADIO =================
static lv_obj_t *r_stats, *r_hdr, *r_table, *r_chart; static lv_chart_series_t *r_ser;
static void build_radio(lv_obj_t *pg) {
    lv_obj_t *c = box(pg, 12, 12, CONTENT_W - 24, 160, C_CARD);
    r_hdr = text(c, &hx_f14, C_DIM, 0, 0, "");                   // live radio settings
    lv_obj_set_width(r_hdr, 500); lv_label_set_long_mode(r_hdr, LV_LABEL_LONG_DOT);
    r_stats = text(c, &hx_f16, C_TEXT, 0, 24, "");               // stays left of the noise chart
    lv_obj_set_width(r_stats, 500); lv_label_set_long_mode(r_stats, LV_LABEL_LONG_DOT);
    button(c, 0, 84, 200, 46, LV_SYMBOL_GPS " Advert (flood)", advert_cb, (void *)1, true);
    button(c, 212, 84, 200, 46, "Zero-hop advert", advert_cb, NULL, false);
    r_chart = lv_chart_create(c);
    lv_obj_set_pos(r_chart, 520, 22); lv_obj_set_size(r_chart, 360, 100);
    lv_chart_set_type(r_chart, LV_CHART_TYPE_LINE); lv_chart_set_point_count(r_chart, 90);
    lv_chart_set_range(r_chart, LV_CHART_AXIS_PRIMARY_Y, -130, -90);
    lv_obj_set_style_bg_color(r_chart, C_BG, 0); lv_obj_set_style_border_width(r_chart, 0, 0);
    lv_obj_set_style_size(r_chart, 0, 0, LV_PART_INDICATOR);
    r_ser = lv_chart_add_series(r_chart, C_ACC, LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < 90; i++) lv_chart_set_value_by_id(r_chart, r_ser, i, LV_CHART_POINT_NONE);
    text(c, &hx_f14, C_DIM, 520, 124, "noise floor, last 90 s (-130..-90 dBm)");

    lv_obj_t *t = box(pg, 12, 184, CONTENT_W - 24, CONTENT_H - 196, C_CARD);
    text(t, &hx_f14, C_DIM, 0, 0, "   when    dir  type        route   hops  via     RSSI    SNR   bytes");
    r_table = text(t, &hx_f16, C_TEXT, 0, 22, "");
    lv_obj_set_width(r_table, CONTENT_W - 48); lv_label_set_long_mode(r_table, LV_LABEL_LONG_CLIP);
}

static void build_wifi_card(lv_obj_t *pg);
// ================= SETTINGS =================
static lv_obj_t *s_name_ta, *s_tag_ta, *s_about;
static bool s_sound = true;
static void save_name_cb(lv_event_t *) {
    const char *t = lv_textarea_get_text(s_name_ta);
    if (!t || strlen(t) < 2) { toast("Use at least 2 characters"); return; }
    hx_cmd_set_name(t); kb_hide(); toast("Name saved. Tap Advert in Tools to announce it.");
}
static void add_tag_cb(lv_event_t *) {
    const char *t = lv_textarea_get_text(s_tag_ta);
    if (!t || t[0] != '#' || strlen(t) < 2) { toast("Hashtag channels start with #, like #test"); return; }
    // Check here so the message tells the truth (the add itself runs later on the mesh task)
    char low[HX_NAME_MAX]; size_t tl = strnlen(t, sizeof low - 1); memcpy(low, t, tl); low[tl] = 0;
    for (char *q = low; *q; q++) if (*q >= 'A' && *q <= 'Z') *q = *q - 'A' + 'a';
    char names[HX_UI_CHANNELS][HX_NAME_MAX]; int n = hx_get_channels(names, HX_UI_CHANNELS);
    for (int i = 0; i < n; i++) if (!strcmp(names[i], low)) { toast("You already have that channel"); return; }
    if (n >= HX_UI_CHANNELS) { toast("This screen shows up to 8 channels, and all 8 are in use."); return; }
    hx_cmd_add_hashtag(t); lv_textarea_set_text(s_tag_ta, ""); kb_hide();
    char m[64]; snprintf(m, sizeof m, "Channel %s added", low); toast(m);
}
// Brightness and chime survive a restart (saved when you let go of the slider, not on every step: flash wear)
static void pref_save_u8(const char *k, uint8_t v) { nvs_handle_t h; if (nvs_open("hxui", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, k, v); nvs_commit(h); nvs_close(h); } }
static uint8_t pref_get_u8(const char *k, uint8_t def) { nvs_handle_t h; uint8_t v = def; if (nvs_open("hxui", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, k, &v); nvs_close(h); } return v; }
extern "C" uint8_t ui_saved_brightness(void) { uint8_t b = pref_get_u8("bri", 80); return b < 5 ? 5 : b > 100 ? 100 : b; }
static void bright_cb(lv_event_t *e) {
    lv_obj_t *sl = (lv_obj_t *)lv_event_get_target(e); uint8_t v = (uint8_t)lv_slider_get_value(sl);
    hw_backlight(v);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) pref_save_u8("bri", v);
}
static void sound_cb(lv_event_t *e) {
    s_sound = lv_obj_has_state((lv_obj_t *)lv_event_get_target(e), LV_STATE_CHECKED); if (s_sound) hw_beep(1200, 80);
    pref_save_u8("snd", s_sound ? 1 : 0);
}
static void build_settings(lv_obj_t *pg) {
    lv_obj_t *c1 = box(pg, 12, 12, 440, 150, C_CARD);
    text(c1, &hx_f14, C_DIM, 0, 0, "NODE NAME (shown to the mesh)");
    s_name_ta = field(c1, 0, 26, 290, "e.g. BLUFFS CONSOLE", 31);
    button(c1, 302, 26, 110, 48, "Save", save_name_cb, NULL, true);

    lv_obj_t *c2 = box(pg, 464, 12, 440, 150, C_CARD);
    text(c2, &hx_f14, C_DIM, 0, 0, "ADD #HASHTAG CHANNEL");
    s_tag_ta = field(c2, 0, 26, 290, "#test", 31);
    button(c2, 302, 26, 110, 48, "Add", add_tag_cb, NULL, true);

    lv_obj_t *c3 = box(pg, 12, 174, 440, 150, C_CARD);
    text(c3, &hx_f14, C_DIM, 0, 0, "SCREEN AND SOUND");
    text(c3, &hx_f16, C_TEXT, 0, 32, "Brightness");
    lv_obj_t *sl = lv_slider_create(c3); lv_obj_set_pos(sl, 110, 36); lv_obj_set_width(sl, 290);
    lv_slider_set_range(sl, 5, 100); lv_slider_set_value(sl, ui_saved_brightness(), LV_ANIM_OFF);
    lv_obj_add_event_cb(sl, bright_cb, LV_EVENT_VALUE_CHANGED, NULL); lv_obj_add_event_cb(sl, bright_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_set_height(sl, 16); lv_obj_set_ext_click_area(sl, 20);
    text(c3, &hx_f16, C_TEXT, 0, 82, "Message chime");
    s_sound = pref_get_u8("snd", 1) != 0;
    lv_obj_t *sw = lv_switch_create(c3); lv_obj_set_pos(sw, 140, 74); lv_obj_set_size(sw, 72, 40); if (s_sound) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, sound_cb, LV_EVENT_VALUE_CHANGED, NULL);

    build_wifi_card(pg);

    lv_obj_t *c4 = box(pg, 464, 174, 440, 362, C_CARD);
    text(c4, &hx_f14, C_DIM, 0, 0, "ABOUT");
    s_about = text(c4, &hx_f16, C_TEXT, 0, 26, "");
    lv_obj_set_width(s_about, 412); lv_label_set_long_mode(s_about, LV_LABEL_LONG_WRAP);
}


// ================= Wi-Fi + web =================
static lv_obj_t *w_status, *w_code, *w_switch, *s_wifi, *w_list, *w_sel, *w_pass, *w_scanlbl, *s_ota, *o_text, *o_btns;
EXT_RAM_BSS_ATTR static net_ap_t w_aps[NET_SCAN_MAX];
static int w_ap_n;
static bool w_scan_wait;
static char w_ssid[33];

static void wifi_switch_cb(lv_event_t *e) { net_set_enabled(lv_obj_has_state((lv_obj_t *)lv_event_get_target(e), LV_STATE_CHECKED)); }
static void new_code_do(void) { web_new_code(); toast("New access code. All browsers are signed out."); }
static void new_code_cb(lv_event_t *) { confirm("New access code?", "Every browser that's signed in to the dashboard will be signed out.", "New code", new_code_do); }
// The access code stays hidden until tapped (anyone walking past could read it), then hides again after 30 s
static int64_t s_code_shown_until;
static void code_show_cb(lv_event_t *) { s_code_shown_until = esp_timer_get_time() + 30LL * 1000000; }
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
static void wifi_forget_do(void) { net_forget(); toast("Wi-Fi network forgotten"); }
static void wifi_forget_cb(lv_event_t *) { confirm("Forget this Wi-Fi?", "The panel will disconnect and stop uploading until you choose a network again.", "Forget", wifi_forget_do); }
static void build_wifi_card(lv_obj_t *pg) {
    lv_obj_t *c = box(pg, 12, 336, 440, 200, C_CARD);
    text(c, &hx_f14, C_DIM, 0, 0, "WI-FI AND WEB DASHBOARD");
    w_switch = lv_switch_create(c); lv_obj_set_pos(w_switch, 352, -4);
    lv_obj_add_event_cb(w_switch, wifi_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);
    w_status = text(c, &hx_f16, C_TEXT, 0, 26, "");
    lv_obj_set_width(w_status, 412); lv_label_set_long_mode(w_status, LV_LABEL_LONG_WRAP);
    w_code = text(c, &hx_f16, C_ACC, 0, 72, "");
    lv_obj_add_flag(w_code, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(w_code, 12);
    lv_obj_add_event_cb(w_code, code_show_cb, LV_EVENT_CLICKED, NULL);
    button(c, 0, 122, 150, 44, "Choose network", wifi_open_cb, NULL, false);
    button(c, 160, 122, 110, 44, "Forget", wifi_forget_cb, NULL, false);
    button(c, 280, 122, 132, 44, "New code", new_code_cb, NULL, false);
}
static void build_wifi_picker(lv_obj_t *scr) {
    s_wifi = lv_obj_create(scr);
    lv_obj_set_size(s_wifi, 1024, 600); lv_obj_set_pos(s_wifi, 0, 0);
    lv_obj_set_style_bg_color(s_wifi, C_BG, 0); lv_obj_set_style_border_width(s_wifi, 0, 0); lv_obj_set_style_radius(s_wifi, 0, 0);
    lv_obj_clear_flag(s_wifi, LV_OBJ_FLAG_SCROLLABLE);
    text(s_wifi, &hx_f24, C_ACC, 20, 14, "Choose a Wi-Fi network");
    w_scanlbl = text(s_wifi, &hx_f16, C_DIM, 20, 50, "");
    w_list = lv_list_create(s_wifi);
    lv_obj_set_pos(w_list, 20, 80); lv_obj_set_size(w_list, 480, 500);
    lv_obj_set_style_bg_color(w_list, C_CARD, 0); lv_obj_set_style_border_color(w_list, C_LINE, 0);
    w_sel = text(s_wifi, &hx_f18, C_TEXT, 520, 84, "");
    lv_obj_set_width(w_sel, 480); lv_label_set_long_mode(w_sel, LV_LABEL_LONG_DOT);
    w_pass = field(s_wifi, 520, 120, 330, "Wi-Fi password", 63);
    lv_textarea_set_password_mode(w_pass, true);
    lv_obj_add_event_cb(w_pass, wifi_join_cb, LV_EVENT_READY, NULL);
    button(s_wifi, 862, 120, 140, 48, "Join", wifi_join_cb, NULL, true);
    button(s_wifi, 520, 190, 140, 48, "Rescan", wifi_rescan_cb, NULL, false);
    button(s_wifi, 862, 14, 140, 48, "Close", wifi_close_cb, NULL, false);
    text(s_wifi, &hx_f14, C_DIM, 680, 196, "2.4 GHz, WPA2/WPA3 only");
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
        lv_obj_set_style_text_font(b, &hx_f18, 0);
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
    text(c, &hx_f24, C_WARN, 0, 0, "Install firmware update?");
    o_text = text(c, &hx_f18, C_TEXT, 0, 44, "");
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
    if (esp_timer_get_time() < s_code_shown_until) {
        char fp[64]; web_get_fingerprint(fp, sizeof fp);
        web_get_code(code, sizeof code);
        snprintf(b, sizeof b, "Access code  %s\nCertificate starts %s", code, fp[0] ? fp : "(after Wi-Fi joins)");
        memset(code, 0, sizeof code);
    } else snprintf(b, sizeof b, "Access code  \xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2  (tap to show)");
    if (strcmp(lv_label_get_text(w_code), b)) lv_label_set_text(w_code, b);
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
    text(s_setup, &hx_f36, C_ACC, 300, 40, "HOPTICS");
    text(s_setup, &hx_f20, C_TEXT, 300, 96, "Name this node to join the mesh");
    text(s_setup, &hx_f14, C_DIM, 300, 128, "Others will see this name. Nothing is transmitted until you send an advert.");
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
    set_text_if(s_top_name, st.named ? st.name : "(unnamed)");
    net_status_t nst; net_get_status(&nst);
    char upl[24] = "";                                        // MQTT uplinks, kept apart from the radio counters
    if (nst.connected && s_ops.up_on) snprintf(upl, sizeof upl, "MQTT %d/%d   ", s_ops.up_ok, s_ops.up_on);
    snprintf(buf, sizeof buf, "%s%s   " LV_SYMBOL_GPS " %s   RX %lu  TX %lu   %s%s",
             nst.connected ? LV_SYMBOL_WIFI "  " : "", st.radio_ok ? "SMF" : "RADIO FAIL", st.gps_fix ? "fix" : st.gps_data ? "searching" : "no GPS",
             (unsigned long)st.rx, (unsigned long)st.tx, upl, tbuf);
    set_text_if(s_top_right, buf);
    if (!st.named && lv_obj_has_flag(s_setup, LV_OBJ_FLAG_HIDDEN) == false) {} // setup stays up until named

    wifi_refresh(now_ms);
    { static uint64_t mt = 0; if (now_ms - mt >= 1000) { mt = now_ms; map_tick(); } }
    uint32_t ch = hx_change_counter();
    bool changed = ch != s_seen_change; s_seen_change = ch;

    // new incoming messages: chime + mark
    EXT_RAM_BSS_ATTR static hx_msg_t nm[16];
    int nn = hx_get_messages(nm, 16, s_seen_msg);
    for (int i = 0; i < nn; i++) {
        s_seen_msg = nm[i].id;
        if (!nm[i].outgoing && s_sound) { if (nm[i].kind == HX_MSG_DM) { hw_beep(988, 90); hw_beep(1319, 140); } else hw_beep(1047, 70); }
    }

    // ops picture (Home + Map) once a second
    uint32_t up = st.uptime_s;
    float busy = up ? 100.0f * st.airtime_ms / (up * 1000.0f) : 0;
    { static uint64_t ot = 0; if (now_ms - ot >= 1000) { ot = now_ms; ops_update(&st, now_ms);
        if (s_page == P_HOME) home_render(&st);
        if (s_page == P_MAP) map_extras_render(&st); } }

    static int pk_page = -1; bool pg_new = s_page != pk_page; pk_page = s_page;
    if (changed || pg_new) {
        EXT_RAM_BSS_ATTR static hx_pkt_t pk[HX_PKT_HIST];
        int pn = hx_get_packets(pk, HX_PKT_HIST);
        mine_relay_pull(&st);
        home_packets(pk, pn, &st, now_ms);
        if (s_page == P_MAP) map_packets(pk, pn, &st, now_ms);       // off-screen pages: skip the text work
        size_t o = 0;
        if (s_page == P_RADIO) {
        EXT_RAM_BSS_ATTR static char tb[2048]; o = 0; tb[0] = 0;
        for (int i = 0; i < pn && i < 16 && o < sizeof tb - 100; i++) {
            const hx_pkt_t *p = &pk[i];
            uint32_t age = (uint32_t)((now_ms - p->t_ms) / 1000);
            static const char *rt[4] = {"T-FLOOD", "FLOOD", "DIRECT", "T-DIRECT"};
            if (p->tx) o += snprintf(tb + o, sizeof tb - o, "%6lus   TX   %-10s  %-8s %3u\n", (unsigned long)age, ptype_name(p->ptype), rt[p->route & 3], p->hops);
            else o += snprintf(tb + o, sizeof tb - o, "%6lus   RX   %-10s  %-8s %3u   %-6s %6.1f %6.1f %5u\n", (unsigned long)age, ptype_name(p->ptype), rt[p->route & 3], p->hops, p->via[0] ? p->via : "-", p->rssi, p->snr, p->len);
        }
        lv_label_set_text(r_table, tb);
        }
    }
    // Lists rebuild only when their own data changed (not on every packet heard); Fleet also every 30 s for its ages
    {
        static uint32_t v_msgs = (uint32_t)-1, v_contacts = (uint32_t)-1; static uint64_t t_contacts = 0;
        uint32_t vm = hx_msgs_version(), vc = hx_contacts_version();
        static uint32_t v_scan = (uint32_t)-1;
        if (vm != v_scan) { v_scan = vm; unread_scan(); badges_update(); }
        if (s_page == P_CHAT && vm != v_msgs) { v_msgs = vm; chat_render(); chat_list_render(); }
        if (s_page == P_CONTACTS && (vc != v_contacts || now_ms - t_contacts >= 30000)) { v_contacts = vc; t_contacts = now_ms; contacts_render(); }
    }
    // radio stats + noise chart every second
    static uint64_t last_chart = 0;
    if (now_ms - last_chart >= 1000) {
        last_chart = now_ms;
        if (s_page == P_RADIO) {
            snprintf(buf, sizeof buf, "Received %lu \xC2\xB7 Sent %lu \xC2\xB7 Errors %lu weak, %lu strong\n"
                     "Noise floor %d dBm \xC2\xB7 Airtime %.2f%% since start",
                     (unsigned long)st.rx, (unsigned long)st.tx, (unsigned long)st.rx_err_weak, (unsigned long)st.rx_err_strong,
                     st.noise_floor, busy);
            set_text_if(r_stats, buf);
            snprintf(buf, sizeof buf, "%.3f MHz \xC2\xB7 %.1f kHz \xC2\xB7 SF%u \xC2\xB7 CR 4/%u \xC2\xB7 %d dBm \xC2\xB7 %u-byte path hashes",
                     st.freq, st.bw, st.sf, st.cr, st.tx_power, (unsigned)(st.path_hash ? st.path_hash : 2));
            set_text_if(r_hdr, buf);
        }
        lv_chart_set_next_value(r_chart, r_ser, st.noise_floor ? st.noise_floor : LV_CHART_POINT_NONE);
        if (s_page == P_SETTINGS) {
            snprintf(buf, sizeof buf, "Hoptics P4 Console %s\nBoard: CrowPanel Advanced 10.1 (ESP32-P4)\n"
                     "Node ID: %s\nRadio: SX1262  %.3f MHz  BW %.1f kHz  SF%u  CR%u  %d dBm\n"
                     "MeshCore 75b04ef running natively on ESP-IDF\nMode: companion (does not repeat)\n\nKeys stay on this device.",
                     esp_app_get_description()->version, st.pub_hex, st.freq, st.bw, st.sf, st.cr, st.tx_power);
            set_text_if(s_about, buf);
        }
    }
    // re-render chat/contacts when you switch to them
    static int last_page = -1;
    if (s_page != last_page) {
        last_page = s_page;
        if (s_page == P_CHAT) { chat_render(); chat_list_render(); }
        if (s_page == P_CONTACTS) contacts_render();
        if (s_page == P_ALERTS) alerts_render();
        if (s_page == P_HOME) home_render(&st);
        if (s_page == P_MAP) map_extras_render(&st);
    }
}

// ================= build =================
void ui_start(void) {
    lvgl_port_lock(0);
    hx_fonts_init();                                   // before any label is created
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, C_BG, 0); lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // top bar
    lv_obj_t *top = lv_obj_create(scr);
    lv_obj_set_pos(top, 0, 0); lv_obj_set_size(top, 1024, TOP_H);
    lv_obj_set_style_bg_color(top, C_RAIL, 0); lv_obj_set_style_border_width(top, 0, 0); lv_obj_set_style_radius(top, 0, 0);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    text(top, &hx_f24, C_ACC, 0, -2, "HOPTICS");
    s_top_name = text(top, &hx_f18, C_TEXT, 150, 2, "");
    lv_obj_set_width(s_top_name, 330); lv_label_set_long_mode(s_top_name, LV_LABEL_LONG_DOT);   // never runs into the status text
    s_top_right = text(top, &hx_f16, C_DIM, 0, 4, "");
    lv_obj_align(s_top_right, LV_ALIGN_TOP_RIGHT, -12, 4);        // grows to the left as the counters get longer

    // rail
    lv_obj_t *rail = lv_obj_create(scr);
    lv_obj_set_pos(rail, 0, TOP_H); lv_obj_set_size(rail, RAIL_W, 600 - TOP_H);
    lv_obj_set_style_bg_color(rail, C_RAIL, 0); lv_obj_set_style_border_width(rail, 0, 0); lv_obj_set_style_radius(rail, 0, 0);
    lv_obj_set_style_pad_all(rail, 6, 0); lv_obj_clear_flag(rail, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < P_COUNT; i++) {
        lv_obj_t *b = lv_button_create(rail);
        lv_obj_set_pos(b, 0, i * 67); lv_obj_set_size(b, RAIL_W - 12, 62);
        lv_obj_set_style_bg_color(b, C_RAIL, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_radius(b, 12, 0);
        lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, NAV[i]); lv_obj_center(l);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_style_text_font(l, &hx_f14, 0);
        lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_nav[i] = b;
        if (i == P_CHAT || i == P_ALERTS) {                                // count bubble: unread chats / open alerts
            lv_obj_t *bd = lv_label_create(b);
            lv_obj_set_style_bg_color(bd, i == P_CHAT ? C_ACC : C_WARN, 0); lv_obj_set_style_bg_opa(bd, LV_OPA_COVER, 0);
            lv_obj_set_style_text_color(bd, lv_color_hex(0x0B0F14), 0); lv_obj_set_style_text_font(bd, &hx_f14, 0);
            lv_obj_set_style_radius(bd, 10, 0); lv_obj_set_style_pad_hor(bd, 6, 0); lv_obj_set_style_pad_ver(bd, 1, 0);
            lv_obj_align(bd, LV_ALIGN_TOP_RIGHT, 2, -2); lv_obj_add_flag(bd, LV_OBJ_FLAG_HIDDEN);
            s_badge[i] = bd;
        }
    }
    // pages
    for (int i = 0; i < P_COUNT; i++) {
        lv_obj_t *pg = lv_obj_create(scr);
        lv_obj_set_pos(pg, RAIL_W, TOP_H); lv_obj_set_size(pg, CONTENT_W, CONTENT_H);
        lv_obj_set_style_bg_opa(pg, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(pg, 0, 0);
        lv_obj_set_style_pad_all(pg, 0, 0); lv_obj_clear_flag(pg, LV_OBJ_FLAG_SCROLLABLE);
        s_pages[i] = pg;
    }
    mine_load();
    build_home(s_pages[P_HOME]); build_chat(s_pages[P_CHAT]); build_contacts(s_pages[P_CONTACTS]);
    build_radio(s_pages[P_RADIO]); build_settings(s_pages[P_SETTINGS]);
    map_build(s_pages[P_MAP], CONTENT_W - MAP_DRAWER, CONTENT_H);
    build_map_extras(s_pages[P_MAP]);
    build_note(s_pages[P_REGION], "Region feed",
               "Coming next: what every SMF observer hears, pulled from CoreScope. Busiest repeaters, live packets from the whole region, "
               "and which observers are online, not just what this antenna hears.");
    build_alerts(s_pages[P_ALERTS]);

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
    lv_obj_set_style_text_color(s_toast, C_BG, 0); lv_obj_set_style_text_font(s_toast, &hx_f18, 0);
    lv_obj_set_style_pad_all(s_toast, 12, 0); lv_obj_set_style_radius(s_toast, 10, 0);
    lv_obj_align(s_toast, LV_ALIGN_TOP_MID, 0, 60); lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    show_page(P_HOME);
    lv_keyboard_set_textarea(s_kb, NULL);
    if (!st.radio_ok) toast("Radio not found: check the SX1262 module");
    lv_timer_create(refresh, 250, NULL);
    lvgl_port_unlock();
}
