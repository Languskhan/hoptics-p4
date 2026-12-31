// Shared internals of the Hoptics P4 Console UI. Every ui_*.cpp runs only in the LVGL task (callbacks and the
// refresh timer already hold the LVGL lock). Data comes only from node.h snapshots; nothing here touches MeshCore.
//
// Module ownership (one file per screen so work can happen in parallel):
//   ui.cpp          core: helpers, keyboard, navigation, fleet store, ops state, refresh loop, build order
//   ui_chrome.cpp   top bar + rail (status chips, badges)
//   ui_home.cpp     Home + Map side drawer
//   ui_radio.cpp    Radio page
//   ui_reach.cpp    packet details ("reach"), trace and "who hears me" pop-ups
//   ui_chat.cpp     Chats + unread tracking
//   ui_fleet.cpp    Fleet (contacts) page
//   ui_alerts.cpp   Alerts page
//   ui_settings.cpp Settings, Wi-Fi picker, OTA prompt, first-boot setup
//   theme.cpp       colour themes + generated background
#pragma once
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
#include "lvgl.h"
#include "esp_attr.h"
#include "node.h"
#include "fonts.h"
#include "theme.h"
#include "prefs.h"

// ---- colours: always read from the active theme (chosen at boot, see theme.h) ----
#define C_BG    lv_color_hex(hx_th()->bg)
#define C_RAIL  lv_color_hex(hx_th()->rail)
#define C_CARD  lv_color_hex(hx_th()->card)
#define C_LINE  lv_color_hex(hx_th()->line)
#define C_FILL  (hx_th()->light ? lv_color_mix(C_ACC, C_CARD, 45) : C_LINE)   // a fill under words: a light theme's lines are too dark for it
#define C_TEXT  lv_color_hex(hx_th()->text)
#define C_DIM   lv_color_hex(hx_th()->dim)
#define C_MUTE  lv_color_hex(hx_th()->mute)
#define C_SOFT  lv_color_hex(hx_th()->soft)
#define C_FAINT lv_color_hex(hx_th()->faint)
#define C_ACC   lv_color_hex(hx_th()->acc)
#define C_OK    lv_color_hex(hx_th()->ok)
#define C_GOOD  lv_color_hex(hx_th()->good)
#define C_WARN  lv_color_hex(hx_th()->warn)
#define C_BAD   lv_color_hex(hx_th()->bad)
#define C_MINE  lv_color_hex(hx_th()->mine)
#define C_ON_ACC lv_color_hex(hx_th()->on_acc)       // text drawn on an accent-coloured fill

// ---- layout ----
#define RAIL_W 96
#define TOP_H 52
#define CONTENT_W (1024 - RAIL_W)
#define CONTENT_H (600 - TOP_H)
#define KB_H 250
#define MAP_DRAWER 300

enum { P_HOME, P_MAP, P_CHQ, P_CONTACTS, P_CHAT, P_REGION, P_RADIO, P_ALERTS, P_SETTINGS, P_COUNT };   // P_CONTACTS = Fleet

// ---- everything a screen needs each refresh tick (built once per tick by ui.cpp) ----
typedef struct {
    hx_status_t st;
    uint64_t now_ms;
    bool changed;          // node data changed since the last tick (packets, contacts, messages...)
    bool page_new;         // the visible page changed since the last tick
    bool second;           // true on the tick that starts a new second (do 1 Hz work only then)
    const hx_pkt_t *pk;    // packet history, newest first (refreshed when changed || page_new)
    int pn;
    uint32_t msgs_v, contacts_v;
} ui_ctx_t;

// ---- shared state (owned by ui.cpp unless noted) ----
extern lv_obj_t *s_pages[P_COUNT], *s_nav[P_COUNT], *s_kb, *s_toast, *s_setup, *s_badge[P_COUNT];
extern int s_page;
extern bool s_sound;       // ui_settings.cpp: the message chime switch (saved with sound_set)
void sound_set(bool on);

// ---- small helpers (ui.cpp) ----
void set_text_if(lv_obj_t *l, const char *t);
// Show/hide only on a real change: clearing HIDDEN on a visible object still invalidates its whole area, and more
// than 32 invalidated areas in one frame make LVGL redraw the entire screen.
void show_if(lv_obj_t *o, bool show);
void text_color_if(lv_obj_t *o, lv_color_t c);   // restyle only on a real change (same reason)
void bg_color_if(lv_obj_t *o, lv_color_t c);
lv_color_t snr_color(float snr);                 // received SNR: >= 0 dB good, -7..0 amber, below -7 red
lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h, lv_color_t bg);
lv_obj_t *text(lv_obj_t *p, const lv_font_t *f, lv_color_t c, int x, int y, const char *t);
// One-line label cut with "...": width w, height one line of its font. (DOTS alone only cuts when the height is
// fixed; with the default content height a long text wraps onto a second line instead.) Set the font first.
void one_line(lv_obj_t *l, int32_t w);
lv_obj_t *button(lv_obj_t *p, int x, int y, int w, int h, const char *t, lv_event_cb_t cb, void *ud, bool primary);
lv_obj_t *field(lv_obj_t *p, int x, int y, int w, const char *placeholder, int maxlen);
lv_obj_t *panel(lv_obj_t *p, int x, int y, int w, int h);
// Data card (Home, Radio): panel with radius 4 and an optional title. solid = opaque fill, for cards whose content
// changes every second (the background behind a translucent card is re-blended on every redraw).
lv_obj_t *hud_card(lv_obj_t *p, int x, int y, int w, int h, const char *title, bool solid);
lv_obj_t *card_title(lv_obj_t *o, int x, int y, const char *title);   // Oxanium caps, accent diamond in HUD themes
void no_click(lv_obj_t *o);
void toast(const char *msg);
extern "C" void holo_open(void);                          // 3D terrain view (ui_holo.cpp), from the Map page
typedef void (*confirm_fn)(void);
void confirm(const char *title, const char *msg, const char *yes, confirm_fn fn);
void confirm_danger(const char *title, const char *msg, const char *yes, confirm_fn fn);   // same, action in the bad colour (Forget, Stop)
void ago(char *out, size_t n, uint32_t now, uint32_t t);
double miles(double la1, double lo1, double la2, double lo2);
double dist_shown(double la1, double lo1, double la2, double lo2);   // in the unit picked in Settings > Options: pair with dist_unit()
const char *type_name(uint8_t t);
const char *ptype_name(uint8_t t);
void kb_hide(void);
void show_page(int p);
void goto_cb(lv_event_t *e);
void attn_cb(lv_event_t *e);         // opens the page an attention item points at (user data = index in s_attn)
void advert_cb(lv_event_t *e);
void advert_btn_register(lv_obj_t *b, bool flood);   // both Radio page advert buttons show the shared wait
void build_note(lv_obj_t *pg, const char *title, const char *body);
void pkt_when(char *out, size_t n, const hx_status_t *st, uint32_t age_s);   // packet time: clock time, or "12s ago"
void pkt_line(char *out, size_t n, const hx_pkt_t *p, const hx_status_t *st, uint64_t now_ms, bool brief);

// ---- fleet store: your own devices (ui.cpp) ----
#define MINE_MAX 16
// A repeater is only heard directly when it adverts or relays a packet we can hear. Stock MeshCore repeaters
// flood an advert every 47 h by default, so silence on its own isn't proof of a fault.
#define MINE_QUIET_S 21600           // 6 h with no advert or relay seen: "Quiet" (amber, just information)
#define MINE_DOWN_S  (49 * 3600)     // past one full default advert interval: "Not heard" (red, needs you)
extern uint8_t s_mine[MINE_MAX][6]; extern int s_mine_n;
extern uint32_t s_mine_relay[MINE_MAX];
int mine_find(const uint8_t p[6]);
bool mine_toggle(const uint8_t p[6]);
void mine_flush(void);              // save fleet relay times now (before a planned restart)
uint32_t age_s(const hx_status_t *st, uint32_t t);
bool infra(uint8_t type);

// ---- ops picture, computed once a second (ui.cpp) ----
typedef struct { lv_color_t c; char tag[16]; char title[40]; char sub[64]; int page; } attn_t;
typedef struct { char name[HX_NAME_MAX]; char sub[48]; char st[16]; lv_color_t c; } fview_t;
typedef struct { uint32_t ppm, ppm_avg; int16_t nf, nf_avg; int rpt_heard, rpt_total; int up_on, up_ok; bool up_late; int mins; } ops_t;
#define ATTN_MAX 16
extern attn_t s_attn[ATTN_MAX]; extern int s_attn_n;
extern fview_t s_fv[MINE_MAX]; extern int s_fv_n, s_fv_bad;
extern ops_t s_ops;
extern hx_contact_t s_oc[HX_CONTACTS_MAX]; extern int s_oc_n;     // contacts snapshot, refreshed once a second

// ---- fleet rows widget (used on Home and the Map drawer) ----
typedef struct { lv_obj_t *row, *name, *sub, *st; } frow_t;
void frows_build(lv_obj_t *p, frow_t *r, int n, int y, int w);
void frows_fill(frow_t *r, int n, lv_obj_t *empty);

// ---- screens ----
void build_chrome(lv_obj_t *scr);  void chrome_tick(const ui_ctx_t *c);  void chrome_page(int p);   // ui_chrome.cpp
void badges_update(void);                                                                          // ui_chrome.cpp
void build_home(lv_obj_t *pg);     void home_tick(const ui_ctx_t *c);                               // ui_home.cpp
void build_map_extras(lv_obj_t *pg); void map_extras_tick(const ui_ctx_t *c);                       // ui_home.cpp
void build_radio(lv_obj_t *pg);    void radio_tick(const ui_ctx_t *c);                              // ui_radio.cpp
void build_chat(lv_obj_t *pg);     void chat_tick(const ui_ctx_t *c);  int chat_unread_total(void); // ui_chat.cpp
void build_contacts(lv_obj_t *pg); void contacts_tick(const ui_ctx_t *c);                           // ui_fleet.cpp
void build_chasqui(lv_obj_t *pg); void chasqui_tick(void);                       // ui_chasqui.cpp
void build_alerts(lv_obj_t *pg);   void alerts_tick(const ui_ctx_t *c);                             // ui_alerts.cpp
void build_settings(lv_obj_t *pg); void settings_tick(const ui_ctx_t *c);                           // ui_settings.cpp
void build_overlays(lv_obj_t *scr);                                                                 // ui_settings.cpp: Wi-Fi picker, OTA prompt, setup
void ui_open_dm(const uint8_t pub6[6], const char *name);                                          // ui_chat.cpp
bool ui_covered(void);   // a full-screen overlay (Wi-Fi picker, OTA, setup, packet details, dialog) hides the page: skip redraws
// ==== [C] HUD helpers and alert mutes ====
// Section label: Oxanium 14 caps with letter spacing, accent diamond in HUD themes. Pass the text in capitals.
lv_obj_t *hud_label(lv_obj_t *p, int x, int y, const char *caps);
// Alerts the owner muted on the Alerts page (24 h, kept in RAM): ops_update skips them (ui_alerts.cpp).
bool alerts_muted(const char *tag, const char *title);
// ==== [/C] ====
// ==== [B] packet reach view (ui_reach.cpp) ====
void ui_reach_open_pkt(const hx_pkt_t *p);     // full-screen packet details: route, signal, airtime, path chain
void ui_reach_open_msg(const hx_msg_t *m);     // same for a chat message (adds sender / heard-by)
// Name of the one contact whose public key starts with these hash bytes; NULL if none or more than one match.
const char *reach_hash_name(const uint8_t *h, int hs);
// How many known contacts' keys start with these bytes (2-byte codes cached per contacts change). >= 2: ambiguous.
int ui_prefix_users(const uint8_t *h, int hs);
void ui_trace_contact(const uint8_t pub6[6]);  // opens the trace view and sends a there-and-back trace on its stored route
void radioset_build(lv_obj_t *scr); void radioset_open(void);
void tones_build(lv_obj_t *scr); void tones_open(void);
void area_build(lv_obj_t *scr); void area_open(void); void area_tick(void);   // ui_area.cpp
void devices_build(lv_obj_t *scr); void devices_open(void); void devices_tick(void);
void backup_build(lv_obj_t *scr); void backup_open(void); void backup_tick(void);   // ui_backup.cpp
void options_open(void); void settings_sound_sync(void);   // ui_options.cpp: Settings > Options
void updates_build(lv_obj_t *scr); void updates_open(void); void updates_tick(void);   // ui_updates.cpp: firmware updates from GitHub   // ui_devices.cpp           // ui_tones.cpp: notification tones pop-up + editor   // ui_radioset.cpp: radio presets pop-up
void ui_discover_open(void);                   // opens "who hears me": asks nearby repeaters (max once a minute)
void reachpg_build(lv_obj_t *scr); void reachpg_open(int tab);   // ui_reachpg.cpp: the Reach page, tab 0..4
void reachpg_follow_pkt(const hx_pkt_t *p);    // Reach > Follow a packet for this packet (ours or heard)
// ==== [/B] ====
// ==== [R] region feed (ui_region.cpp; data from region.cpp) ====
void build_region(lv_obj_t *pg);   void region_tick(const ui_ctx_t *c);
// Opens this contact in the Fleet page's node drawer (ui_fleet.cpp).
void ui_fleet_open_node(const uint8_t pub6[6]);
// ==== [RS] repeater stats pop-up (ui_repstat.cpp) ====
void ui_repstat_open(const uint8_t pub6[6], const char *name);   // guest login + status request for one repeater
// ==== [/R] ====
// ==== [D] screen sleep and night dim (ui_power.cpp) ====
void power_init(void);                              // after the UI is built: wraps the touch input, starts the idle timer
void block_open(lv_event_t *e);                     // Settings > Screen and sound > Blocked: blocked senders, Unblock
void clock_open(lv_event_t *e);                     // Settings > Screen and sound > Clock button, and first start: the time zone
void power_open_settings(lv_event_t *e);            // Settings > Screen and sound > Display button
void power_user_brightness(uint8_t v, bool done);   // the Brightness slider moved (done = finger lifted)
// ==== [/D] ====
