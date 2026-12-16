// Fleet page: every contact, your own devices first, with a 24-hour "heard" strip per row.
//
// Performance: the list can hold up to HX_UI_CONTACTS (350) contacts, but only K_POOL row widgets exist. The list
// is a normal LVGL scroll container whose content height comes from one invisible spacer (n x row height); on
// every scroll event the pool rows are moved to the rows that are visible (plus one above and below) and only a
// row whose contact changed is refilled. Each row's 24 bars are drawn by ONE plain object in its draw event
// (24 small fills, only when that row is redrawn), so there are no 24 x n bar objects. The list card is opaque,
// so scrolling never re-blends the background image behind it.
#include <stdlib.h>
#include "ui_int.h"

#define K_ROW_H 52
#define K_POOL 11                                  // 440 px list shows 8.5 rows: 11 covers it plus one either side
#define K_HIST_W 192                               // 24 bars x 8 px
#define DR_W 300                                   // node drawer width (over the right of the list)
#define NAME_W 236                                 // row name + tags: longer names end in "..."

enum { F_ALL, F_RPT, F_ROOM, F_CHAT, F_MINE, F_COUNT };
static const char *F_NAME[F_COUNT] = {"All", "Repeaters", "Rooms", "Chat", "Mine"};
static const int F_W[F_COUNT] = {58, 110, 80, 68, 68};

typedef struct { uint32_t bits; lv_color_t c; uint8_t step, bar; } hbars_t;   // a 24 h heard strip (see hist_draw)
typedef struct {
    lv_obj_t *row, *dot, *name, *tag, *dup, *sub, *hist, *cap, *dist, *ago, *st, *mbtn, *mlbl;
    int idx;                                       // list position shown in this slot, -1 = none
    uint8_t pub[6], type; bool mine;               // what the row shows (taps act on this, never on a stale index)
    char name_s[HX_NAME_MAX];
    hbars_t hb;
    bool sel;                                      // row shows the contact open in the drawer
} krow_t;

EXT_RAM_BSS_ATTR static hx_contact_t k_buf[HX_CONTACTS_MAX];
EXT_RAM_BSS_ATTR static uint16_t k_ord[HX_CONTACTS_MAX];
static int k_n, k_vn, k_filter = F_ALL;
static krow_t k_rows[K_POOL];
static lv_obj_t *k_list, *k_spacer, *k_empty, *k_num[5], *k_fbtn[F_COUNT];
static hx_status_t k_st;
static bool k_dirty = true;
static lv_obj_t *k_dupnote;
// Path-code collisions: MeshCore paths name each hop by the first bytes of its key (2 bytes on SMF). Two contacts
// sharing those bytes make paths through them ambiguous. Sorted list of shared codes, rebuilt per contacts version.
#define DUP_MAX 64
static uint16_t k_dupc[DUP_MAX]; static int k_dupn, k_dup_nodes;
static int u16cmp(const void *a, const void *b) { return (int)*(const uint16_t *)a - (int)*(const uint16_t *)b; }
static void dup_scan(void) {
    EXT_RAM_BSS_ATTR static uint16_t codes[HX_CONTACTS_MAX];
    int n = 0;
    for (int i = 0; i < k_n; i++) codes[n++] = (uint16_t)(k_buf[i].pub[0] << 8 | k_buf[i].pub[1]);
    qsort(codes, n, sizeof codes[0], u16cmp);
    k_dupn = 0; k_dup_nodes = 0;
    for (int i = 0; i < n;) {
        int j = i + 1; while (j < n && codes[j] == codes[i]) j++;
        if (j - i > 1) { k_dup_nodes += j - i; if (k_dupn < DUP_MAX) k_dupc[k_dupn++] = codes[i]; }
        i = j;
    }
}
// A stored route of 0 hops means a direct neighbour: say so instead of "0 hops".
static void route_txt(char *o, size_t n, uint8_t path_len) {
    uint8_t h = path_len & 63;
    if (path_len == 0xFF) snprintf(o, n, "flood");
    else if (!h) snprintf(o, n, "direct");
    else snprintf(o, n, "%u hop%s", h, h == 1 ? "" : "s");
}
// An advert's position is whatever the sender put there: only a real lat/lon is a position (0,0 = none shared).
static bool pos_ok(int32_t lat, int32_t lon) {
    return (lat || lon) && lat >= -90000000 && lat <= 90000000 && lon >= -180000000 && lon <= 180000000;
}
static bool dup_has(const uint8_t pub[6]) {
    uint16_t c = (uint16_t)(pub[0] << 8 | pub[1]);
    return bsearch(&c, k_dupc, k_dupn, sizeof c, u16cmp) != NULL;
}

// ---- status of one contact ----
typedef struct { uint32_t age; bool relayed_h; int rel_h; } kage_t;
// Age in seconds of the newest sighting: advert time, our own relay sighting (fleet devices), or, when it falls in
// a later clock hour, the newest hour of the heard strip (relay sightings of any repeater; only the hour is known,
// so the age is taken from the start of that hour: never younger than the truth). UINT32_MAX = unknown.
static kage_t contact_age(const hx_contact_t *c) {
    uint32_t t = c->last_heard;
    int mi = mine_find(c->pub);
    if (mi >= 0 && s_mine_relay[mi] > t) t = s_mine_relay[mi];
    kage_t a = { age_s(&k_st, t), false, -1 };
    uint32_t bits = hx_heard_now(c, k_st.clock_set, k_st.clock);
    if (bits) {
        int h = 0; while (!(bits & (1u << h))) h++;
        uint32_t start = (k_st.clock / 3600u - (uint32_t)h) * 3600u;  // start of the newest hour it was heard
        if (!t || start / 3600u > t / 3600u) { a.age = k_st.clock - start; a.relayed_h = true; a.rel_h = h + 1; }
    }
    return a;
}
enum { S_UNKNOWN, S_ONLINE, S_QUIET, S_DOWN };
static int status_of(uint32_t age) { return age == UINT32_MAX ? S_UNKNOWN : age <= MINE_QUIET_S ? S_ONLINE : age <= MINE_DOWN_S ? S_QUIET : S_DOWN; }

static bool passes(const hx_contact_t *c) {
    switch (k_filter) {
    case F_RPT: return c->type == 2;
    case F_ROOM: return c->type == 3;
    case F_CHAT: return c->type == 1;
    case F_MINE: return mine_find(c->pub) >= 0;
    default: return true;
    }
}

// ---- heard strip: one object, 24 bars drawn in its draw event ----
static void hist_draw(lv_event_t *e) {
    lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
    const hbars_t *h = (const hbars_t *)lv_event_get_user_data(e);
    lv_area_t a; lv_obj_get_coords(o, &a);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_draw_rect_dsc_t on, off; lv_draw_rect_dsc_init(&on); lv_draw_rect_dsc_init(&off);
    on.bg_color = h->c; on.bg_opa = LV_OPA_COVER; on.radius = 1;
    off.bg_color = C_LINE; off.bg_opa = LV_OPA_COVER; off.radius = 0;
    for (int i = 0; i < 24; i++) {                                  // oldest hour on the left, this hour on the right
        bool heard = h->bits & (1u << (23 - i));
        lv_area_t b = { a.x1 + i * h->step, heard ? a.y1 : a.y2 - 1, a.x1 + i * h->step + h->bar - 1, a.y2 };
        lv_draw_rect(layer, heard ? &on : &off, &b);
    }
}
static void hbars_set(lv_obj_t *o, hbars_t *h, uint32_t bits, lv_color_t c) {
    if (bits != h->bits || !lv_color_eq(c, h->c)) { h->bits = bits; h->c = c; lv_obj_invalidate(o); }
}

// ---- actions ----
static void fleet_refresh(void);
static void drawer_open(const uint8_t pub[6]);
static void row_sel(krow_t *r);
static void drawer_fill(void);
static void row_cb(lv_event_t *e) {
    const krow_t *r = (const krow_t *)lv_event_get_user_data(e);
    if (!r || r->idx < 0) return;
    drawer_open(r->pub);
}
static void mine_cb(lv_event_t *e) {
    const krow_t *r = (const krow_t *)lv_event_get_user_data(e);
    if (!r || r->idx < 0) return;
    uint8_t pub[6]; memcpy(pub, r->pub, 6);
    bool was = mine_find(pub) >= 0, on = mine_toggle(pub);
    if (!was && !on) return;                                       // fleet full: mine_toggle already said so
    toast(on ? "Added to your fleet" : "Removed from your fleet");
    k_dirty = true; fleet_refresh(); drawer_fill();
}
static void trace_cb(lv_event_t *e) {
    const krow_t *r = (const krow_t *)lv_event_get_user_data(e);
    if (!r || r->idx < 0) return;
    uint8_t pub[6]; memcpy(pub, r->pub, 6);
    ui_trace_contact(pub);
}
static void filter_cb(lv_event_t *e) {
    int f = (int)(intptr_t)lv_event_get_user_data(e);
    if (f < 0 || f >= F_COUNT || f == k_filter) return;
    k_filter = f;
    for (int i = 0; i < F_COUNT; i++) {
        bool sel = i == f;
        lv_obj_set_style_bg_opa(k_fbtn[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(k_fbtn[i], sel ? C_ACC : C_LINE, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(k_fbtn[i], 0), sel ? C_ACC : C_DIM, 0);
    }
    k_dirty = true; fleet_refresh();
    lv_obj_scroll_to_y(k_list, 0, LV_ANIM_OFF);
}

// ---- rows ----
static void row_fill(krow_t *r, int idx) {
    const hx_contact_t *c = &k_buf[k_ord[idx]];
    r->idx = idx; memcpy(r->pub, c->pub, 6); r->type = c->type;
    snprintf(r->name_s, sizeof r->name_s, "%s", c->name[0] ? c->name : "(no name)");
    r->mine = mine_find(c->pub) >= 0;
    kage_t a = contact_age(c);
    int s = status_of(a.age);
    bool inf = infra(c->type);
    lv_color_t col; const char *word;
    switch (s) {
    case S_ONLINE: col = r->mine ? C_GOOD : C_ACC; word = "ONLINE"; break;
    case S_QUIET:  col = C_WARN; word = inf ? "QUIET" : "AWAY"; break;
    case S_DOWN:   col = (r->mine && inf) ? C_BAD : C_MUTE; word = inf ? "DOWN" : "AWAY"; break;
    default:       col = C_MUTE; word = "-"; break;
    }
    set_text_if(r->name, r->name_s);
    bool dup = dup_has(c->pub);
    // Fixed size (one line; the text's own width, capped): a content-sized label with only a max width shows nothing
    // but "..." in LVGL 9.3 inside a flex row, and the MINE / CODE tags should still sit right after a short name.
    static int32_t w_mine, w_dup;                                    // tag widths incl. the 8 px gap
    if (!w_mine) { w_mine = lv_text_get_width("MINE", 4, &hx_mono12, 0) + 10 + 8; w_dup = lv_text_get_width(LV_SYMBOL_WARNING " CODE", 8, &hx_mono12, 0) + 8; }
    int32_t nw = lv_text_get_width(r->name_s, strlen(r->name_s), &hx_f18, 0) + 2, cap = NAME_W - (r->mine ? w_mine : 0) - (dup ? w_dup : 0);
    if (nw > cap) nw = cap;
    if (lv_obj_get_style_width(r->name, 0) != nw) lv_obj_set_width(r->name, nw);
    show_if(r->tag, r->mine);
    show_if(r->dup, dup);
    char b[64], route[16];
    route_txt(route, sizeof route, c->path_len);
    snprintf(b, sizeof b, "%s \xC2\xB7 %02X%02X \xC2\xB7 %s", type_name(c->type), c->pub[0], c->pub[1], route);
    set_text_if(r->sub, b);
    if (k_st.gps_fix && pos_ok(c->lat, c->lon)) {
        double mi = miles(k_st.lat, k_st.lon, c->lat / 1e6, c->lon / 1e6);
        if (mi < 100) snprintf(b, sizeof b, "%.1f mi", mi); else if (mi < 100000) snprintf(b, sizeof b, "%.0f mi", mi); else snprintf(b, sizeof b, "-");
    } else snprintf(b, sizeof b, "-");
    set_text_if(r->dist, b);
    if (a.relayed_h) {                                               // only the hour is known
        snprintf(b, sizeof b, "relayed <%d h ago", a.rel_h);
    } else {
        int mi = mine_find(c->pub);
        bool rel = mi >= 0 && s_mine_relay[mi] > c->last_heard;
        char ag[16]; ago(ag, sizeof ag, k_st.clock, rel ? s_mine_relay[mi] : c->last_heard);
        if (a.age == UINT32_MAX) snprintf(b, sizeof b, k_st.clock_set ? "not heard" : "no clock yet");
        else snprintf(b, sizeof b, "%s %s ago", rel ? "relayed" : "heard", ag);
    }
    set_text_if(r->ago, b);
    set_text_if(r->st, word);
    text_color_if(r->st, col);
    bg_color_if(r->dot, col);
    set_text_if(r->cap, k_st.clock_set ? "heard \xC2\xB7 last 24 h" : "heard \xC2\xB7 needs the clock");
    hbars_set(r->hist, &r->hb, hx_heard_now(c, k_st.clock_set, k_st.clock), s == S_QUIET ? C_WARN : r->mine ? C_GOOD : C_ACC);
    row_sel(r);
    set_text_if(r->mlbl, r->mine ? LV_SYMBOL_OK " MINE" : "+ ADD");
    lv_color_t mc = r->mine ? C_ACC : C_DIM, bc2 = r->mine ? C_ACC : C_LINE;
    text_color_if(r->mlbl, mc);
    if (!lv_color_eq(lv_obj_get_style_border_color(r->mbtn, 0), bc2)) lv_obj_set_style_border_color(r->mbtn, bc2, 0);
}

// ---- node drawer: tap a row; details and actions for one contact, over the right of the list ----
// Centre the Map page on a point (defined in map.cpp; declared in map.h on the field-test branch).
extern "C" void map_focus(double lat, double lon);
enum { A_MAIN, A_TRACE, A_MAP, A_MINE, A_COUNT };
static lv_obj_t *d_box, *d_kind, *d_name, *d_key, *d_chip, *d_ago, *d_hist, *d_snr, *d_btn[A_COUNT], *d_bl[A_COUNT];
static hbars_t d_hb = {0, {}, 11, 7};
static bool d_open; static uint8_t d_pub[6]; static char d_name_s[HX_NAME_MAX];
static uint8_t d_type; static bool d_have, d_pos; static double d_lat, d_lon;
static const hx_pkt_t *d_pk; static int d_pn;       // packet history from the last tick (newest first)

static void row_sel(krow_t *r) {
    bool sel = d_open && r->idx >= 0 && !memcmp(r->pub, d_pub, 6);
    if (sel == r->sel) return;
    r->sel = sel;
    lv_obj_set_style_bg_opa(r->row, sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
}
static void rows_sel(void) { for (int i = 0; i < K_POOL; i++) row_sel(&k_rows[i]); }
// A button that may be unavailable: disabled look + the reason as its label
static void act_set(int i, bool on, const char *label) {
    set_text_if(d_bl[i], label);
    text_color_if(d_bl[i], !on ? C_DIM : i == A_MAIN ? C_ON_ACC : C_TEXT);   // the label doesn't share the button's state
    if (on == lv_obj_has_state(d_btn[i], LV_STATE_DISABLED)) { if (on) lv_obj_remove_state(d_btn[i], LV_STATE_DISABLED); else lv_obj_add_state(d_btn[i], LV_STATE_DISABLED); }
}
// Our last SNR from this node: the newest packet in the log whose last hop is its path code (so we heard IT, a relay,
// directly). Only when no other contact shares the code, else the packet might be the other node's.
static bool last_snr(const uint8_t pub[6], float *snr, float *rssi) {
    for (int i = 0; i < d_pn; i++) {
        const hx_pkt_t *p = &d_pk[i];
        int hs = p->hash_size;
        if (p->tx || !p->hops || hs < 1 || hs > 3 || (int)p->hops * hs > (int)p->path_len) continue;
        if (memcmp(p->path + (p->hops - 1) * hs, pub, hs) || ui_prefix_users(pub, hs) != 1) continue;
        *snr = p->snr; *rssi = p->rssi; return true;
    }
    return false;
}
static void drawer_fill(void) {
    if (!d_open) return;
    const hx_contact_t *c = NULL;
    for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, d_pub, 6)) { c = &s_oc[i]; break; }
    d_have = c != NULL;
    char b[96];
    if (!c) {                                                        // removed since the tap
        set_text_if(d_kind, "CONTACT"); set_text_if(d_name, d_name_s[0] ? d_name_s : "(unknown)");
        set_text_if(d_key, "Not in the contact list any more"); show_if(d_chip, false); set_text_if(d_ago, ""); set_text_if(d_snr, "");
        hbars_set(d_hist, &d_hb, 0, C_MUTE);
        for (int i = 0; i < A_COUNT; i++) act_set(i, false, i == A_MAIN ? "Contact removed" : i == A_TRACE ? "Trace route" : i == A_MAP ? "Show on map" : "Mark as mine");
        return;
    }
    d_type = c->type;
    snprintf(d_name_s, sizeof d_name_s, "%s", c->name[0] ? c->name : "(no name)");
    snprintf(b, sizeof b, "%s", type_name(c->type)); for (char *q = b; *q; q++) if (*q >= 'a' && *q <= 'z') *q -= 32;
    set_text_if(d_kind, b);
    set_text_if(d_name, d_name_s);
    d_pos = pos_ok(c->lat, c->lon); d_lat = c->lat / 1e6; d_lon = c->lon / 1e6;
    char route[16], dist[16] = "";
    route_txt(route, sizeof route, c->path_len);
    if (k_st.gps_fix && d_pos) {
        double mi = miles(k_st.lat, k_st.lon, d_lat, d_lon);
        if (mi < 100) snprintf(dist, sizeof dist, " \xC2\xB7 %.1f mi", mi); else if (mi < 100000) snprintf(dist, sizeof dist, " \xC2\xB7 %.0f mi", mi);
    }
    snprintf(b, sizeof b, "%02X%02X%02X%02X%02X%02X \xC2\xB7 %s%s", c->pub[0], c->pub[1], c->pub[2], c->pub[3], c->pub[4], c->pub[5], route, dist);
    set_text_if(d_key, b);
    bool mine = mine_find(c->pub) >= 0, inf = infra(c->type);
    kage_t a = contact_age(c);
    int s = status_of(a.age);
    lv_color_t col = s == S_ONLINE ? (mine ? C_GOOD : C_ACC) : s == S_QUIET ? C_WARN : (s == S_DOWN && mine && inf) ? C_BAD : C_MUTE;
    const char *word = s == S_ONLINE ? "ONLINE" : s == S_QUIET ? (inf ? "QUIET" : "AWAY") : s == S_DOWN ? (inf ? "DOWN" : "AWAY") : "UNKNOWN";
    show_if(d_chip, true); set_text_if(d_chip, word); text_color_if(d_chip, col);
    if (!lv_color_eq(lv_obj_get_style_border_color(d_chip, 0), col)) lv_obj_set_style_border_color(d_chip, col, 0);
    if (a.relayed_h) snprintf(b, sizeof b, "relayed <%d h ago", a.rel_h);
    else if (a.age == UINT32_MAX) snprintf(b, sizeof b, k_st.clock_set ? "not heard yet" : "no clock yet");
    else { char ag[16]; ago(ag, sizeof ag, k_st.clock, k_st.clock - a.age); snprintf(b, sizeof b, "heard %s ago", ag); }
    set_text_if(d_ago, b);
    hbars_set(d_hist, &d_hb, hx_heard_now(c, k_st.clock_set, k_st.clock), s == S_QUIET ? C_WARN : mine ? C_GOOD : C_ACC);
    float snr = 0, rssi = 0;
    if (inf && last_snr(c->pub, &snr, &rssi)) {
        if (isnan(rssi)) snprintf(b, sizeof b, "last SNR %+.1f dB", snr);
        else snprintf(b, sizeof b, "last SNR %+.1f dB \xC2\xB7 RSSI %.0f", snr, rssi);
        text_color_if(d_snr, snr_color(snr));
    } else {
        snprintf(b, sizeof b, inf ? (dup_has(c->pub) ? "last SNR: path code shared, can't tell" : "last SNR: not heard relaying lately")
                                  : "last SNR: only for repeaters and rooms");
        text_color_if(d_snr, C_MUTE);
    }
    set_text_if(d_snr, b);
    // actions
    if (c->type == 2) act_set(A_MAIN, true, LV_SYMBOL_DOWNLOAD "  Repeater stats");
    else if (c->type == 1) act_set(A_MAIN, true, LV_SYMBOL_ENVELOPE "  Message");
    else act_set(A_MAIN, false, c->type == 3 ? "No stats for rooms" : "No messages to sensors");
    act_set(A_TRACE, true, LV_SYMBOL_SHUFFLE "  Trace route");
    act_set(A_MAP, d_pos, d_pos ? LV_SYMBOL_GPS "  Show on map" : "No position known");
    act_set(A_MINE, true, mine ? LV_SYMBOL_CLOSE "  Not mine" : LV_SYMBOL_OK "  Mark as mine");
}
static void drawer_close_cb(lv_event_t *) { d_open = false; show_if(d_box, false); rows_sel(); }
static void drawer_open(const uint8_t pub[6]) {
    memcpy(d_pub, pub, 6); d_open = true; d_name_s[0] = 0;
    drawer_fill();
    show_if(d_box, true);
    rows_sel();
}
static void act_cb(lv_event_t *e) {
    int a = (int)(intptr_t)lv_event_get_user_data(e);
    if (!d_open || !d_have) return;
    uint8_t pub[6]; memcpy(pub, d_pub, 6);
    switch (a) {
    case A_MAIN:
        if (d_type == 2) ui_repstat_open(pub, d_name_s);                                        // [R] repeater stats
        else if (d_type == 1) ui_open_dm(pub, d_name_s);
        break;
    case A_TRACE: ui_trace_contact(pub); break;
    case A_MAP:
        if (!d_pos) { toast("This node hasn't shared a position."); break; }
        map_focus(d_lat, d_lon);
        show_page(P_MAP);
        break;
    case A_MINE: {
        bool was = mine_find(pub) >= 0, on = mine_toggle(pub);
        if (!was && !on) break;                                     // fleet full: mine_toggle already said so
        toast(on ? "Added to your fleet" : "Removed from your fleet");
        k_dirty = true; fleet_refresh(); drawer_fill();
        break;
    }
    }
}
static void drawer_build(lv_obj_t *pg) {
    d_box = box(pg, CONTENT_W - 12 - DR_W, 106, DR_W, CONTENT_H - 118, C_CARD);
    lv_obj_set_style_bg_opa(d_box, LV_OPA_COVER, 0);                 // over the list: opaque
    lv_obj_set_style_border_color(d_box, C_ACC, 0); lv_obj_set_style_border_opa(d_box, LV_OPA_60, 0);
    lv_obj_set_style_pad_all(d_box, 14, 0);
    const int W = DR_W - 28 - 2;
    d_kind = hud_label(d_box, 0, 0, "REPEATER");
    lv_obj_t *x = button(d_box, W - 34, -10, 40, 40, LV_SYMBOL_CLOSE, drawer_close_cb, NULL, false);
    lv_obj_set_ext_click_area(x, 6);                                 // 52 px touch area; ends above the name's letters
    d_name = text(d_box, &hx_ox24, C_TEXT, 0, 28, "");
    one_line(d_name, W); lv_obj_remove_flag(d_name, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_top(d_name, 2, 0); lv_obj_set_height(d_name, lv_font_get_line_height(&hx_ox24) + 2);   // accents on capitals
    d_key = text(d_box, &hx_mono12, C_DIM, 0, 58, "");
    one_line(d_key, W);
    d_chip = text(d_box, &hx_mono12, C_ACC, 0, 80, "");
    lv_obj_set_style_border_width(d_chip, 1, 0); lv_obj_set_style_border_color(d_chip, C_ACC, 0); lv_obj_set_style_radius(d_chip, 3, 0);
    lv_obj_set_style_pad_hor(d_chip, 6, 0); lv_obj_set_style_pad_ver(d_chip, 2, 0);
    d_ago = text(d_box, &hx_mono12, C_DIM, 90, 82, "");
    one_line(d_ago, W - 90);
    hud_label(d_box, 0, 112, "HEARD \xC2\xB7 LAST 24 H");
    d_hist = lv_obj_create(d_box);
    lv_obj_set_pos(d_hist, 0, 136); lv_obj_set_size(d_hist, 24 * 11, 24);
    lv_obj_set_style_bg_opa(d_hist, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(d_hist, 0, 0); lv_obj_set_style_pad_all(d_hist, 0, 0);
    no_click(d_hist);
    lv_obj_add_event_cb(d_hist, hist_draw, LV_EVENT_DRAW_MAIN, &d_hb);
    d_snr = text(d_box, &hx_mono12, C_MUTE, 0, 168, "");
    one_line(d_snr, W);
    for (int i = 0; i < A_COUNT; i++) {
        d_btn[i] = button(d_box, 0, 196 + i * 54, W, 46, "", act_cb, (void *)(intptr_t)i, i == A_MAIN);
        d_bl[i] = lv_obj_get_child(d_btn[i], 0);
        lv_obj_set_style_bg_color(d_btn[i], C_LINE, LV_STATE_DISABLED); lv_obj_set_style_bg_opa(d_btn[i], LV_OPA_COVER, LV_STATE_DISABLED);
        lv_obj_set_style_border_color(d_btn[i], C_LINE, LV_STATE_DISABLED);
    }
    lv_obj_add_flag(d_box, LV_OBJ_FLAG_HIDDEN);
}
// Region page (and anything else): open this contact in the drawer
void ui_fleet_open_node(const uint8_t pub6[6]) {
    if (!pub6) return;
    show_page(P_CONTACTS);
    if (d_box) drawer_open(pub6);
}

// Move the pool onto the visible rows; refill only slots whose row changed (or all, when the data changed)
static void vl_update(bool force) {
    int32_t sy = lv_obj_get_scroll_y(k_list);
    int first = (int)(sy / K_ROW_H) - 1; if (first < 0) first = 0;
    if (force) lv_obj_invalidate(k_list);     // a refill touches ~100 widgets: one area instead of a full-screen redraw
    for (int idx = first; idx < first + K_POOL; idx++) {
        krow_t *r = &k_rows[idx % K_POOL];
        if (idx >= k_vn) { if (r->idx != -1) { r->idx = -1; lv_obj_add_flag(r->row, LV_OBJ_FLAG_HIDDEN); } continue; }
        if (force || r->idx != idx) {
            row_fill(r, idx);
            lv_obj_set_y(r->row, idx * K_ROW_H);
            show_if(r->row, true);
        }
    }
}
static void scroll_cb(lv_event_t *) { vl_update(false); }

// Snapshot (from the once-a-second ops copy), filter, count, then refill the visible rows in place
static void fleet_refresh(void) {
    hx_get_status(&k_st);
    k_n = s_oc_n < HX_CONTACTS_MAX ? s_oc_n : HX_CONTACTS_MAX;
    memcpy(k_buf, s_oc, (size_t)k_n * sizeof(hx_contact_t));
    static uint32_t dup_v = (uint32_t)-1; static int dup_n = -1;       // collisions: once per contacts version
    uint32_t cv = hx_contacts_version();
    if (cv != dup_v || k_n != dup_n) {
        dup_v = cv; dup_n = k_n; dup_scan();
        char d[96];
        if (k_dup_nodes) {
            snprintf(d, sizeof d, LV_SYMBOL_WARNING " %d nodes share a path code (routes can get mixed up)", k_dup_nodes);
            set_text_if(k_dupnote, d); lv_obj_remove_flag(k_dupnote, LV_OBJ_FLAG_HIDDEN);
        } else lv_obj_add_flag(k_dupnote, LV_OBJ_FLAG_HIDDEN);
    }
    int cnt[5] = {0};                                                // mine, online, quiet, down, heard in 24 h
    k_vn = 0;
    for (int pass = 0; pass < 2; pass++)                              // your own devices first, then newest first
        for (int i = 0; i < k_n; i++) {
            const hx_contact_t *c = &k_buf[i];
            bool mine = mine_find(c->pub) >= 0;
            if ((pass == 0) != mine || !passes(c)) continue;
            k_ord[k_vn++] = (uint16_t)i;
            kage_t a = contact_age(c);
            int s = status_of(a.age);
            if (mine) cnt[0]++;
            if (s == S_ONLINE) cnt[1]++;                             // quiet/down: only nodes that should always be on
            else if (s == S_QUIET && infra(c->type)) cnt[2]++; else if (s == S_DOWN && infra(c->type)) cnt[3]++;
            if (a.age <= 86400) cnt[4]++;
        }
    char b[12];
    for (int i = 0; i < 5; i++) { snprintf(b, sizeof b, "%d", cnt[i]); set_text_if(k_num[i], b); }
    int32_t h = k_vn * K_ROW_H; if (h < 1) h = 1;
    bool hchg = lv_obj_get_height(k_spacer) != h;
    if (hchg) lv_obj_set_height(k_spacer, h);
    show_if(k_empty, !k_vn);
    set_text_if(k_empty, k_n ? "Nothing here with this filter." : "No contacts yet. They appear as nodes advertise; tap Advert on the Radio page to say hello.");
    vl_update(true);                                                 // hides rows past the new end first...
    if (hchg) { lv_obj_update_layout(k_list); lv_obj_readjust_scroll(k_list, LV_ANIM_OFF); }   // ...so a shorter list scrolls back into range
    k_dirty = false;
}

void build_contacts(lv_obj_t *pg) {
    // summary bar: counts + filter chips
    lv_obj_t *sb = panel(pg, 12, 12, CONTENT_W - 24, 84);
    lv_obj_set_style_pad_ver(sb, 8, 0); lv_obj_set_style_pad_hor(sb, 16, 0);
    static const char *LBL[5] = {"MINE", "ONLINE", "QUIET", "DOWN", "HEARD"};   // HEARD = heard in the last 24 h
    lv_color_t ncol[5] = {C_ACC, C_GOOD, C_WARN, C_BAD, C_ACC};
    for (int i = 0; i < 5; i++) {
        static const int X[5] = {0, 80, 180, 266, 352};
        int x = X[i];
        hud_label(sb, x, 0, LBL[i]);
        k_num[i] = text(sb, &hx_ox24, ncol[i], x, 22, "0");
    }
    int fx = CONTENT_W - 24 - 2 - 32;                                // panel interior width
    for (int i = F_COUNT - 1; i >= 0; i--) {                         // right-aligned chips
        fx -= F_W[i];
        lv_obj_t *b = lv_button_create(sb);
        lv_obj_set_pos(b, fx, 0); lv_obj_set_size(b, F_W[i], 44);
        lv_obj_set_style_radius(b, 6, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_mix(C_ACC, C_CARD, 50), 0); lv_obj_set_style_bg_opa(b, i == k_filter ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_border_color(b, i == k_filter ? C_ACC : C_LINE, 0);
        lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, F_NAME[i]); lv_obj_center(l);
        lv_obj_set_style_text_font(l, &hx_f16, 0); lv_obj_set_style_text_color(l, i == k_filter ? C_ACC : C_DIM, 0);
        lv_obj_add_event_cb(b, filter_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        k_fbtn[i] = b;
        fx -= 8;
    }

    k_dupnote = text(sb, &hx_f14, C_WARN, 0, 48, "");                  // path-code collisions, under the chips
    lv_obj_align(k_dupnote, LV_ALIGN_TOP_RIGHT, 0, 48); lv_obj_add_flag(k_dupnote, LV_OBJ_FLAG_HIDDEN);

    // the list: an opaque card that scrolls; rows come from the pool
    lv_obj_t *card = panel(pg, 12, 106, CONTENT_W - 24, CONTENT_H - 118);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0); lv_obj_set_style_pad_all(card, 4, 0);
    k_list = lv_obj_create(card);
    lv_obj_set_size(k_list, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(k_list, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(k_list, 0, 0); lv_obj_set_style_pad_all(k_list, 0, 0);
    lv_obj_set_style_radius(k_list, 0, 0);
    lv_obj_set_scroll_dir(k_list, LV_DIR_VER);
    lv_obj_add_event_cb(k_list, scroll_cb, LV_EVENT_SCROLL, NULL);
    k_spacer = lv_obj_create(k_list);
    lv_obj_set_pos(k_spacer, 0, 0); lv_obj_set_size(k_spacer, 1, 1);
    lv_obj_set_style_bg_opa(k_spacer, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(k_spacer, 0, 0);
    no_click(k_spacer);
    k_empty = text(k_list, &hx_f16, C_DIM, 16, 16, "");
    lv_obj_set_width(k_empty, CONTENT_W - 80); lv_label_set_long_mode(k_empty, LV_LABEL_LONG_MODE_WRAP);
    const int RW = CONTENT_W - 24 - 2 - 8 - 10;                      // card border + padding + scrollbar room
    for (int i = 0; i < K_POOL; i++) {
        krow_t *r = &k_rows[i];
        r->idx = -1;
        lv_obj_t *o = r->row = lv_obj_create(k_list);
        lv_obj_set_pos(o, 0, 0); lv_obj_set_size(o, RW, K_ROW_H);
        lv_obj_set_style_bg_color(o, lv_color_mix(C_ACC, C_CARD, 40), 0); lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(o, C_LINE, 0);
        lv_obj_set_style_radius(o, 0, 0); lv_obj_set_style_pad_all(o, 0, 0);
        lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE); lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(o, row_cb, LV_EVENT_CLICKED, r);
        r->dot = lv_obj_create(o);
        lv_obj_set_pos(r->dot, 12, 21); lv_obj_set_size(r->dot, 10, 10); lv_obj_set_style_radius(r->dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(r->dot, 0, 0); lv_obj_set_style_bg_opa(r->dot, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(r->dot, C_MUTE, 0);
        no_click(r->dot);
        lv_obj_t *nr = lv_obj_create(o);                               // name + MINE tag side by side
        lv_obj_set_pos(nr, 32, 5); lv_obj_set_size(nr, NAME_W + 4, 24);
        lv_obj_remove_flag(nr, LV_OBJ_FLAG_SCROLLABLE);                 // no stray scrollbar when a name fills it
        lv_obj_set_style_bg_opa(nr, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(nr, 0, 0); lv_obj_set_style_pad_all(nr, 0, 0);
        lv_obj_set_style_pad_column(nr, 8, 0);
        lv_obj_set_flex_flow(nr, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(nr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        no_click(nr);
        r->name = lv_label_create(nr);
        lv_obj_set_style_text_font(r->name, &hx_f18, 0); lv_obj_set_style_text_color(r->name, C_TEXT, 0);
        lv_obj_set_size(r->name, NAME_W, lv_font_get_line_height(&hx_f18));   // one line: DOTS needs a fixed height too
        lv_label_set_long_mode(r->name, LV_LABEL_LONG_MODE_DOTS); lv_label_set_text(r->name, "");
        lv_obj_remove_flag(r->name, LV_OBJ_FLAG_SCROLLABLE);           // a cut name is "taller" than one line: no scrollbar stub
        r->tag = lv_label_create(nr);
        lv_obj_set_style_text_font(r->tag, &hx_mono12, 0); lv_obj_set_style_text_color(r->tag, C_ACC, 0);
        lv_obj_set_style_border_width(r->tag, 1, 0); lv_obj_set_style_border_color(r->tag, C_ACC, 0); lv_obj_set_style_radius(r->tag, 3, 0);
        lv_obj_set_style_pad_hor(r->tag, 4, 0); lv_obj_set_style_pad_ver(r->tag, 1, 0);
        lv_label_set_text(r->tag, "MINE");
        r->dup = text(nr, &hx_mono12, C_WARN, 0, 0, LV_SYMBOL_WARNING " CODE");   // shares its path code with another node
        lv_obj_add_flag(r->dup, LV_OBJ_FLAG_HIDDEN);
        r->sub = text(o, &hx_mono12, C_MUTE, 32, 31, "");
        one_line(r->sub, 236);
        r->hist = lv_obj_create(o);
        lv_obj_set_pos(r->hist, 280, 9); lv_obj_set_size(r->hist, K_HIST_W, 18);
        lv_obj_set_style_bg_opa(r->hist, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(r->hist, 0, 0); lv_obj_set_style_pad_all(r->hist, 0, 0);
        no_click(r->hist);
        r->hb.step = 8; r->hb.bar = 5;
        lv_obj_add_event_cb(r->hist, hist_draw, LV_EVENT_DRAW_MAIN, &r->hb);
        r->cap = text(o, &hx_mono12, C_FAINT, 280, 31, "");
        r->dist = text(o, &hx_mono14, C_TEXT, 482, 16, "");
        r->ago = text(o, &hx_mono12, C_DIM, 552, 18, "");
        one_line(r->ago, 124);
        r->st = text(o, &hx_ox14, C_MUTE, 680, 17, "");
        lv_obj_set_style_text_letter_space(r->st, 1, 0);
        lv_obj_t *tb = button(o, 0, 0, 64, 40, "TRACE", trace_cb, r, false);     // trace route to this node
        lv_obj_align(tb, LV_ALIGN_RIGHT_MID, -72, 0); lv_obj_set_ext_click_area(tb, 4);
        lv_obj_set_style_text_font(lv_obj_get_child(tb, 0), &hx_ox14, 0); lv_obj_set_style_text_color(lv_obj_get_child(tb, 0), C_DIM, 0);
        r->mbtn = lv_button_create(o);
        lv_obj_set_size(r->mbtn, 64, 40); lv_obj_align(r->mbtn, LV_ALIGN_RIGHT_MID, -4, 0);
        lv_obj_set_style_bg_color(r->mbtn, C_BG, 0); lv_obj_set_style_bg_opa(r->mbtn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(r->mbtn, 1, 0); lv_obj_set_style_radius(r->mbtn, 6, 0); lv_obj_set_style_shadow_width(r->mbtn, 0, 0);
        lv_obj_set_ext_click_area(r->mbtn, 4);                       // 48 px touch height
        r->mlbl = lv_label_create(r->mbtn); lv_obj_center(r->mlbl);
        lv_obj_set_style_text_font(r->mlbl, &hx_ox14, 0); lv_label_set_text(r->mlbl, "");
        lv_obj_add_event_cb(r->mbtn, mine_cb, LV_EVENT_CLICKED, r);
    }
    drawer_build(pg);
}

void contacts_tick(const ui_ctx_t *c) {
    static uint32_t v = (uint32_t)-1; static uint64_t t = 0;
    if (s_page != P_CONTACTS) return;
    if (!c->page_new && !c->second) return;
    d_pk = c->pk; d_pn = c->pn;                                      // for the drawer's last SNR (ui.cpp's buffer)
    if (d_open) { k_st = c->st; drawer_fill(); }                     // ages, status, last SNR: once a second
    // new contact data: at most every 5 s; ages and the heard strips: every 30 s
    bool due = k_dirty || c->page_new || (c->contacts_v != v && c->now_ms - t >= 5000) || c->now_ms - t >= 30000;
    if (!due) return;
    // never re-sort under a finger: a row (or its TRACE / ADD button) that is being pressed must still be the same
    // contact when the finger lifts, and a list that is scrolling or still gliding must not jump
    lv_indev_t *in = lv_indev_get_next(NULL);
    if (!c->page_new && !k_dirty && in && (lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED || lv_indev_get_scroll_obj(in) == k_list)) return;
    v = c->contacts_v; t = c->now_ms;
    fleet_refresh();
}
