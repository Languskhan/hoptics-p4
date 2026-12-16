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

enum { F_ALL, F_RPT, F_ROOM, F_CHAT, F_MINE, F_COUNT };
static const char *F_NAME[F_COUNT] = {"All", "Repeaters", "Rooms", "Chat", "Mine"};
static const int F_W[F_COUNT] = {58, 110, 80, 68, 68};

typedef struct {
    lv_obj_t *row, *dot, *name, *tag, *dup, *sub, *hist, *cap, *dist, *ago, *st, *mbtn, *mlbl;
    int idx;                                       // list position shown in this slot, -1 = none
    uint8_t pub[6], type; bool mine;               // what the row shows (taps act on this, never on a stale index)
    char name_s[HX_NAME_MAX];
    uint32_t bits; lv_color_t bar_c;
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
static bool dup_has(const uint8_t pub[6]) {
    uint16_t c = (uint16_t)(pub[0] << 8 | pub[1]);
    return bsearch(&c, k_dupc, k_dupn, sizeof c, u16cmp) != NULL;
}
// Trace route (Builder B provides the real one; this stands in until the merge)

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
    const krow_t *r = (const krow_t *)lv_event_get_user_data(e);
    lv_area_t a; lv_obj_get_coords(o, &a);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_draw_rect_dsc_t on, off; lv_draw_rect_dsc_init(&on); lv_draw_rect_dsc_init(&off);
    on.bg_color = r->bar_c; on.bg_opa = LV_OPA_COVER; on.radius = 1;
    off.bg_color = C_LINE; off.bg_opa = LV_OPA_COVER; off.radius = 0;
    for (int i = 0; i < 24; i++) {                                  // oldest hour on the left, this hour on the right
        bool heard = r->bits & (1u << (23 - i));
        lv_area_t b = { a.x1 + i * 8, heard ? a.y1 : a.y2 - 1, a.x1 + i * 8 + 4, a.y2 };
        lv_draw_rect(layer, heard ? &on : &off, &b);
    }
}

// ---- actions ----
static void fleet_refresh(void);
static void row_cb(lv_event_t *e) {
    const krow_t *r = (const krow_t *)lv_event_get_user_data(e);
    if (!r || r->idx < 0) return;
    if (r->type != 1) { toast("Messages go to chat nodes. Repeater login comes in a later build."); return; }
    ui_open_dm(r->pub, r->name_s);
}
static void mine_cb(lv_event_t *e) {
    const krow_t *r = (const krow_t *)lv_event_get_user_data(e);
    if (!r || r->idx < 0) return;
    uint8_t pub[6]; memcpy(pub, r->pub, 6);
    bool was = mine_find(pub) >= 0, on = mine_toggle(pub);
    if (!was && !on) return;                                       // fleet full: mine_toggle already said so
    toast(on ? "Added to your fleet" : "Removed from your fleet");
    k_dirty = true; fleet_refresh();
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
    show_if(r->tag, r->mine);
    show_if(r->dup, dup_has(c->pub));
    char b[64], route[16];
    if (c->path_len == 0xFF) snprintf(route, sizeof route, "flood");
    else snprintf(route, sizeof route, "%u hop%s", c->path_len & 63, (c->path_len & 63) == 1 ? "" : "s");
    snprintf(b, sizeof b, "%s \xC2\xB7 %02X%02X \xC2\xB7 %s", type_name(c->type), c->pub[0], c->pub[1], route);
    set_text_if(r->sub, b);
    if (k_st.gps_fix && (c->lat || c->lon)) {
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
    if (!lv_color_eq(lv_obj_get_style_text_color(r->st, 0), col)) lv_obj_set_style_text_color(r->st, col, 0);
    if (!lv_color_eq(lv_obj_get_style_bg_color(r->dot, 0), col)) lv_obj_set_style_bg_color(r->dot, col, 0);
    set_text_if(r->cap, k_st.clock_set ? "heard \xC2\xB7 last 24 h" : "heard \xC2\xB7 needs the clock");
    uint32_t bits = hx_heard_now(c, k_st.clock_set, k_st.clock);
    lv_color_t bc = s == S_QUIET ? C_WARN : r->mine ? C_GOOD : C_ACC;
    if (bits != r->bits || !lv_color_eq(bc, r->bar_c)) { r->bits = bits; r->bar_c = bc; lv_obj_invalidate(r->hist); }
    set_text_if(r->mlbl, r->mine ? LV_SYMBOL_OK " MINE" : "+ ADD");
    lv_color_t mc = r->mine ? C_ACC : C_DIM, bc2 = r->mine ? C_ACC : C_LINE;
    if (!lv_color_eq(lv_obj_get_style_text_color(r->mlbl, 0), mc)) lv_obj_set_style_text_color(r->mlbl, mc, 0);
    if (!lv_color_eq(lv_obj_get_style_border_color(r->mbtn, 0), bc2)) lv_obj_set_style_border_color(r->mbtn, bc2, 0);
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
            set_text_if(k_dupnote, d); lv_obj_clear_flag(k_dupnote, LV_OBJ_FLAG_HIDDEN);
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
    lv_obj_set_width(k_empty, CONTENT_W - 80); lv_label_set_long_mode(k_empty, LV_LABEL_LONG_WRAP);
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
        lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE); lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(o, row_cb, LV_EVENT_CLICKED, r);
        r->dot = lv_obj_create(o);
        lv_obj_set_pos(r->dot, 12, 21); lv_obj_set_size(r->dot, 10, 10); lv_obj_set_style_radius(r->dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(r->dot, 0, 0); lv_obj_set_style_bg_opa(r->dot, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(r->dot, C_MUTE, 0);
        no_click(r->dot);
        lv_obj_t *nr = lv_obj_create(o);                               // name + MINE tag side by side
        lv_obj_set_pos(nr, 32, 5); lv_obj_set_size(nr, 240, 24);
        lv_obj_set_style_bg_opa(nr, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(nr, 0, 0); lv_obj_set_style_pad_all(nr, 0, 0);
        lv_obj_set_style_pad_column(nr, 8, 0);
        lv_obj_set_flex_flow(nr, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(nr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        no_click(nr);
        r->name = lv_label_create(nr);
        lv_obj_set_style_text_font(r->name, &hx_f18, 0); lv_obj_set_style_text_color(r->name, C_TEXT, 0);
        lv_obj_set_style_max_width(r->name, 150, 0); lv_label_set_long_mode(r->name, LV_LABEL_LONG_DOT); lv_label_set_text(r->name, "");
        r->tag = lv_label_create(nr);
        lv_obj_set_style_text_font(r->tag, &hx_mono12, 0); lv_obj_set_style_text_color(r->tag, C_ACC, 0);
        lv_obj_set_style_border_width(r->tag, 1, 0); lv_obj_set_style_border_color(r->tag, C_ACC, 0); lv_obj_set_style_radius(r->tag, 3, 0);
        lv_obj_set_style_pad_hor(r->tag, 4, 0); lv_obj_set_style_pad_ver(r->tag, 1, 0);
        lv_label_set_text(r->tag, "MINE");
        r->dup = text(nr, &hx_mono12, C_WARN, 0, 0, LV_SYMBOL_WARNING " CODE");   // shares its path code with another node
        lv_obj_add_flag(r->dup, LV_OBJ_FLAG_HIDDEN);
        r->sub = text(o, &hx_mono12, C_MUTE, 32, 31, "");
        lv_obj_set_width(r->sub, 236); lv_label_set_long_mode(r->sub, LV_LABEL_LONG_DOT);
        r->hist = lv_obj_create(o);
        lv_obj_set_pos(r->hist, 280, 9); lv_obj_set_size(r->hist, K_HIST_W, 18);
        lv_obj_set_style_bg_opa(r->hist, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(r->hist, 0, 0); lv_obj_set_style_pad_all(r->hist, 0, 0);
        no_click(r->hist);
        lv_obj_add_event_cb(r->hist, hist_draw, LV_EVENT_DRAW_MAIN, r);
        r->cap = text(o, &hx_mono12, C_FAINT, 280, 31, "");
        r->dist = text(o, &hx_mono14, C_TEXT, 482, 16, "");
        r->ago = text(o, &hx_mono12, C_DIM, 552, 18, "");
        lv_obj_set_width(r->ago, 124); lv_label_set_long_mode(r->ago, LV_LABEL_LONG_DOT);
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
}

void contacts_tick(const ui_ctx_t *c) {
    static uint32_t v = (uint32_t)-1; static uint64_t t = 0;
    if (s_page != P_CONTACTS) return;
    if (!c->page_new && !c->second) return;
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
