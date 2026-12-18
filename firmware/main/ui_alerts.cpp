// Alerts page: one card per open alert (from the once-a-second ops picture in ui.cpp) with buttons that take you
// to the fix, a 24 h mute for fleet alerts, and a 24-hour timeline of what needed attention.
// Nothing on this page ever transmits.
#include "ui_int.h"
#include "esp_timer.h"

enum { CAT_FLEET = 1, CAT_UPLINK = 2, CAT_NOISE = 4, CAT_RADIO = 8 };

// ---- mutes (RAM only: a restart brings muted alerts back, which is the safe direction) ----
#define MUTE_MAX 16
#define MUTE_MS (24ULL * 3600 * 1000)
typedef struct { uint32_t key; uint64_t until; } mute_t;
static mute_t s_mutes[MUTE_MAX];
static uint32_t mute_key(const char *tag, const char *title) {
    uint32_t h = 2166136261u;
    for (const char *q = tag; q && *q; q++) h = (h ^ (uint8_t)*q) * 16777619u;
    h = (h ^ '|') * 16777619u;
    for (const char *q = title; q && *q; q++) h = (h ^ (uint8_t)*q) * 16777619u;
    return h ? h : 1;
}
static uint64_t now_ms(void) { return (uint64_t)(esp_timer_get_time() / 1000); }
bool alerts_muted(const char *tag, const char *title) {
    uint32_t k = mute_key(tag, title); uint64_t n = now_ms();
    for (int i = 0; i < MUTE_MAX; i++) if (s_mutes[i].key == k && n < s_mutes[i].until) return true;
    return false;
}
static int mutes_active(void) { int c = 0; uint64_t n = now_ms(); for (int i = 0; i < MUTE_MAX; i++) if (s_mutes[i].key && n < s_mutes[i].until) c++; return c; }
static void mute_add(uint32_t k) {
    uint64_t n = now_ms(); int slot = 0;
    for (int i = 0; i < MUTE_MAX; i++) {                              // reuse an expired slot, else the one ending soonest
        if (s_mutes[i].key == k || !s_mutes[i].key || n >= s_mutes[i].until) { slot = i; break; }
        if (s_mutes[i].until < s_mutes[slot].until) slot = i;
    }
    s_mutes[slot].key = k; s_mutes[slot].until = n + MUTE_MS;
}

// ---- categories ----
static int cat_of(const attn_t *a) {
    if (!strcmp(a->tag, "NOT HEARD")) return CAT_FLEET;
    if (!strcmp(a->tag, "WI-FI") || !strcmp(a->tag, "UPLINK DOWN")) return CAT_UPLINK;
    if (!strcmp(a->tag, "NOISE")) return CAT_NOISE;
    if (!strcmp(a->tag, "RADIO")) return CAT_RADIO;
    return 0;
}
static lv_color_t cat_color(int cat) {
    // Night red: its accent is red like 'bad', so uplink takes the pale amber there (radio and uplink stay apart)
    switch (cat) { case CAT_FLEET: return C_WARN; case CAT_UPLINK: return hx_th()->night ? C_GOOD : C_ACC; case CAT_NOISE: return C_SOFT; default: return C_BAD; }
}

// ---- timeline: 48 half-hour buckets, newest on the right, by time since boot (no clock needed) ----
#define TL_N 48
#define TL_MS (30ULL * 60 * 1000)
static uint8_t s_tl[TL_N]; static uint32_t s_tl_slot; static bool s_tl_started;
static lv_obj_t *tl_obj;
static void tl_draw(lv_event_t *e) {
    lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a; lv_obj_get_coords(o, &a);
    int32_t w = lv_area_get_width(&a), h = lv_area_get_height(&a), step = w / TL_N, bw = step - 6;
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d); d.radius = 1; d.bg_opa = LV_OPA_COVER;
    static const int cats[4] = {CAT_FLEET, CAT_UPLINK, CAT_NOISE, CAT_RADIO};
    for (int i = 0; i < TL_N; i++) {
        int32_t x = a.x1 + i * step;
        int64_t slot = (int64_t)s_tl_slot - (TL_N - 1) + i;
        lv_area_t r = {x, a.y1, x + bw - 1, a.y2};
        if (slot < 0) { r.y1 = a.y2 - 1; d.bg_color = C_LINE; lv_draw_rect(layer, &d, &r); continue; }   // before this start
        uint8_t m = s_tl[slot % TL_N];
        d.bg_color = lv_color_mix(C_LINE, C_CARD, 110); lv_draw_rect(layer, &d, &r);                   // empty half hour
        int n = 0; for (int k = 0; k < 4; k++) if (m & cats[k]) n++;
        if (!n) continue;
        int32_t seg = (h - 2) / n, y = a.y2;                          // one stacked segment per category present
        for (int k = 0; k < 4; k++) if (m & cats[k]) {
            lv_area_t s = {x, y - seg + 1, x + bw - 1, y};
            d.bg_color = cat_color(cats[k]); lv_draw_rect(layer, &d, &s);
            y -= seg;
        }
    }
}
static void tl_capture(uint64_t ms) {
    uint32_t cur = (uint32_t)(ms / TL_MS);
    bool moved = false;
    if (!s_tl_started) { s_tl_started = true; s_tl_slot = cur; memset(s_tl, 0, sizeof s_tl); moved = true; }
    for (int guard = 0; s_tl_slot < cur && guard < TL_N; guard++) { s_tl_slot++; s_tl[s_tl_slot % TL_N] = 0; moved = true; }
    if (s_tl_slot < cur) s_tl_slot = cur;                             // more than a day passed: everything was cleared
    uint8_t m = 0;
    for (int i = 0; i < s_attn_n; i++) m |= (uint8_t)cat_of(&s_attn[i]);
    uint8_t *b = &s_tl[s_tl_slot % TL_N];
    if ((*b | m) != *b) { *b |= m; moved = true; }
    if (moved && tl_obj) lv_obj_invalidate(tl_obj);
}

// ---- cards ----
static lv_obj_t *al_list, *al_sub, *al_unmute; static uint32_t al_sig = 1;
typedef struct { uint32_t key; int page; } act_t;
static act_t s_act[ATTN_MAX];                                         // per card: what its buttons act on
static lv_obj_t *al_ti[ATTN_MAX], *al_su[ATTN_MAX];                    // per card: title and detail, updated in place
static void open_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= ATTN_MAX) return;
    if (s_act[i].page == P_ALERTS) area_open(); else show_page(s_act[i].page);   // area desk items open the desk
}
static void mute_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= ATTN_MAX || !s_act[i].key) return;
    mute_add(s_act[i].key); al_sig = 1;
    toast("Muted for 24 hours. It comes back if a restart happens first.");
}
static void unmute_cb(lv_event_t *) { memset(s_mutes, 0, sizeof s_mutes); al_sig = 1; toast("Alerts unmuted"); }

static lv_obj_t *act_btn(lv_obj_t *p, int x, int w, const char *t, lv_color_t c, bool strong, lv_event_cb_t cb, int i) {
    lv_obj_t *b = button(p, x, 25, w, 44, t, cb, (void *)(intptr_t)i, false);
    if (strong) {                                                     // tinted in the alert's colour
        lv_obj_set_style_bg_color(b, lv_color_mix(c, C_CARD, 50), 0); lv_obj_set_style_border_color(b, c, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(b, 0), c, 0);
    }
    lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &hx_f16, 0);
    return b;
}
static lv_obj_t *alert_card(const char *icon, lv_color_t c, const char *tag, const char *title, const char *sub, int i) {
    lv_obj_t *k = box(al_list, 0, 0, CONTENT_W - 24, 94, C_CARD);
    lv_obj_set_style_pad_all(k, 0, 0);
    lv_obj_t *bar = lv_obj_create(k);
    lv_obj_set_pos(bar, 0, 0); lv_obj_set_size(bar, 3, 92);
    lv_obj_set_style_bg_color(bar, c, 0); lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0); lv_obj_set_style_border_width(bar, 0, 0); lv_obj_set_style_radius(bar, 0, 0);
    no_click(bar);
    lv_obj_t *ib = lv_obj_create(k);
    lv_obj_set_pos(ib, 20, 20); lv_obj_set_size(ib, 52, 52);
    lv_obj_set_style_bg_color(ib, lv_color_mix(c, C_CARD, 40), 0); lv_obj_set_style_bg_opa(ib, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ib, 1, 0); lv_obj_set_style_border_color(ib, c, 0); lv_obj_set_style_radius(ib, 6, 0);
    lv_obj_set_style_pad_all(ib, 0, 0); no_click(ib);
    lv_obj_t *il = text(ib, &hx_f24, c, 0, 0, icon); lv_obj_center(il);
    lv_obj_t *tg = text(k, &hx_mono12, c, 92, 14, tag); lv_obj_set_style_text_letter_space(tg, 1, 0);
    lv_obj_t *ti = text(k, &hx_ox18, C_TEXT, 92, 32, title); one_line(ti, 500);
    lv_obj_t *su = text(k, &hx_f14, C_DIM, 92, 60, sub); one_line(su, i < 0 ? CONTENT_W - 92 - 40 : 500);   // no buttons: use the width
    if (i >= 0 && i < ATTN_MAX) { al_ti[i] = ti; al_su[i] = su; }
    return k;
}
static void alerts_render(void) {
    int nm = mutes_active();
    // Rebuild only when the set of alerts changes (kind, target page, count, mutes). Titles and details that tick
    // ("3 min", "-98 dBm now") are updated in place, so the cards (and a button under a finger) are not recreated.
    uint32_t sig = 2166136261u;
    for (int i = 0; i < s_attn_n; i++) {
        for (const char *q = s_attn[i].tag; *q; q++) sig = (sig ^ (uint8_t)*q) * 16777619u;
        sig = (sig ^ (uint32_t)s_attn[i].page) * 16777619u;
    }
    sig ^= (uint32_t)s_attn_n * 2654435761u ^ (uint32_t)nm;
    if (sig == al_sig) {
        for (int i = 0; i < s_attn_n && i < ATTN_MAX; i++) {
            set_text_if(al_ti[i], s_attn[i].title); set_text_if(al_su[i], s_attn[i].sub);
            s_act[i].key = mute_key(s_attn[i].tag, s_attn[i].title);
        }
        return;
    }
    al_sig = sig;
    int need = 0; for (int i = 0; i < s_attn_n; i++) if (cat_of(&s_attn[i]) & (CAT_FLEET | CAT_RADIO)) need++;
    char h[112];
    char mt[24] = "";
    if (nm) snprintf(mt, sizeof mt, " \xC2\xB7 %d MUTED", nm);
    if (s_attn_n) snprintf(h, sizeof h, "%d OPEN \xC2\xB7 %d NEED%s YOU%s \xC2\xB7 NOTHING IS SENT WITHOUT YOUR OK", s_attn_n, need, need == 1 ? "S" : "", mt);
    else snprintf(h, sizeof h, "ALL CLEAR%s \xC2\xB7 NOTHING IS SENT WITHOUT YOUR OK", mt);
    set_text_if(al_sub, h);
    if (nm) lv_obj_remove_flag(al_unmute, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(al_unmute, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clean(al_list);
    memset(s_act, 0, sizeof s_act); memset(al_ti, 0, sizeof al_ti); memset(al_su, 0, sizeof al_su);
    if (!s_attn_n) {
        alert_card(LV_SYMBOL_OK, C_GOOD, "ALL CLEAR", "Everything looks good",
                   "Your fleet, uplinks and radio need nothing right now. New problems show up here and on Home.", -1);
        return;
    }
    const int RX = CONTENT_W - 24 - 2;                               // right edge inside the card
    for (int i = 0; i < s_attn_n && i < ATTN_MAX; i++) {
        const attn_t *a = &s_attn[i];
        int cat = cat_of(a);
        char tag[40];
        const char *icon = LV_SYMBOL_WARNING;
        switch (cat) {
        case CAT_FLEET:  snprintf(tag, sizeof tag, "FLEET \xC2\xB7 NOT HEARD"); break;
        case CAT_UPLINK: snprintf(tag, sizeof tag, "UPLINK \xC2\xB7 %s", strcmp(a->tag, "WI-FI") ? "MQTT DOWN" : "WI-FI"); icon = LV_SYMBOL_WIFI; break;
        case CAT_NOISE:  snprintf(tag, sizeof tag, "RADIO \xC2\xB7 NOISE"); icon = LV_SYMBOL_CHARGE; break;
        case CAT_RADIO:  snprintf(tag, sizeof tag, "RADIO \xC2\xB7 HARDWARE"); break;
        default:         snprintf(tag, sizeof tag, "AREA \xC2\xB7 %s", a->tag); icon = LV_SYMBOL_WARNING; break;
        }
        lv_obj_t *k = alert_card(icon, a->c, tag, a->title, a->sub, i);
        s_act[i].key = mute_key(a->tag, a->title); s_act[i].page = a->page;
        const char *go = a->page == P_CONTACTS ? "Show on Fleet" : a->page == P_RADIO ? "Open Radio" : a->page == P_SETTINGS ? "Open Settings" : a->page == P_ALERTS ? "Area desk" : "Open";
        if (cat == CAT_FLEET) {
            act_btn(k, RX - 16 - 124, 124, "Mute 24 h", a->c, false, mute_cb, i);
            act_btn(k, RX - 16 - 124 - 10 - 150, 150, go, a->c, true, open_cb, i);
        } else act_btn(k, RX - 16 - 150, 150, go, a->c, true, open_cb, i);
    }
}

void build_alerts(lv_obj_t *pg) {
    text(pg, &hx_ox24, C_TEXT, 16, 10, "Alerts");
    al_sub = text(pg, &hx_mono12, C_DIM, 120, 21, "");
    one_line(al_sub, 640);
    al_unmute = button(pg, CONTENT_W - 12 - 140, 6, 140, 44, "Unmute all", unmute_cb, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(al_unmute, 0), &hx_f16, 0);
    lv_obj_add_flag(al_unmute, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *ad = button(pg, CONTENT_W - 12 - 140 - 10 - 160, 6, 160, 44, LV_SYMBOL_EYE_OPEN " Area desk", [](lv_event_t *) { area_open(); }, NULL, false);
    button(pg, CONTENT_W - 12 - 140 - 10 - 160 - 10 - 120, 6, 120, 44, "Shack", [](lv_event_t *) { shack_open(); }, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(ad, 0), &hx_f16, 0);

    al_list = lv_obj_create(pg);
    lv_obj_set_pos(al_list, 12, 56); lv_obj_set_size(al_list, CONTENT_W - 24, 318);
    lv_obj_set_style_bg_opa(al_list, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(al_list, 0, 0); lv_obj_set_style_pad_all(al_list, 0, 0);
    lv_obj_set_flex_flow(al_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(al_list, 10, 0);
    lv_obj_set_scroll_dir(al_list, LV_DIR_VER);

    lv_obj_t *tc = panel(pg, 12, 384, CONTENT_W - 24, CONTENT_H - 396);
    lv_obj_set_style_pad_hor(tc, 16, 0);
    hud_label(tc, 0, 0, "LAST 24 HOURS");
    static const char *LG[4] = {"fleet", "uplink", "noise", "radio"};
    static const int CT[4] = {CAT_FLEET, CAT_UPLINK, CAT_NOISE, CAT_RADIO};
    int lx = CONTENT_W - 24 - 2 - 32 - 470;
    for (int i = 0; i < 4; i++) {                                    // legend
        lv_obj_t *sw = lv_obj_create(tc);
        lv_obj_set_pos(sw, lx, 4); lv_obj_set_size(sw, 9, 9);
        lv_obj_set_style_bg_color(sw, cat_color(CT[i]), 0); lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(sw, 0, 0); lv_obj_set_style_radius(sw, 1, 0); no_click(sw);
        text(tc, &hx_mono12, C_DIM, lx + 14, 0, LG[i]);
        lx += 76;
    }
    text(tc, &hx_mono12, C_MUTE, lx, 0, "\xC2\xB7 each bar = 30 min");
    tl_obj = lv_obj_create(tc);
    lv_obj_set_pos(tl_obj, 0, 26); lv_obj_set_size(tl_obj, CONTENT_W - 24 - 2 - 32, 46);
    lv_obj_set_style_bg_opa(tl_obj, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(tl_obj, 0, 0); lv_obj_set_style_pad_all(tl_obj, 0, 0);
    no_click(tl_obj);
    lv_obj_add_event_cb(tl_obj, tl_draw, LV_EVENT_DRAW_MAIN, NULL);
    static const char *AX[5] = {"24 h ago", "18 h", "12 h", "6 h", "now"};
    int tw = CONTENT_W - 24 - 2 - 32;
    for (int i = 0; i < 5; i++) {
        lv_obj_t *l = text(tc, &hx_mono12, C_MUTE, 0, 76, AX[i]);
        if (i == 4) lv_obj_align(l, LV_ALIGN_TOP_RIGHT, 0, 76); else lv_obj_set_x(l, i * tw / 4);
    }
    text(tc, &hx_f14, C_MUTE, 0, 96, "Weather, quakes, fires and space weather: Area desk. Clocks, grid and HF band conditions: Shack (both top right).");
}

void alerts_tick(const ui_ctx_t *c) {
    if (c->second) tl_capture(c->now_ms);                            // cheap; runs on every page so the history has no gaps
    if (s_page == P_ALERTS && (c->second || c->page_new)) alerts_render();
}
