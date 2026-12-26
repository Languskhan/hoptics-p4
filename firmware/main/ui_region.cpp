// Region page: what every observer in our region hears, from CoreScope (region.cpp fetches; this file only reads
// snapshots). Summary tiles, a ranked repeater list (busiest / best signal) with a detail card, packets per hour
// over 24 h, the observer list, and the feed's source (base URL + region code). All on the LVGL task.
#include "ui_int.h"
#include "net.h"
#include "region.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

// ---- layout (content area 928 x 548) ----
#define T_W 172
#define T_H 104
#define L_X 10
#define L_Y 124
#define L_W 600
#define L_H 414
#define S_X 620
#define S_W 298
#define ROW_H 44
#define ROW_P 46
#define ROW_W 562

typedef struct { lv_obj_t *row, *rank, *name, *sub, *today, *dot, *snr, *ago; } rrow_t;
typedef struct { lv_obj_t *row, *dot, *name, *nf, *rx; } orow_t;

static rg_snap_t *g_s;                    // the UI's copy of the newest snapshot (PSRAM)
static bool g_have;
static uint32_t g_ver = UINT32_MAX;
static int g_sort;                        // 0 = busiest, 1 = best signal
static uint8_t g_ord[RG_NODES_MAX]; static int g_on;
static bool g_dirty = true;

static lv_obj_t *g_kv[5], *g_ku[5], *g_ks[5], *g_ks2[5], *g_tile[5], *g_spark; static lv_chart_series_t *g_spark_s;
static lv_obj_t *g_ltitle, *g_chip[2], *g_list, *g_hdr, *g_empty, *g_empty_btn, *g_empty_lbl;
static rrow_t g_rows[RG_NODES_MAX];
static lv_obj_t *g_dot, *g_stat, *g_bars, *g_peak, *g_snr, *g_srcl, *g_ref, *g_ref_l; static lv_chart_series_t *g_bars_s;
// overlays
static lv_obj_t *g_ov, *g_card, *g_title, *g_sub, *g_node, *g_obs, *g_cap[8], *g_val[8], *g_note, *g_fleet, *g_trace, *g_notin;
static orow_t g_orows[RG_OBS_MAX];
static rg_node_t g_cur;                   // node shown in the detail card (a copy: the snapshot may change under it)
static lv_obj_t *g_cfg, *g_cfg_url, *g_cfg_code, *g_cfg_err, *g_cfg_hint, *g_pk;

// ---------------- helpers ----------------
static lv_obj_t *plain(lv_obj_t *p, int x, int y, int w, int h) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0); lv_obj_set_style_radius(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static void pressable(lv_obj_t *o) {                    // tap feedback on cards and rows
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(o, lv_color_mix(C_ACC, C_CARD, 45), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
}
static void fmt_count(char *o, size_t n, uint32_t v) {
    if (v >= 100000) snprintf(o, n, "%luk", (unsigned long)(v / 1000));
    else if (v >= 10000) snprintf(o, n, "%lu.%luk", (unsigned long)(v / 1000), (unsigned long)(v % 1000 / 100));
    else if (v >= 1000) snprintf(o, n, "%lu,%03lu", (unsigned long)(v / 1000), (unsigned long)(v % 1000));
    else snprintf(o, n, "%lu", (unsigned long)v);
}
static void btn_text(lv_obj_t *b, const char *t) { set_text_if(lv_obj_get_child(b, 0), t); }
static void btn_enable(lv_obj_t *b, bool on) {
    if (on == !lv_obj_has_state(b, LV_STATE_DISABLED)) return;
    if (on) lv_obj_remove_state(b, LV_STATE_DISABLED); else lv_obj_add_state(b, LV_STATE_DISABLED);
    text_color_if(lv_obj_get_child(b, 0), on ? C_ON_ACC : C_MUTE);
}
static uint32_t up_s(void) { return (uint32_t)(esp_timer_get_time() / 1000000); }
static uint32_t data_age(const rg_status_t *st) { return st->updated_up_s ? up_s() - st->updated_up_s : UINT32_MAX; }
// "now" for last-heard ages: our clock, or the newest time in the data moved on by how long ago we fetched it
static uint32_t ref_now(const hx_status_t *hs, const rg_status_t *st) {
    if (hs->clock_set) return hs->clock;
    int64_t m = 0;
    for (int i = 0; g_have && i < g_s->n; i++) if (g_s->nodes[i].last_heard > m) m = g_s->nodes[i].last_heard;
    uint32_t a = data_age(st);
    return m ? (uint32_t)m + (a == UINT32_MAX ? 0 : a) : 0;
}
static const hx_contact_t *contact_of(const uint8_t *pub) {
    for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, pub, 6)) return &s_oc[i];
    return NULL;
}
static const char *role_name(uint8_t r) { return r == RG_ROLE_ROOM ? "Room" : r == RG_ROLE_REPEATER ? "Repeater" : r == RG_ROLE_CHAT ? "Companion" : r == RG_ROLE_SENSOR ? "Sensor" : "Node"; }

// ---------------- order + list ----------------
// For region SMF the list keeps to the SMF area (Chico to Galt, valley to foothills): far repeaters that SMF observers
// happen to hear (the Bay Area, Reno) are left out. Nodes with no position stay. Other region codes are not filtered.
static bool in_list(const rg_node_t *n) {
    if (!n->pos_ok || strcmp(g_s->code, "SMF")) return true;
    return n->lat > 38.20f && n->lat < 39.85f && n->lon > -122.15f && n->lon < -120.55f;
}
static int g_far;                                                     // left out by in_list (shown in the status)
static void order(void) {
    g_on = 0; g_far = 0;
    for (int i = 0; g_have && i < g_s->n; i++) { if (in_list(&g_s->nodes[i])) g_ord[g_on++] = (uint8_t)i; else g_far++; }   // busiest first already
    if (g_sort == 1)                                                  // best signal: with an SNR, highest first
        for (int i = 1; i < g_on; i++) {
            uint8_t t = g_ord[i]; int j = i; const rg_node_t *a = &g_s->nodes[t];
            while (j > 0) {
                const rg_node_t *b = &g_s->nodes[g_ord[j - 1]];
                bool before = a->snr_ok && (!b->snr_ok || a->snr > b->snr);
                if (!before) break;
                g_ord[j] = g_ord[j - 1]; j--;
            }
            g_ord[j] = t;
        }
}
static void list_fill(const hx_status_t *hs, const rg_status_t *st) {
    uint32_t now = ref_now(hs, st);
    for (int i = 0; i < RG_NODES_MAX; i++) {
        rrow_t *r = &g_rows[i];
        if (i >= g_on) { show_if(r->row, false); continue; }
        const rg_node_t *n = &g_s->nodes[g_ord[i]];
        char b[64];
        snprintf(b, sizeof b, "%d", i + 1); set_text_if(r->rank, b);
        set_text_if(r->name, n->name);
        bool ct = contact_of(n->pub) != NULL;
        snprintf(b, sizeof b, "%s \xC2\xB7 %u obs%s", role_name(n->role), n->observers, ct ? " \xC2\xB7 in contacts" : "");
        set_text_if(r->sub, b); text_color_if(r->sub, ct ? C_ACC : C_MUTE);
        fmt_count(b, sizeof b, n->today); set_text_if(r->today, b);
        if (n->snr_ok) { snprintf(b, sizeof b, "%+.1f", (double)n->snr); bg_color_if(r->dot, snr_color(n->snr)); text_color_if(r->snr, snr_color(n->snr)); }
        else { snprintf(b, sizeof b, "-"); bg_color_if(r->dot, C_FAINT); text_color_if(r->snr, C_MUTE); }
        set_text_if(r->snr, b);
        ago(b, sizeof b, now, (uint32_t)n->last_heard); set_text_if(r->ago, b);
        show_if(r->row, true);
    }
}

// ---------------- detail card ----------------
static void ov_close(lv_event_t *) { lv_obj_add_flag(g_ov, LV_OBJ_FLAG_HIDDEN); }
static void ov_bg_cb(lv_event_t *e) { if (lv_event_get_target(e) == g_ov) ov_close(e); }
static void detail_fill(void) {
    const rg_node_t *n = &g_cur;
    hx_status_t hs; hx_get_status(&hs); rg_status_t st; region_get_status(&st);
    char b[96];
    set_text_if(g_title, n->name);
    snprintf(b, sizeof b, "%s \xC2\xB7 key %02X%02X%02X%02X%02X%02X \xC2\xB7 heard by %s observers", role_name(n->role),
             n->pub[0], n->pub[1], n->pub[2], n->pub[3], n->pub[4], n->pub[5], g_have ? g_s->code : "region");
    set_text_if(g_sub, b);
    char v[8][RG_NAME_MAX + 16];
    fmt_count(v[0], sizeof v[0], n->today); strlcat(v[0], " pkts", sizeof v[0]);
    fmt_count(v[1], sizeof v[1], n->packets); strlcat(v[1], " pkts", sizeof v[1]);
    if (n->snr_ok) snprintf(v[2], sizeof v[2], "%+.1f dB", (double)n->snr); else snprintf(v[2], sizeof v[2], "no direct RX");
    char a[16]; ago(a, sizeof a, ref_now(&hs, &st), (uint32_t)n->last_heard);
    if (n->last_heard) snprintf(v[3], sizeof v[3], "%s ago", a); else snprintf(v[3], sizeof v[3], "-");
    snprintf(v[4], sizeof v[4], "%u", n->observers);
    snprintf(v[5], sizeof v[5], "%u", n->relay_obs);
    strlcpy(v[6], n->best_obs[0] ? n->best_obs : "-", sizeof v[6]);
    if (n->pos_ok && hs.gps_fix) snprintf(v[7], sizeof v[7], "%.1f %s", dist_shown(hs.lat, hs.lon, n->lat, n->lon), dist_unit());
    else snprintf(v[7], sizeof v[7], n->pos_ok ? "no GPS fix here" : "no position");
    for (int i = 0; i < 8; i++) set_text_if(g_val[i], v[i]);
    text_color_if(g_val[2], n->snr_ok ? snr_color(n->snr) : C_MUTE);
    bool ct = contact_of(n->pub) != NULL;
    show_if(g_fleet, ct); show_if(g_trace, ct); show_if(g_notin, !ct);
}
static void show_card(bool node) {
    show_if(g_node, node); show_if(g_obs, !node);
    lv_obj_set_height(g_card, node ? 360 : 476);           // the node card has no list: no empty band above its buttons
    lv_obj_remove_flag(g_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(g_ov, -1);
}
static void row_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= g_on || !g_have) return;
    g_cur = g_s->nodes[g_ord[i]];
    detail_fill(); show_card(true);
}
static void fleet_cb(lv_event_t *) {
    if (!contact_of(g_cur.pub)) { toast("Not in your contacts any more"); return; }
    lv_obj_add_flag(g_ov, LV_OBJ_FLAG_HIDDEN);
    ui_fleet_open_node(g_cur.pub);
}
static void trace_cb(lv_event_t *) {
    if (!contact_of(g_cur.pub)) { toast("Not in your contacts any more"); return; }
    lv_obj_add_flag(g_ov, LV_OBJ_FLAG_HIDDEN);
    ui_trace_contact(g_cur.pub);                   // rate-limited on the mesh task
}
static void obs_fill(void) {
    char b[128];                                       // longest: 12-char code, 5-digit counts, noise and "first N listed"
    set_text_if(g_title, "Observers");
    if (g_have && g_s->obs_ok) {
        if (g_s->obs_nf_ok) snprintf(b, sizeof b, "%s \xC2\xB7 %u of %u reported in the last hour \xC2\xB7 avg noise %.0f dBm", g_s->code, g_s->obs_online, g_s->obs_total, (double)g_s->obs_nf_avg);
        else snprintf(b, sizeof b, "%s \xC2\xB7 %u of %u reported in the last hour", g_s->code, g_s->obs_online, g_s->obs_total);
    } else snprintf(b, sizeof b, "No observer list yet");
    if (g_have && g_s->obs_ok && g_s->obs_total > g_s->obs_n) { size_t l = strlen(b); snprintf(b + l, sizeof b - l, " \xC2\xB7 first %u listed", g_s->obs_n); }
    set_text_if(g_sub, b);
    int n = g_have && g_s->obs_ok ? g_s->obs_n : 0;
    for (int i = 0; i < RG_OBS_MAX; i++) {
        orow_t *r = &g_orows[i];
        if (i >= n) { show_if(r->row, false); continue; }
        const rg_obs_t *o = &g_s->obs[i];
        set_text_if(r->name, o->name);
        bg_color_if(r->dot, o->online ? C_GOOD : C_FAINT);
        if (o->nf_ok) snprintf(b, sizeof b, "%.0f dBm", (double)o->nf); else snprintf(b, sizeof b, "-");
        set_text_if(r->nf, b);
        if (o->rx_ok) snprintf(b, sizeof b, "RX %.1f%%", (double)o->rx_pct); else snprintf(b, sizeof b, o->online ? "" : "quiet 1 h");
        set_text_if(r->rx, b);
        show_if(r->row, true);
    }
}

// ---------------- source settings ----------------
static void cfg_err(const char *e) {                   // the error takes the hint's place beside the code field
    set_text_if(g_cfg_err, e); show_if(g_cfg_err, e[0]); show_if(g_cfg_hint, !e[0]);
}
static void cfg_close(void) {                         // only touches the keyboard when this card is the one open
    if (!g_cfg || lv_obj_has_flag(g_cfg, LV_OBJ_FLAG_HIDDEN)) return;
    kb_hide(); lv_obj_add_flag(g_cfg, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(g_pk, LV_OBJ_FLAG_HIDDEN);
}
static void cfg_open(lv_event_t *) {
    char u[RG_URL_MAX + 1], c[RG_CODE_MAX + 1];
    region_get_cfg(u, sizeof u, c, sizeof c);
    kb_hide();
    lv_textarea_set_text(g_cfg_url, u); lv_textarea_set_text(g_cfg_code, c);
    lv_obj_remove_state(g_cfg_url, LV_STATE_FOCUSED); lv_obj_remove_state(g_cfg_code, LV_STATE_FOCUSED);
    set_text_if(g_cfg_hint, "Region code, like an airport code"); cfg_err("");
    lv_obj_remove_flag(g_cfg, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(g_cfg, -1);
}
static void cfg_cancel(lv_event_t *) { cfg_close(); }
static void cfg_bg_cb(lv_event_t *e) { if (lv_event_get_target(e) == g_cfg) cfg_close(); }   // tap outside the card
static void cfg_next(lv_event_t *) {                  // Enter in the address field: type the region code next
    lv_obj_remove_state(g_cfg_url, LV_STATE_FOCUSED); lv_obj_add_state(g_cfg_code, LV_STATE_FOCUSED);
    lv_obj_send_event(g_cfg_code, LV_EVENT_FOCUSED, NULL);
}
// Public servers: a list on top of the source card. A pick fills the address only; the code and Save stay the owner's.
static void pk_close(lv_event_t *) { lv_obj_add_flag(g_pk, LV_OBJ_FLAG_HIDDEN); }
static void pk_bg_cb(lv_event_t *e) { if (lv_event_get_target(e) == g_pk) pk_close(NULL); }
static void pk_open(lv_event_t *) { kb_hide(); lv_obj_remove_flag(g_pk, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(g_pk, -1); }
static void pk_pick(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= RG_SERVERS_N) return;
    pk_close(NULL);
    // a code typed for another server would pair this address with the wrong region: start the code empty then
    if (strcmp(lv_textarea_get_text(g_cfg_url), RG_SERVERS[i].url)) lv_textarea_set_text(g_cfg_code, "");
    lv_textarea_set_text(g_cfg_url, RG_SERVERS[i].url);
    char h[64];
    if (RG_SERVERS[i].code[0]) snprintf(h, sizeof h, "Its observers use %s. Type it, then Save", RG_SERVERS[i].code);
    else snprintf(h, sizeof h, "Type its region code, then Save");
    set_text_if(g_cfg_hint, h); cfg_err("");
    cfg_next(NULL);                                    // the keyboard comes up on the code box; nothing is saved
}
static void cfg_save(lv_event_t *) {
    char err[96], u0[RG_URL_MAX + 1], c0[RG_CODE_MAX + 1], u1[RG_URL_MAX + 1], c1[RG_CODE_MAX + 1];
    region_get_cfg(u0, sizeof u0, c0, sizeof c0);
    if (!region_set_cfg(lv_textarea_get_text(g_cfg_url), lv_textarea_get_text(g_cfg_code), err, sizeof err)) { cfg_err(err); return; }
    region_get_cfg(u1, sizeof u1, c1, sizeof c1);
    cfg_close();
    if (!strcmp(u0, u1) && !strcmp(c0, c1)) { toast("Source saved. No change."); return; }
    g_ver = UINT32_MAX; g_dirty = true;
    toast(u1[0] ? "Source saved. Loading the region feed..." : "Region feed off: no source set");
}

// ---------------- actions ----------------
static void refresh_cb(lv_event_t *) {
    net_status_t ns; net_get_status(&ns);
    if (!ns.connected) { toast("No Wi-Fi: connect in Settings first"); return; }
    rg_status_t st; region_get_status(&st);
    if (st.state == RG_ST_LOADING) { toast("Already loading the region feed..."); return; }   // (the UPDATED tile has no disabled state)
    if (st.state == RG_ST_UNSET) { cfg_open(NULL); return; }
    int w = region_refresh();
    if (w == -2) { cfg_open(NULL); return; }                                        // cleared a moment ago
    if (w < 0) toast("The region feed is not running (out of memory)");
    else if (w) { char m[48]; snprintf(m, sizeof m, "Refreshed recently. Again in %d s", w); toast(m); }
    else toast("Refreshing the region feed...");
}
static void sort_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i == g_sort) return;
    g_sort = i; g_dirty = true;
    lv_obj_scroll_to_y(g_list, 0, LV_ANIM_OFF);
}
static void empty_cb(lv_event_t *) {
    rg_status_t st; region_get_status(&st);
    if (st.state == RG_ST_UNSET) { cfg_open(NULL); return; }                        // the source can be set without Wi-Fi
    net_status_t ns; net_get_status(&ns);
    if (!ns.connected) show_page(P_SETTINGS); else refresh_cb(NULL);
}
static void tile_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    char m[128];
    if (i == 4) { refresh_cb(e); return; }
    if (i == 3) { obs_fill(); show_card(false); return; }
    if (!g_have) { toast("No region data yet"); return; }
    // "+": the server lists only the newest RG_LIST_LIMIT nodes, so a full list means "at least this many"
    if (i < 2 && g_s->saturated) snprintf(m, sizeof m, "%s %s observers heard in 24 h: at least, from the newest %d listed", i == 0 ? "Repeaters and rooms" : "Nodes of every kind", g_s->code, RG_LIST_LIMIT);
    else if (i < 2) snprintf(m, sizeof m, "%s %s observers heard in 24 h", i == 0 ? "Repeaters and rooms" : "Nodes of every kind", g_s->code);
    else snprintf(m, sizeof m, "Packets %s observers uploaded in the last full hour", g_s->code);
    toast(m);
}

// ---------------- build ----------------
static lv_obj_t *tile(lv_obj_t *pg, int i, const char *title) {
    lv_obj_t *t = g_tile[i] = hud_card(pg, 10 + i * 184, 10, T_W, T_H, title, true);
    pressable(t);
    lv_obj_add_event_cb(t, tile_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_t *row = lv_obj_create(t);
    lv_obj_set_pos(row, 0, 14); lv_obj_set_size(row, 152, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(row, 0, 0); lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(row, 5, 0); no_click(row);
    g_kv[i] = lv_label_create(row); lv_obj_set_style_text_font(g_kv[i], &hx_ox32, 0); lv_obj_set_style_text_color(g_kv[i], C_ACC, 0); lv_label_set_text(g_kv[i], "-");
    g_ku[i] = lv_label_create(row); lv_obj_set_style_text_font(g_ku[i], &hx_f14, 0); lv_obj_set_style_text_color(g_ku[i], C_DIM, 0);
    lv_obj_set_style_pad_bottom(g_ku[i], 5, 0); lv_label_set_text(g_ku[i], "");
    g_ks[i] = text(t, &hx_mono12, C_MUTE, 0, 48, ""); one_line(g_ks[i], 152);
    g_ks2[i] = text(t, &hx_mono12, C_FAINT, 0, 66, ""); one_line(g_ks2[i], 152);
    return t;
}
static lv_obj_t *chart(lv_obj_t *p, int x, int y, int w, int h, lv_chart_type_t type, lv_color_t c, lv_chart_series_t **ser) {
    lv_obj_t *ch = lv_chart_create(p);
    lv_obj_set_pos(ch, x, y); lv_obj_set_size(ch, w, h);
    lv_chart_set_type(ch, type); lv_chart_set_point_count(ch, RG_HOURS); lv_chart_set_div_line_count(ch, type == LV_CHART_TYPE_BAR ? 3 : 0, 0);
    lv_obj_set_style_bg_opa(ch, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(ch, 0, 0); lv_obj_set_style_pad_all(ch, 1, 0);
    lv_obj_set_style_line_color(ch, C_LINE, LV_PART_MAIN); lv_obj_set_style_line_opa(ch, LV_OPA_50, LV_PART_MAIN);
    lv_obj_set_style_size(ch, 0, 0, LV_PART_INDICATOR); lv_obj_set_style_line_width(ch, 2, LV_PART_ITEMS);
    lv_obj_set_style_pad_column(ch, 2, 0); lv_obj_set_style_radius(ch, 1, LV_PART_ITEMS);
    no_click(ch);
    *ser = lv_chart_add_series(ch, c, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(ch, *ser, LV_CHART_POINT_NONE);
    return ch;
}

void build_region(lv_obj_t *pg) {
    g_s = (rg_snap_t *)heap_caps_calloc(1, sizeof(rg_snap_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!g_s) { build_note(pg, "Region feed", "Not enough memory for the region feed."); return; }
    region_start();

    tile(pg, 0, "REPEATERS"); tile(pg, 1, "NODES"); tile(pg, 2, "PACKETS"); tile(pg, 3, "OBSERVERS"); tile(pg, 4, "UPDATED");
    lv_obj_delete(g_ks2[2]); g_ks2[2] = NULL;
    g_spark = chart(g_tile[2], 0, 64, 152, 20, LV_CHART_TYPE_LINE, C_ACC, &g_spark_s);

    // ---- ranked list ----
    lv_obj_t *lc = hud_card(pg, L_X, L_Y, L_W, L_H, NULL, true);
    g_ltitle = card_title(lc, 0, 14, "BUSIEST REPEATERS");
    static const char *CH[2] = {"Busiest", "Best SNR"}; static const int CW[2] = {96, 108};
    for (int i = 0, x = L_W - 22 - CW[0] - CW[1] - 8; i < 2; x += CW[i] + 8, i++) {
        lv_obj_t *b = lv_button_create(lc);
        lv_obj_set_pos(b, x, 0); lv_obj_set_size(b, CW[i], 44);
        lv_obj_set_style_radius(b, 6, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_mix(C_ACC, C_CARD, 50), 0); lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_border_color(b, C_LINE, 0);
        lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, CH[i]); lv_obj_center(l);
        lv_obj_set_style_text_font(l, &hx_f16, 0); lv_obj_set_style_text_color(l, C_DIM, 0);
        lv_obj_add_event_cb(b, sort_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        g_chip[i] = b;
    }
    g_hdr = plain(lc, 0, 52, ROW_W, 18); no_click(g_hdr);
    lv_obj_t *h;
    text(g_hdr, &hx_ox14, C_DIM, 6, 0, "#"); text(g_hdr, &hx_ox14, C_DIM, 36, 0, "NAME");
    h = text(g_hdr, &hx_ox14, C_DIM, 300, 0, "TODAY"); lv_obj_set_width(h, 84); lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_RIGHT, 0);
    text(g_hdr, &hx_ox14, C_DIM, 404, 0, "SNR");
    h = text(g_hdr, &hx_ox14, C_DIM, 482, 0, "HEARD"); lv_obj_set_width(h, 76); lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_RIGHT, 0);
    g_list = plain(lc, 0, 74, L_W - 22, L_H - 22 - 74);
    lv_obj_add_flag(g_list, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(g_list, LV_DIR_VER);
    for (int i = 0; i < RG_NODES_MAX; i++) {
        rrow_t *r = &g_rows[i];
        lv_obj_t *o = r->row = plain(g_list, 0, i * ROW_P, ROW_W, ROW_H);
        lv_obj_set_style_bg_color(o, lv_color_mix(C_ACC, C_CARD, 40), LV_STATE_PRESSED); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(o, C_LINE, 0);
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(o, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        r->rank = text(o, &hx_mono14, C_MUTE, 6, 13, "");
        r->name = text(o, &hx_f16, C_TEXT, 36, 3, ""); one_line(r->name, 256);
        r->sub = text(o, &hx_mono12, C_MUTE, 36, 25, ""); one_line(r->sub, 256);
        r->today = text(o, &hx_mono16, C_TEXT, 300, 12, ""); lv_obj_set_width(r->today, 84); lv_obj_set_style_text_align(r->today, LV_TEXT_ALIGN_RIGHT, 0);
        r->dot = lv_obj_create(o); lv_obj_set_pos(r->dot, 404, 17); lv_obj_set_size(r->dot, 10, 10);
        lv_obj_set_style_radius(r->dot, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_border_width(r->dot, 0, 0); lv_obj_set_style_bg_color(r->dot, C_FAINT, 0); no_click(r->dot);
        r->snr = text(o, &hx_mono14, C_TEXT, 420, 13, "");
        r->ago = text(o, &hx_mono12, C_DIM, 482, 15, ""); lv_obj_set_width(r->ago, 76); lv_obj_set_style_text_align(r->ago, LV_TEXT_ALIGN_RIGHT, 0);
    }
    g_empty = plain(lc, 20, 110, L_W - 62, 220);
    g_empty_lbl = text(g_empty, &hx_f16, C_DIM, 0, 0, "");
    lv_obj_set_width(g_empty_lbl, L_W - 62); lv_label_set_long_mode(g_empty_lbl, LV_LABEL_LONG_MODE_WRAP);
    g_empty_btn = button(g_empty, 0, 120, 220, 48, "", empty_cb, NULL, true);

    // ---- feed status, packets per hour, controls ----
    lv_obj_t *sc = hud_card(pg, S_X, L_Y, S_W, L_H, "FEED", true);
    g_dot = lv_obj_create(sc); lv_obj_set_pos(g_dot, 0, 31); lv_obj_set_size(g_dot, 10, 10);
    lv_obj_set_style_radius(g_dot, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_border_width(g_dot, 0, 0); lv_obj_set_style_bg_color(g_dot, C_MUTE, 0); no_click(g_dot);
    g_stat = text(sc, &hx_f14, C_TEXT, 16, 26, ""); lv_obj_set_size(g_stat, S_W - 38, 58); lv_label_set_long_mode(g_stat, LV_LABEL_LONG_MODE_WRAP);
    hud_label(sc, 0, 92, "PACKETS / HOUR");
    lv_obj_t *l24 = text(sc, &hx_mono12, C_MUTE, 0, 94, "24 H"); lv_obj_align(l24, LV_ALIGN_TOP_RIGHT, 0, 94);
    g_bars = chart(sc, 0, 114, S_W - 22, 92, LV_CHART_TYPE_BAR, C_ACC, &g_bars_s);
    text(sc, &hx_mono12, C_MUTE, 0, 210, "-24 h");
    lv_obj_t *ln = text(sc, &hx_mono12, C_MUTE, 0, 210, "last hour"); lv_obj_align(ln, LV_ALIGN_TOP_RIGHT, 0, 210);
    g_peak = text(sc, &hx_mono12, C_DIM, 0, 210, ""); lv_obj_align(g_peak, LV_ALIGN_TOP_MID, 0, 210);
    g_snr = text(sc, &hx_mono14, C_DIM, 0, 234, "");
    g_srcl = text(sc, &hx_mono12, C_MUTE, 0, 258, ""); one_line(g_srcl, S_W - 22);
    g_ref = button(sc, 0, 286, S_W - 22, 50, LV_SYMBOL_REFRESH "  Refresh", refresh_cb, NULL, true);
    g_ref_l = lv_obj_get_child(g_ref, 0);
    lv_obj_set_style_bg_color(g_ref, lv_color_mix(C_MUTE, C_BG, 60), LV_STATE_DISABLED);
    button(sc, 0, 344, S_W - 22, 48, LV_SYMBOL_SETTINGS "  Change source", cfg_open, NULL, false);

    // ---- detail / observers card (full screen, above the pages) ----
    lv_obj_t *scr = lv_obj_get_parent(pg);
    g_ov = lv_obj_create(scr);
    lv_obj_set_pos(g_ov, 0, 0); lv_obj_set_size(g_ov, 1024, 600);
    lv_obj_set_style_bg_color(g_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(g_ov, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_ov, 0, 0); lv_obj_set_style_radius(g_ov, 0, 0); lv_obj_set_style_pad_all(g_ov, 0, 0);
    lv_obj_remove_flag(g_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_ov, ov_bg_cb, LV_EVENT_CLICKED, NULL);              // tap outside the card closes
    g_card = box(g_ov, 0, 0, 760, 476, C_CARD);
    lv_obj_center(g_card); lv_obj_set_style_radius(g_card, 10, 0); lv_obj_set_style_pad_all(g_card, 20, 0);
    lv_obj_set_style_bg_opa(g_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_card, C_ACC, 0); lv_obj_set_style_border_opa(g_card, LV_OPA_50, 0);
    g_title = text(g_card, &hx_ox24, C_TEXT, 0, 0, ""); one_line(g_title, 640);
    lv_obj_set_style_pad_top(g_title, 2, 0); lv_obj_set_height(g_title, lv_font_get_line_height(&hx_ox24) + 2);   // accents on capitals
    g_sub = text(g_card, &hx_f14, C_DIM, 0, 36, ""); one_line(g_sub, 660);
    lv_obj_t *x = button(g_card, 0, 0, 48, 48, LV_SYMBOL_CLOSE, ov_close, NULL, false);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, 8, -8);

    g_node = plain(g_card, 0, 66, 718, 254);
    static const char *CAP[8] = {"TODAY", "IN STORE", "AVG SNR", "LAST HEARD", "DIRECT OBS", "VIA RELAYS", "BEST OBSERVER", "DISTANCE"};
    for (int i = 0; i < 8; i++) {
        int cx = (i % 4) * 180, cy = 6 + (i / 4) * 64;
        g_cap[i] = text(g_node, &hx_ox14, C_DIM, cx, cy, CAP[i]); lv_obj_set_style_text_letter_space(g_cap[i], 2, 0);
        g_val[i] = text(g_node, &hx_mono16, C_TEXT, cx, cy + 22, ""); one_line(g_val[i], 172);
    }
    g_note = text(g_node, &hx_f14, C_DIM, 0, 140, "Packets this node sent or relayed that the region's observers uploaded to CoreScope. "
                                                   "Today starts at 00:00 UTC. SNR is averaged over the observers that heard it directly.");
    lv_obj_set_width(g_note, 700); lv_label_set_long_mode(g_note, LV_LABEL_LONG_MODE_WRAP);
    g_fleet = button(g_node, 0, 200, 240, 52, LV_SYMBOL_LIST "  Open in Fleet", fleet_cb, NULL, true);
    g_trace = button(g_node, 256, 200, 220, 52, LV_SYMBOL_SHUFFLE "  Trace route", trace_cb, NULL, false);
    g_notin = text(g_node, &hx_f14, C_MUTE, 0, 216, "Not in your contacts. It appears there once this radio hears its advert.");
    lv_obj_set_width(g_notin, 700); lv_label_set_long_mode(g_notin, LV_LABEL_LONG_MODE_WRAP);

    g_obs = plain(g_card, 0, 66, 718, 368);                  // 8 rows fit without a scroll bar
    lv_obj_add_flag(g_obs, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(g_obs, LV_DIR_VER);
    for (int i = 0; i < RG_OBS_MAX; i++) {
        orow_t *r = &g_orows[i];
        lv_obj_t *o = r->row = plain(g_obs, 0, i * ROW_P, 700, ROW_H); no_click(o);
        lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(o, C_LINE, 0);
        r->dot = lv_obj_create(o); lv_obj_set_pos(r->dot, 4, 17); lv_obj_set_size(r->dot, 10, 10);
        lv_obj_set_style_radius(r->dot, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_border_width(r->dot, 0, 0); no_click(r->dot);
        r->name = text(o, &hx_f16, C_TEXT, 24, 12, ""); one_line(r->name, 400);
        r->nf = text(o, &hx_mono14, C_TEXT, 440, 13, ""); lv_obj_set_width(r->nf, 110); lv_obj_set_style_text_align(r->nf, LV_TEXT_ALIGN_RIGHT, 0);
        r->rx = text(o, &hx_mono12, C_DIM, 570, 15, ""); lv_obj_set_width(r->rx, 120); lv_obj_set_style_text_align(r->rx, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(g_ov, LV_OBJ_FLAG_HIDDEN);

    // ---- source settings: a modal like the other pop-ups (dimmed backdrop, tap outside cancels), placed below the
    // top bar and wholly above the keyboard, so the fields and the buttons stay in view while typing ----
    g_cfg = lv_obj_create(scr);
    lv_obj_set_pos(g_cfg, 0, 0); lv_obj_set_size(g_cfg, 1024, 600);
    lv_obj_set_style_bg_color(g_cfg, lv_color_black(), 0); lv_obj_set_style_bg_opa(g_cfg, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_cfg, 0, 0); lv_obj_set_style_radius(g_cfg, 0, 0); lv_obj_set_style_pad_all(g_cfg, 0, 0);
    lv_obj_remove_flag(g_cfg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_cfg, cfg_bg_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cc = box(g_cfg, 172, 62, 680, 274, C_CARD);          // bottom at 336: clear of the keyboard (top at 350)
    lv_obj_set_style_bg_opa(cc, LV_OPA_COVER, 0); lv_obj_set_style_radius(cc, 10, 0); lv_obj_set_style_pad_all(cc, 18, 0);
    lv_obj_set_style_border_color(cc, C_ACC, 0); lv_obj_set_style_border_opa(cc, LV_OPA_50, 0);
    card_title(cc, 0, 0, "REGION FEED SOURCE");
    lv_obj_t *hint = text(cc, &hx_f14, C_DIM, 0, 24, "Your region's CoreScope server (https only) and the region code of its observers.\nClear both to turn the feed off.");
    lv_obj_set_width(hint, 640); lv_label_set_long_mode(hint, LV_LABEL_LONG_MODE_WRAP);
    g_cfg_url = field(cc, 0, 68, 640, "https://your.corescope.site", RG_URL_MAX);
    lv_obj_add_event_cb(g_cfg_url, cfg_next, LV_EVENT_READY, NULL);           // Enter: on to the region code
    g_cfg_code = field(cc, 0, 128, 180, "Code", RG_CODE_MAX);
    lv_textarea_set_accepted_chars(g_cfg_code, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
    lv_obj_add_event_cb(g_cfg_code, cfg_save, LV_EVENT_READY, NULL);          // Enter: save
    g_cfg_hint = text(cc, &hx_f14, C_MUTE, 196, 143, "Region code, like an airport code");
    g_cfg_err = text(cc, &hx_f14, C_BAD, 196, 128, ""); lv_obj_set_size(g_cfg_err, 444, 48); lv_label_set_long_mode(g_cfg_err, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_add_flag(g_cfg_err, LV_OBJ_FLAG_HIDDEN);
    button(cc, 0, 190, 140, 48, "Cancel", cfg_cancel, NULL, false);
    button(cc, 156, 190, 200, 48, LV_SYMBOL_LIST "  Public servers", pk_open, NULL, false);
    button(cc, 640 - 160, 190, 160, 48, "Save", cfg_save, NULL, true);
    lv_obj_add_flag(g_cfg, LV_OBJ_FLAG_HIDDEN);

    // ---- public servers: one 52 px row each (area, name, address); nothing is marked or picked to begin with ----
    g_pk = lv_obj_create(scr);
    lv_obj_set_pos(g_pk, 0, 0); lv_obj_set_size(g_pk, 1024, 600);
    lv_obj_set_style_bg_color(g_pk, lv_color_black(), 0); lv_obj_set_style_bg_opa(g_pk, LV_OPA_50, 0);
    lv_obj_set_style_border_width(g_pk, 0, 0); lv_obj_set_style_radius(g_pk, 0, 0); lv_obj_set_style_pad_all(g_pk, 0, 0);
    lv_obj_remove_flag(g_pk, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_pk, pk_bg_cb, LV_EVENT_CLICKED, NULL);
    int ph = 60 + RG_SERVERS_N * 52 + 68;
    lv_obj_t *pc = box(g_pk, 172, (600 - ph - 36) / 2, 680, ph + 36, C_CARD);
    lv_obj_set_style_bg_opa(pc, LV_OPA_COVER, 0); lv_obj_set_style_radius(pc, 10, 0); lv_obj_set_style_pad_all(pc, 18, 0);
    lv_obj_set_style_border_color(pc, C_ACC, 0); lv_obj_set_style_border_opa(pc, LV_OPA_50, 0);
    card_title(pc, 0, 0, "PUBLIC CORESCOPE SERVERS");
    lv_obj_t *pn = text(pc, &hx_f14, C_DIM, 0, 26, "None is picked for you. A pick fills in the address; you type the region code and Save.");
    lv_obj_set_width(pn, 640); one_line(pn, 640);
    for (int i = 0; i < RG_SERVERS_N; i++) {
        lv_obj_t *r = plain(pc, 0, 56 + i * 52, 644, 52); pressable(r);
        lv_obj_set_style_radius(r, 6, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(r, 1, 0); lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(r, C_LINE, 0);
        lv_obj_add_event_cb(r, pk_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        char h[64]; rg_host(RG_SERVERS[i].url, h, sizeof h);
        lv_obj_t *a = text(r, &hx_f14, C_DIM, 8, 17, RG_SERVERS[i].area); one_line(a, 220); no_click(a);
        lv_obj_t *n = text(r, &hx_f16, C_TEXT, 240, 6, RG_SERVERS[i].name); one_line(n, 260); no_click(n);
        lv_obj_t *u = text(r, &hx_mono12, C_MUTE, 240, 30, h); one_line(u, 300); no_click(u);
        if (RG_SERVERS[i].code[0]) {
            char cb[24]; snprintf(cb, sizeof cb, "code %s", RG_SERVERS[i].code);
            lv_obj_t *k = text(r, &hx_mono14, C_SOFT, 520, 17, cb); lv_obj_set_width(k, 116); no_click(k);
            lv_obj_set_style_text_align(k, LV_TEXT_ALIGN_RIGHT, 0);
        }
    }
    button(pc, 0, 56 + RG_SERVERS_N * 52 + 16, 140, 48, "Back", pk_close, NULL, false);
    lv_obj_add_flag(g_pk, LV_OBJ_FLAG_HIDDEN);
}

// ---------------- tick ----------------
static void chips(void) {
    for (int i = 0; i < 2; i++) {
        bool on = i == g_sort;
        lv_obj_set_style_bg_opa(g_chip[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(g_chip[i], on ? C_ACC : C_LINE, 0);
        text_color_if(lv_obj_get_child(g_chip[i], 0), on ? C_ACC : C_DIM);
    }
    set_text_if(g_ltitle, g_sort ? "BEST SIGNAL" : "BUSIEST REPEATERS");
}
static void tiles_fill(const rg_status_t *st) {
    char b[48], u[24];
    bool h = g_have;
    // repeaters / nodes heard in 24 h
    for (int i = 0; i < 2; i++) {
        if (h && g_s->list_ok) { snprintf(b, sizeof b, "%u%s", i ? g_s->nodes_24h : g_s->rpt_24h, g_s->saturated ? "+" : ""); set_text_if(g_kv[i], b); }
        else set_text_if(g_kv[i], "-");
        set_text_if(g_ku[i], "24 h");
        snprintf(b, sizeof b, "heard by %s obs.", h ? g_s->code : "region"); set_text_if(g_ks[i], b);
        set_text_if(g_ks2[i], i ? "all node types" : "repeaters + rooms");
    }
    // packets per hour
    if (h && g_s->rf_ok && g_s->hours_n) { fmt_count(b, sizeof b, g_s->per_hour); set_text_if(g_kv[2], b); } else set_text_if(g_kv[2], "-");
    set_text_if(g_ku[2], "/ h"); set_text_if(g_ks[2], "last full hour");
    // observers
    if (h && g_s->obs_ok) {
        snprintf(b, sizeof b, "%u", g_s->obs_online); set_text_if(g_kv[3], b);
        snprintf(u, sizeof u, "of %u", g_s->obs_total); set_text_if(g_ku[3], u);
        if (g_s->obs_nf_ok) snprintf(b, sizeof b, "noise %.0f dBm", (double)g_s->obs_nf_avg); else b[0] = 0;
        set_text_if(g_ks2[3], b);
    } else { set_text_if(g_kv[3], "-"); set_text_if(g_ku[3], ""); set_text_if(g_ks2[3], ""); }
    set_text_if(g_ks[3], "reporting \xC2\xB7 tap");
    // updated
    uint32_t a = data_age(st);
    if (a == UINT32_MAX) { set_text_if(g_kv[4], "-"); set_text_if(g_ku[4], ""); }
    else if (a < 60) { set_text_if(g_kv[4], "now"); set_text_if(g_ku[4], ""); }
    else if (a < 5400) { snprintf(b, sizeof b, "%lu", (unsigned long)(a / 60)); set_text_if(g_kv[4], b); set_text_if(g_ku[4], "min ago"); }
    else { snprintf(b, sizeof b, "%lu", (unsigned long)(a / 3600)); set_text_if(g_kv[4], b); set_text_if(g_ku[4], "h ago"); }
    bool stale = a != UINT32_MAX && a > 2 * RG_OPEN_S + 60;
    text_color_if(g_kv[4], stale ? C_WARN : C_ACC);
    set_text_if(g_ks[4], h && g_s->host[0] ? g_s->host : "CoreScope");
    set_text_if(g_ks2[4], "tap to refresh");
}
static void charts_fill(void) {
    bool ok = g_have && g_s->rf_ok && g_s->hours_n == RG_HOURS;
    uint32_t mx = 0;
    for (int i = 0; i < RG_HOURS; i++) {
        int32_t v = ok ? (int32_t)(g_s->hours[i] > 1000000000u ? 1000000000u : g_s->hours[i]) : LV_CHART_POINT_NONE;
        if (ok && g_s->hours[i] > mx) mx = g_s->hours[i];
        lv_chart_set_series_value_by_id(g_spark, g_spark_s, i, v);
        lv_chart_set_series_value_by_id(g_bars, g_bars_s, i, v);
    }
    int32_t top = mx < 10 ? 10 : (int32_t)(mx > 900000000u ? 1000000000u : mx + mx / 8);
    lv_chart_set_axis_range(g_spark, LV_CHART_AXIS_PRIMARY_Y, 0, top);
    lv_chart_set_axis_range(g_bars, LV_CHART_AXIS_PRIMARY_Y, 0, top);
    lv_chart_refresh(g_spark); lv_chart_refresh(g_bars);
    char b[48];
    if (ok) { char c[16]; fmt_count(c, sizeof c, mx); snprintf(b, sizeof b, "peak %s/h", c); } else b[0] = 0;
    set_text_if(g_peak, b);
    if (g_have && g_s->rf_ok && g_s->snr_ok) { snprintf(b, sizeof b, "Avg SNR  %+.1f dB", (double)g_s->snr_avg); text_color_if(g_snr, snr_color(g_s->snr_avg)); }
    else { snprintf(b, sizeof b, "Avg SNR  -"); text_color_if(g_snr, C_DIM); }
    set_text_if(g_snr, b);
}
static void status_fill(const rg_status_t *st, const net_status_t *ns) {
    char b[200], u[RG_URL_MAX + 1], code[RG_CODE_MAX + 1], host[64];
    region_get_cfg(u, sizeof u, code, sizeof code); rg_host(u, host, sizeof host);
    if (u[0]) snprintf(b, sizeof b, "%s \xC2\xB7 region %s", host, code); else snprintf(b, sizeof b, "No source set");
    set_text_if(g_srcl, b);
    uint32_t a = data_age(st);
    bool stale = a != UINT32_MAX && a > 2 * RG_OPEN_S + 60;
    lv_color_t c; const char *empty = NULL, *ebtn = NULL;
    char nx[32] = "";
    if (st->next_s >= 90) snprintf(nx, sizeof nx, " Next in %lu min.", (unsigned long)((st->next_s + 59) / 60));
    else if (st->next_s) snprintf(nx, sizeof nx, " Next in %lu s.", (unsigned long)st->next_s);
    if (st->state == RG_ST_UNSET) {
        c = C_MUTE; snprintf(b, sizeof b, "Off: no source set. Nothing is fetched.");
        empty = "Set your region's CoreScope server to see what its observers hear."; ebtn = LV_SYMBOL_SETTINGS "  Set the source";
    } else if (!ns->enabled || !ns->have_creds) {
        c = C_MUTE; snprintf(b, sizeof b, "Wi-Fi is off. Turn it on in Settings to load the region feed.");
        empty = "The region feed needs Wi-Fi. Turn it on and join a network in Settings."; ebtn = LV_SYMBOL_WIFI "  Wi-Fi settings";
    } else if (!ns->connected) {
        c = C_WARN; snprintf(b, sizeof b, "No Wi-Fi connection. The feed refreshes when Wi-Fi is back.");
        empty = "Waiting for Wi-Fi. The region feed loads as soon as it connects."; ebtn = LV_SYMBOL_WIFI "  Wi-Fi settings";
    } else if (st->state == RG_ST_LOADING) {
        c = C_ACC;
        if (g_have && a != UINT32_MAX) snprintf(b, sizeof b, "Refreshing from %s (showing data from %lu min ago)...", host, (unsigned long)(a / 60));
        else snprintf(b, sizeof b, "Loading from %s...", host);
        empty = "Loading what the region's observers hear...";
    } else if (st->state == RG_ST_ERROR) {
        c = C_BAD; snprintf(b, sizeof b, "Couldn't refresh: %s.%s", st->err, nx);
        empty = "Couldn't load the region feed. Check the source address (Change source), or try again."; ebtn = LV_SYMBOL_REFRESH "  Try again";
    } else if (!g_have) {
        c = C_MUTE; snprintf(b, sizeof b, "First refresh in a moment.%s", nx);
        empty = "The region feed loads in a moment."; ebtn = LV_SYMBOL_REFRESH "  Load now";
    } else if (stale) {
        c = C_WARN; snprintf(b, sizeof b, "Data is %lu min old.%s", (unsigned long)(a / 60), nx);
    } else if (st->err[0]) {
        c = C_WARN; snprintf(b, sizeof b, "Partly updated. %s.%s", st->err, nx);
    } else {
        c = C_GOOD;
        if (g_far) snprintf(b, sizeof b, "Live: what %s observers hear. %d outside the area hidden.%s", code, g_far, nx);
        else snprintf(b, sizeof b, "Live: what %s observers hear.%s", code, nx);
    }
    set_text_if(g_stat, b); bg_color_if(g_dot, c);
    // list empty state: only when there is nothing to show
    bool show_empty = !g_have || !g_on;
    if (g_have && !g_on) { empty = g_s->list_ok ? "No repeaters in the region list yet." : "The repeater list didn't load. The other numbers are current."; ebtn = NULL; }
    if (show_empty && empty) { set_text_if(g_empty_lbl, empty); show_if(g_empty_btn, ebtn != NULL); if (ebtn) btn_text(g_empty_btn, ebtn); }
    show_if(g_empty, show_empty && empty);
    show_if(g_hdr, !show_empty);
    // refresh button: disabled with the reason
    const char *rt = LV_SYMBOL_REFRESH "  Refresh"; char w[32];
    bool en = true;
    if (st->state == RG_ST_UNSET) { rt = "No source"; en = false; }
    else if (!ns->connected) { rt = "No Wi-Fi"; en = false; }
    else if (st->state == RG_ST_LOADING) { rt = "Loading..."; en = false; }
    else if (st->wait_s) { snprintf(w, sizeof w, "Wait %lu s", (unsigned long)st->wait_s); rt = w; en = false; }
    set_text_if(g_ref_l, rt); btn_enable(g_ref, en);
}

void region_tick(const ui_ctx_t *c) {
    static bool was = false;
    bool vis = s_page == P_REGION;
    if (vis != was) {
        was = vis; region_set_visible(vis);
        if (!vis && g_ov) { lv_obj_add_flag(g_ov, LV_OBJ_FLAG_HIDDEN); cfg_close(); }   // page left by code
    }
    if (!vis || !g_s) return;
    if (!c->page_new && !c->second && !g_dirty) return;
    if (ui_covered()) return;                          // our cards or another overlay hide the page: catch up when it closes
    static uint64_t fill_ms; static uint32_t cv;
    rg_status_t st; region_get_status(&st);
    net_status_t ns; net_get_status(&ns);
    uint32_t v = st.version;
    bool fresh = v != g_ver;
    // never swap the list under a finger: a pressed row must still be the same node when it lifts
    lv_indev_t *in = lv_indev_get_next(NULL);
    bool busy = in && (lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED || lv_indev_get_scroll_obj(in) == g_list);
    if (fresh && !busy) { g_ver = v; g_have = region_get(g_s); g_dirty = true; charts_fill(); }
    if (g_dirty && !busy) { g_dirty = false; order(); chips(); list_fill(&c->st, &st); fill_ms = c->now_ms; cv = c->contacts_v; }
    else if (!busy && (c->now_ms - fill_ms >= 30000 || c->contacts_v != cv)) { list_fill(&c->st, &st); fill_ms = c->now_ms; cv = c->contacts_v; }   // ages, contact tags
    tiles_fill(&st);
    status_fill(&st, &ns);
}
