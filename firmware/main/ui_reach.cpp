// Packet "reach" view: one full-screen pop-up (built on first use, then hidden/shown) that explains a packet or a
// chat message in plain language: route, signal and margin, size, airtime, and the path as a chain of repeaters
// with distances where positions are known. The same pop-up hosts two radio tools: TRACE (SNR of every hop on a
// route) and DISCOVER (which repeaters hear us). Data only from snapshots (hx_pkt_t / hx_msg_t / s_oc / node.h
// results); path bytes came from the air, so every length is re-checked here before use.
#include "ui_int.h"
#include "reach_calc.h"
#include "fieldtest.h"
#include "esp_timer.h"
#include <stdlib.h>

static lv_obj_t *r_ov, *r_card, *r_title, *r_sub;
static lv_obj_t *r_info, *r_val[8], *r_ptitle, *r_pnote, *r_chain, *r_foot, *r_trbtn, *r_fobtn;   // packet / message mode
static lv_obj_t *r_tool, *t_note, *t_chain, *t_list, *t_foot, *t_btn;                  // trace / discover mode
static lv_timer_t *r_tm;
enum { M_INFO, M_TRACE, M_DISC };
static int r_mode;
static lv_obj_t *s_age[HX_DISC_MAX]; static uint32_t s_age_t[HX_DISC_MAX]; static int s_rows;   // discover "Ns ago" labels (in t_list), updated in place
static uint32_t now32(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

// ---- contacts by path-hash prefix ----
// 2-byte codes: a sorted key table, rebuilt only when the contact set changes (version, count or the keys' sum).
static uint16_t pc_keys[HX_CONTACTS_MAX]; static int pc_n = -1; static uint32_t pc_v, pc_sum;
static int cmp16(const void *a, const void *b) { return (int)*(const uint16_t *)a - (int)*(const uint16_t *)b; }
static void pc_refresh(void) {
    uint32_t sum = 0, x = 0, v = hx_contacts_version();
    for (int i = 0; i < s_oc_n; i++) { uint32_t k = (uint32_t)(s_oc[i].pub[0] << 8 | s_oc[i].pub[1]); sum += k; x ^= k * 2654435761u; }
    sum ^= x;                                                       // order-independent: s_oc is re-sorted by age
    if (pc_n == s_oc_n && pc_v == v && pc_sum == sum) return;
    for (int i = 0; i < s_oc_n; i++) pc_keys[i] = (uint16_t)(s_oc[i].pub[0] << 8 | s_oc[i].pub[1]);
    qsort(pc_keys, s_oc_n, sizeof pc_keys[0], cmp16);
    pc_n = s_oc_n; pc_v = v; pc_sum = sum;
}
int ui_prefix_users(const uint8_t *h, int hs) {
    if (!h || hs < 1 || hs > 6) return 0;
    if (hs == 2) {
        pc_refresh();
        uint16_t k = (uint16_t)(h[0] << 8 | h[1]);
        int lo = 0, hi = pc_n;
        while (lo < hi) { int m = (lo + hi) / 2; if (pc_keys[m] < k) lo = m + 1; else hi = m; }
        int c = 0; while (lo + c < pc_n && pc_keys[lo + c] == k) c++;
        return c;
    }
    int c = 0; for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, h, hs)) c++;
    return c;
}
static const hx_contact_t *uniq(const uint8_t *h, int hs) {
    if (hs < 1 || hs > 6) return NULL;
    const hx_contact_t *hit = NULL;
    for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, h, hs)) { if (hit) return NULL; hit = &s_oc[i]; }
    return hit;
}
const char *reach_hash_name(const uint8_t *h, int hs) { const hx_contact_t *c = uniq(h, hs); return c && c->name[0] ? c->name : NULL; }
static const hx_contact_t *uniq_name(const char *name) {             // channel senders only give a name
    if (!name || !name[0]) return NULL;
    const hx_contact_t *hit = NULL;
    for (int i = 0; i < s_oc_n; i++) if (!strncmp(s_oc[i].name, name, HX_NAME_MAX)) { if (hit) return NULL; hit = &s_oc[i]; }
    return hit;
}
static bool pos_of(const hx_contact_t *c, double *la, double *lo) {
    if (!c || (!c->lat && !c->lon)) return false;
    *la = c->lat / 1e6; *lo = c->lon / 1e6; return true;
}
static lv_color_t snr_col(const char *w) { return w[0] == 'g' ? C_GOOD : w[0] == 'o' ? C_WARN : C_BAD; }   // same as snr_color(): green / amber / red
static void code_hex(char *o, size_t n, const uint8_t *h, int hs) {
    o[0] = 0; for (int k = 0; k < hs && k < 3 && 2 * k + 3 <= (int)n; k++) snprintf(o + 2 * k, 3, "%02X", h[k]);
}

// ---- building blocks ----
static void hide(void) {
    lv_obj_add_flag(r_ov, LV_OBJ_FLAG_HIDDEN);
    lv_timer_pause(r_tm);
    lv_obj_clean(r_chain); lv_obj_clean(t_chain); lv_obj_clean(t_list); s_rows = 0;   // free the chips until next time
}
static void close_cb(lv_event_t *e) {
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;   // only taps on this object itself
    hide();
}
static lv_obj_t *plain(lv_obj_t *p, int x, int y, int w, int h) {    // transparent container
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0); lv_obj_set_style_radius(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
// Chips: one row that scrolls sideways (packet view), or rows that wrap and scroll down (trace: 4 hops per row,
// up to 3 rows in view, so a there-and-back route is seen whole without swiping).
static lv_obj_t *chain_box(lv_obj_t *p, int y, int h, bool wrap) {
    lv_obj_t *c = plain(p, 0, y, 800, h);
    lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(c, 4, 0); lv_obj_set_style_pad_column(c, 0, 0); lv_obj_set_style_pad_row(c, 4, 0);
    lv_obj_set_flex_flow(c, wrap ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    lv_obj_set_scroll_dir(c, wrap ? LV_DIR_VER : LV_DIR_HOR);
    return c;
}
// The tool button shows when it can be used: greyed with the wait ("Ask again in 41 s") while a rate limit runs.
static void tool_btn_set(bool on, const char *label) {
    set_text_if(lv_obj_get_child(t_btn, 0), label);
    if (on == lv_obj_has_state(t_btn, LV_STATE_DISABLED)) { if (on) lv_obj_remove_state(t_btn, LV_STATE_DISABLED); else lv_obj_add_state(t_btn, LV_STATE_DISABLED); }
}
static void trace_pkt_cb(lv_event_t *e);
static void follow_cb(lv_event_t *e);
static void tool_btn_cb(lv_event_t *e);
static void poll_cb(lv_timer_t *);
static void build(void) {
    r_ov = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(r_ov, 0, 0); lv_obj_set_size(r_ov, 1024, 600);
    lv_obj_set_style_bg_color(r_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(r_ov, LV_OPA_70, 0);
    lv_obj_set_style_border_width(r_ov, 0, 0); lv_obj_set_style_radius(r_ov, 0, 0); lv_obj_set_style_pad_all(r_ov, 0, 0);
    lv_obj_remove_flag(r_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(r_ov, close_cb, LV_EVENT_CLICKED, NULL);            // tap outside the card closes

    r_card = box(r_ov, 0, 0, 840, 520, C_CARD);
    lv_obj_center(r_card); lv_obj_set_style_radius(r_card, 10, 0); lv_obj_set_style_pad_all(r_card, 20, 0);
    lv_obj_set_style_bg_opa(r_card, LV_OPA_COVER, 0);                // solid: the page behind must not show through
    lv_obj_set_style_border_color(r_card, C_ACC, 0); lv_obj_set_style_border_opa(r_card, LV_OPA_50, 0);
    hx_hud_corners(r_card);
    r_title = text(r_card, &hx_ox24, C_TEXT, 0, 0, "");
    r_sub = text(r_card, &hx_f14, C_DIM, 0, 34, "");
    one_line(r_sub, 720);
    lv_obj_t *x = button(r_card, 0, 0, 48, 48, LV_SYMBOL_CLOSE, close_cb, NULL, false);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, 8, -8);

    // packet / message mode
    r_info = plain(r_card, 0, 60, 800, 420);
    static const char *cap[8] = {"TYPE", "ROUTE", "HOPS", "SIZE", "SIGNAL", "SNR", "AIRTIME", "TIME"};
    // the middle column is wider: "-15.5 dB at the edge" is 20 mono characters (200 px)
    static const int16_t CX[4] = {0, 190, 440, 630}, CW[4] = {186, 246, 186, 170};
    for (int i = 0; i < 8; i++) {
        int cx = CX[i % 4], cy = 6 + (i / 4) * 62;
        lv_obj_t *cl = text(r_info, &hx_ox14, C_DIM, cx, cy, cap[i]);
        lv_obj_set_style_text_letter_space(cl, 2, 0);
        r_val[i] = text(r_info, &hx_mono16, C_TEXT, cx, cy + 22, "");
        one_line(r_val[i], CW[i % 4]);
    }
    r_ptitle = text(r_info, &hx_ox14, C_ACC, 0, 144, "PATH");
    lv_obj_set_style_text_letter_space(r_ptitle, 2, 0);
    r_pnote = text(r_info, &hx_f14, C_DIM, 110, 144, "");
    one_line(r_pnote, 690);
    r_chain = chain_box(r_info, 170, 116, false);
    r_foot = text(r_info, &hx_f16, C_TEXT, 0, 296, "");
    lv_obj_set_width(r_foot, 560); lv_label_set_long_mode(r_foot, LV_LABEL_LONG_MODE_WRAP);
    r_trbtn = button(r_info, 800 - 220, 360, 220, 52, LV_SYMBOL_SHUFFLE "  Trace this path", trace_pkt_cb, NULL, true);
    r_fobtn = button(r_info, 800 - 220, 300, 220, 52, LV_SYMBOL_GPS "  Follow in Reach", follow_cb, NULL, false);   // Reach page: where it went

    // trace / discover mode
    r_tool = plain(r_card, 0, 60, 800, 420);
    t_note = text(r_tool, &hx_f16, C_TEXT, 0, 4, "");
    lv_obj_set_width(t_note, 800); lv_label_set_long_mode(t_note, LV_LABEL_LONG_MODE_WRAP);
    t_chain = chain_box(r_tool, 56, 240, true);
    t_list = plain(r_tool, 0, 56, 800, 234);                         // 4 answer rows (54 + 6), then it scrolls; ends above t_foot
    lv_obj_add_flag(t_list, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(t_list, LV_DIR_VER);
    lv_obj_set_flex_flow(t_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(t_list, 6, 0);
    t_foot = text(r_tool, &hx_f16, C_DIM, 0, 300, "");
    lv_obj_set_width(t_foot, 560); lv_label_set_long_mode(t_foot, LV_LABEL_LONG_MODE_WRAP);
    t_btn = button(r_tool, 800 - 220, 360, 220, 52, "", tool_btn_cb, NULL, true);
    lv_obj_add_flag(r_tool, LV_OBJ_FLAG_HIDDEN);

    r_tm = lv_timer_create(poll_cb, 250, NULL);
    lv_timer_pause(r_tm);
    lv_obj_add_flag(r_ov, LV_OBJ_FLAG_HIDDEN);
}
// One chip: code on top (mono, accent), name below. 'end' chips (origin / this console) get an accent border;
// a code that two or more known nodes share is marked in the warning colour.
static void chip(lv_obj_t *p, const char *code, const char *name, bool end, bool warn) {
    lv_obj_t *c = lv_obj_create(p);
    lv_obj_set_size(c, 118, 74);
    lv_obj_set_style_bg_color(c, C_BG, 0); lv_obj_set_style_radius(c, 6, 0); lv_obj_set_style_pad_all(c, 8, 0);
    lv_obj_set_style_border_width(c, 1, 0); lv_obj_set_style_border_color(c, warn ? C_WARN : end ? C_ACC : C_LINE, 0);
    no_click(c);
    lv_obj_t *a = text(c, &hx_mono14, warn ? C_WARN : end ? C_TEXT : C_ACC, 0, 0, code);
    one_line(a, 100);
    lv_obj_t *b = text(c, &hx_f14, warn ? C_WARN : name[0] == '?' ? C_MUTE : C_TEXT, 0, 20, name);
    lv_obj_set_size(b, 100, 36); lv_label_set_long_mode(b, LV_LABEL_LONG_MODE_DOTS);
}
// The contact a hop code points at, if exactly one known contact has it (1-byte codes match too many to say).
static const hx_contact_t *hop_contact(const uint8_t *h, int hs) { return hs >= 2 && ui_prefix_users(h, hs) == 1 ? uniq(h, hs) : NULL; }
// A hop chip for a path code: name if exactly one contact matches, a warning if several do. Returns true if shared.
static bool hop_chip(lv_obj_t *p, const uint8_t *h, int hs) {
    char code[8], name[HX_NAME_MAX + 8];
    code_hex(code, sizeof code, h, hs);
    int users = hs >= 2 ? ui_prefix_users(h, hs) : 1;
    const hx_contact_t *c = users == 1 ? uniq(h, hs) : NULL;
    if (users >= 2) snprintf(name, sizeof name, "%d nodes share this code", users);
    else snprintf(name, sizeof name, "%s", c && c->name[0] ? c->name : "?");
    chip(p, code, name, false, users >= 2);
    return users >= 2;
}
static void arrow(lv_obj_t *p, const char *label, lv_color_t col) {
    lv_obj_t *c = lv_obj_create(p);
    lv_obj_set_size(c, 76, 74);
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(c, 0, 0); lv_obj_set_style_pad_all(c, 0, 0);
    no_click(c);
    lv_obj_t *a = text(c, &hx_f20, C_DIM, 0, 0, "\xE2\x86\x92");          // right arrow
    lv_obj_align(a, LV_ALIGN_TOP_MID, 0, 12);
    lv_obj_t *d = text(c, &hx_mono12, col, 0, 0, label);
    lv_obj_align(d, LV_ALIGN_TOP_MID, 0, 44);
}

// Path chain + distances. Ends: origin (if known) and this console.
typedef struct { bool have; double la, lo; } pt_t;
static void link(pt_t *prev, pt_t cur, double *tot, int *known, int *links) {
    char d[16] = "";
    if (prev->have && cur.have) { double m = dist_shown(prev->la, prev->lo, cur.la, cur.lo); *tot += m; (*known)++; snprintf(d, sizeof d, "%.1f %s", m, dist_unit()); }
    (*links)++;
    arrow(r_chain, d, C_MUTE);
    *prev = cur;
}
static void path_chain(const hx_pkt_t *p, const char *origin, const hx_contact_t *oc, const hx_status_t *st, char *foot, size_t fn) {
    int hs = p->hash_size, nb = p->path_len;
    if (hs < 1 || hs > 3 || nb > (int)sizeof p->path) nb = 0;               // never trust stored lengths either
    int shown = hs >= 1 && hs <= 3 ? nb / hs : 0;
    double tot = 0; int known = 0, links = 0, shared = 0;
    pt_t prev = {false, 0, 0};
    if (origin) { prev.have = pos_of(oc, &prev.la, &prev.lo); chip(r_chain, "FROM", origin, true, false); }
    else chip(r_chain, "FROM", "? not in packet", true, false);
    for (int i = 0; i < shown; i++) {
        const uint8_t *h = p->path + i * hs;
        pt_t cur = {false, 0, 0}; cur.have = pos_of(hop_contact(h, hs), &cur.la, &cur.lo);
        link(&prev, cur, &tot, &known, &links);
        if (hop_chip(r_chain, h, hs)) shared++;
    }
    if (p->hops > shown) {                                                   // more hops than we keep bytes for
        char more[24]; snprintf(more, sizeof more, "+%d more", p->hops - shown);
        pt_t none = {false, 0, 0}; link(&prev, none, &tot, &known, &links); chip(r_chain, more, "?", false, false);
    }
    pt_t me = {st->gps_fix, st->lat, st->lon};
    link(&prev, me, &tot, &known, &links);
    chip(r_chain, "YOU", "This console", true, false);
    int o;
    if (known) o = snprintf(foot, fn, "Known distance %.1f %s over %d of %d link%s.", tot, dist_unit(), known, links, links == 1 ? "" : "s");
    else o = snprintf(foot, fn, "Distances show when both ends of a link have shared a position%s.", st->gps_fix ? "" : " (no GPS fix here)");
    if (o > 0 && (size_t)o < fn && shared)
        snprintf(foot + o, fn - o, " %d code%s used by more than one node: that hop could be either.", shared, shared == 1 ? " is" : "s are");
}

static const char *route_name(uint8_t r) {
    static const char *n[4] = {"Flood + scope", "Flood", "Direct", "Direct + scope"};
    return n[r & 3];
}
static void fill_common(const hx_pkt_t *p, const hx_status_t *st, uint32_t when_unix, const char *when_txt) {
    char v[48];
    set_text_if(r_val[0], ptype_name(p->ptype));
    set_text_if(r_val[1], route_name(p->route));
    if (p->tx) snprintf(v, sizeof v, "-");
    else if (p->route <= 1) snprintf(v, sizeof v, "%u", p->hops);
    else snprintf(v, sizeof v, "%u ahead", p->hops);
    set_text_if(r_val[2], v);
    if (p->len) snprintf(v, sizeof v, "%u bytes", p->len); else snprintf(v, sizeof v, "-");
    set_text_if(r_val[3], v);
    if (p->tx || isnan(p->rssi)) snprintf(v, sizeof v, "-"); else snprintf(v, sizeof v, "%.0f dBm", p->rssi);
    set_text_if(r_val[4], v);
    lv_color_t sc = C_TEXT;
    if (p->tx || isnan(p->snr)) snprintf(v, sizeof v, "-");
    else { const char *w = hx_snr_word(p->snr, st->sf); snprintf(v, sizeof v, "%.1f dB %s", p->snr, w); sc = snr_col(w); }
    set_text_if(r_val[5], v); lv_obj_set_style_text_color(r_val[5], sc, 0);
    double toa = p->len ? hx_lora_toa_ms(p->len, st->sf, st->bw, st->cr, st->sf <= 8 ? 32 : 16) : 0;   // MeshCore preamble
    if (toa > 0) snprintf(v, sizeof v, "%.0f ms", toa); else snprintf(v, sizeof v, "-");
    set_text_if(r_val[6], v);
    if (when_txt) set_text_if(r_val[7], when_txt);
    else if (st->clock_set && when_unix > 1700000000u) { time_t t = when_unix; struct tm tm; localtime_r(&t, &tm); prefs_time(v, sizeof v, "%H:%M:%S", &tm); set_text_if(r_val[7], v); }
    else set_text_if(r_val[7], "-");
}
static void show(int mode) {
    kb_hide();
    r_mode = mode;
    if (mode == M_INFO) { lv_obj_remove_flag(r_info, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(r_tool, LV_OBJ_FLAG_HIDDEN); lv_timer_pause(r_tm); }
    else { lv_obj_add_flag(r_info, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(r_tool, LV_OBJ_FLAG_HIDDEN); lv_timer_resume(r_tm); }
    lv_obj_remove_flag(r_ov, LV_OBJ_FLAG_HIDDEN);
    lv_obj_scroll_to_x(r_chain, 0, LV_ANIM_OFF);
}

// ================= TRACE =================
// The UI keeps what it asked for, so "Trace again" repeats it. Results come from hx_get_trace().
// The trace slot is shared with the field test: the pop-up follows only the trace it started (its send time, and its
// path when it gave one) and stops once that trace has an answer, so a later field-test trace never shows as yours.
static struct { bool contact, posted, have0; uint8_t pub[6]; uint8_t path[HX_TRACE_MAX * 2]; int n, hs; uint32_t seq0, t_post, start0; } s_tq;
static uint32_t s_tr_seen = (uint32_t)-1;
static bool trace_wait_ok(void) {                                    // same rule the mesh task applies
    hx_trace_t t; hx_get_trace(&t);
    uint32_t now = now32();
    if (t.state == HX_TR_WAIT) { toast("A trace is still on its way. Wait for it to come back."); return false; }
    if (t.t_start_ms && now - t.t_start_ms < HX_TRACE_GAP_MS) {
        char m[64]; snprintf(m, sizeof m, "One trace per 15 s: try again in %lu s", (unsigned long)((HX_TRACE_GAP_MS - (now - t.t_start_ms)) / 1000 + 1));
        toast(m); return false;
    }
    return true;
}
static void trace_post(void) {
    hx_trace_t t; hx_get_trace(&t);
    s_tq.seq0 = t.seq; s_tq.t_post = now32(); s_tq.posted = true; s_tq.have0 = false; s_tr_seen = (uint32_t)-1;
    if (s_tq.contact) hx_cmd_trace_contact(s_tq.pub); else hx_cmd_trace(s_tq.path, s_tq.n, s_tq.hs);
}
static void trace_start(const char *sub) {
    if (!r_ov) build();
    set_text_if(r_title, "TRACE");
    set_text_if(r_sub, sub);
    lv_obj_clean(t_chain); lv_obj_clean(t_list); s_rows = 0;
    lv_obj_remove_flag(t_chain, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(t_list, LV_OBJ_FLAG_HIDDEN);
    tool_btn_set(true, LV_SYMBOL_REFRESH "  Trace again");
    set_text_if(t_foot, "");
    s_tq.posted = false;
    show(M_TRACE);
    if (trace_wait_ok()) { set_text_if(t_note, "Sending the trace..."); trace_post(); }
    else set_text_if(t_note, "Not sent yet: tap Trace again in a moment.");
}
void ui_trace_contact(const uint8_t pub6[6]) {
    if (!pub6) return;
    const hx_contact_t *c = NULL;
    for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, pub6, 6)) { c = &s_oc[i]; break; }
    char sub[80]; snprintf(sub, sizeof sub, "There and back along the stored route to %s", c && c->name[0] ? c->name : "this contact");
    s_tq.contact = true; memcpy(s_tq.pub, pub6, 6);
    trace_start(sub);
}
static hx_pkt_t s_cur;           // the packet shown in info mode (for "Trace this path")
static bool s_cur_ok;
static void trace_pkt_cb(lv_event_t *) {
    int hs = s_cur.hash_size, n = (hs == 1 || hs == 2) ? s_cur.path_len / hs : 0;
    if (!s_cur_ok || n < 1 || 2 * n - 1 > HX_TRACE_MAX) return;
    // a received flood path runs origin -> us; a trace runs from us outwards, so reverse it, then come back
    s_tq.contact = false; s_tq.hs = hs; s_tq.n = 0;
    for (int i = n - 1; i >= 0; i--) memcpy(s_tq.path + (s_tq.n++) * hs, s_cur.path + i * hs, hs);
    for (int i = 1; i < n; i++) memcpy(s_tq.path + (s_tq.n++) * hs, s_cur.path + i * hs, hs);
    trace_start(n > 1 ? "There and back along the path this packet took" : "To the repeater that passed this packet on, and back");
}
static void trace_draw(const hx_trace_t *t, const hx_status_t *st) {
    lv_obj_clean(t_chain);
    int hs = t->hs, n = t->n;
    set_text_if(t_foot, "");
    if ((hs != 1 && hs != 2) || n < 1 || n > HX_TRACE_MAX) return;
    chip(t_chain, "YOU", "This console", true, false);
    int worst = -1; float wv = 1e9f;
    for (int i = 0; i <= n; i++) {                                   // arrow i: how well the next node heard the previous
        char lab[24] = "..."; lv_color_t col = C_MUTE;
        if (t->state == HX_TR_DONE && i < t->snr_n) {
            float s = t->snr4[i] / 4.0f; const char *w = hx_snr_word(s, st->sf);
            snprintf(lab, sizeof lab, "%.1f dB", s); col = snr_col(w);
            if (s < wv) { wv = s; worst = i; }
        } else if (t->state != HX_TR_WAIT) snprintf(lab, sizeof lab, "-");
        arrow(t_chain, lab, col);
        if (i < n) hop_chip(t_chain, t->path + i * hs, hs);
        else chip(t_chain, "YOU", "This console", true, false);
    }
    if (worst >= 0) {
        char a[8] = "you", b[8] = "you", f[200];
        if (worst > 0) code_hex(a, sizeof a, t->path + (worst - 1) * hs, hs);
        if (worst < n) code_hex(b, sizeof b, t->path + worst * hs, hs);
        snprintf(f, sizeof f, "Weakest link: %s to %s at %.1f dB (%s). Each number is how well a node heard the one before it.",
                 a, b, wv, hx_snr_word(wv, st->sf));
        set_text_if(t_foot, f);
    }
}
static void trace_tick(void) {
    if (!s_tq.posted) return;
    hx_trace_t t; hx_get_trace(&t);
    uint32_t now = now32();
    char m[200];
    if (t.seq == s_tq.seq0) {                                        // the mesh task hasn't taken it yet
        if (now - s_tq.t_post > 3000) set_text_if(t_note, "The trace didn't start. Try again in a few seconds.");
        return;
    }
    bool same_path = s_tq.contact || t.n == 0 || (t.hs == s_tq.hs && t.n == s_tq.n && !memcmp(t.path, s_tq.path, s_tq.n * s_tq.hs));
    if (!s_tq.have0) {
        if (!same_path) {                                            // someone else's trace took the slot first
            if (now - s_tq.t_post > 3000) set_text_if(t_note, "The trace didn't start. Try again in a few seconds.");
            return;
        }
        s_tq.have0 = true; s_tq.start0 = t.t_start_ms;
    } else if (t.t_start_ms != s_tq.start0 || !same_path) { s_tq.posted = false; return; }   // a newer trace (field test): keep ours
    switch (t.state) {
    case HX_TR_WAIT: {
        uint32_t el = now - t.t_start_ms, left = t.timeout_ms > el ? (t.timeout_ms - el) / 1000 + 1 : 0;
        snprintf(m, sizeof m, "Trace sent along %u hop%s. Waiting for it to come back (up to %lu s more)...", t.n, t.n == 1 ? "" : "s", (unsigned long)left);
        break;
    }
    case HX_TR_DONE: snprintf(m, sizeof m, "Came back in %.1f s: every hop passed it on.", t.rtt_ms / 1000.0); break;
    case HX_TR_TIMEOUT: snprintf(m, sizeof m, "No reply within %lu s. A repeater on the route may be out of range, busy or off. Try again in a moment.",
                                 (unsigned long)(t.timeout_ms / 1000)); break;
    case HX_TR_NOROUTE: snprintf(m, sizeof m, "Nothing to trace: there's no stored route with repeaters on it to this contact (yet). A route is learned when a message gets through."); break;
    default: snprintf(m, sizeof m, "Can't trace this route (too long, or it uses 3-byte codes)."); break;
    }
    set_text_if(t_note, m);
    if (t.seq != s_tr_seen) { s_tr_seen = t.seq; hx_status_t st; hx_get_status(&st); trace_draw(&t, &st); }
    if (t.state != HX_TR_WAIT) s_tq.posted = false;                  // answered: this pop-up is done following the slot
}

// ================= DISCOVER =================
static uint32_t s_dc_seen = (uint32_t)-1, s_dc_drawn, s_dc_asked;   // s_dc_asked: when we posted (0 = not pending)
static void disc_ask(bool quiet) {
    hx_disc_res_t d; hx_get_discover(&d);
    uint32_t now = now32();
    if (d.sent && now - d.t_sent_ms < HX_DISC_GAP_MS) {
        if (!quiet) { char m[64]; snprintf(m, sizeof m, "Once a minute: ask again in %lu s", (unsigned long)((HX_DISC_GAP_MS - (now - d.t_sent_ms)) / 1000 + 1)); toast(m); }
        return;
    }
    hx_cmd_discover(); s_dc_asked = now ? now : 1;
}
void ui_discover_open(void) {
    if (!r_ov) build();
    set_text_if(r_title, "NEARBY \xC2\xB7 WHO HEARS ME");
    set_text_if(r_sub, "Repeaters in direct range answer with how well they hear this console");
    lv_obj_clean(t_chain); lv_obj_clean(t_list); s_rows = 0;
    lv_obj_add_flag(t_chain, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(t_list, LV_OBJ_FLAG_HIDDEN);
    tool_btn_set(true, LV_SYMBOL_REFRESH "  Ask again");
    set_text_if(t_note, "");
    set_text_if(t_foot, "Answers aren't signed: the code is what each repeater says about itself.");
    s_dc_seen = (uint32_t)-1;
    show(M_DISC);
    disc_ask(true);                                                  // opening it is the request; quiet if too soon
}
static lv_obj_t *disc_row(const hx_disc_t *r, const hx_status_t *st, uint32_t now) {
    lv_obj_t *o = plain(t_list, 0, 0, 790, 54);
    lv_obj_set_style_bg_color(o, C_BG, 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0); lv_obj_set_style_radius(o, 6, 0);
    lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_border_color(o, C_LINE, 0);
    no_click(o);
    char t[64];
    snprintf(t, sizeof t, "%02X%02X%02X%02X", r->pre[0], r->pre[1], r->pre[2], r->pre[3]);
    text(o, &hx_mono14, C_ACC, 12, 8, t);
    const hx_contact_t *c = NULL;
    for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, r->pre, 6)) { c = &s_oc[i]; break; }
    lv_obj_t *n = text(o, &hx_f16, c ? C_TEXT : C_MUTE, 12, 28, c && c->name[0] ? c->name : "not in your contacts");
    one_line(n, 300);
    float th = r->their4 / 4.0f, us = r->our4 / 4.0f;
    const char *w1 = hx_snr_word(th, st->sf), *w2 = hx_snr_word(us, st->sf);
    snprintf(t, sizeof t, "hears you  %.1f dB %s", th, w1); text(o, &hx_mono12, snr_col(w1), 340, 8, t);
    snprintf(t, sizeof t, "you hear   %.1f dB %s", us, w2); text(o, &hx_mono12, snr_col(w2), 340, 30, t);
    snprintf(t, sizeof t, "%lus ago", (unsigned long)((now - r->t_ms) / 1000));
    lv_obj_t *a = text(o, &hx_mono12, C_MUTE, 0, 0, t); lv_obj_align(a, LV_ALIGN_RIGHT_MID, -12, 0);
    return a;
}
static int disc_cmp(const void *a, const void *b) {                 // best two-way link first
    const hx_disc_t *x = (const hx_disc_t *)a, *y = (const hx_disc_t *)b;
    int mx = x->their4 < x->our4 ? x->their4 : x->our4, my = y->their4 < y->our4 ? y->their4 : y->our4;
    return my - mx;
}
static void disc_tick(void) {
    static hx_disc_res_t d;                                          // keep it off the LVGL task stack
    hx_get_discover(&d);
    uint32_t now = now32();
    char m[256];
    if (!d.sent) snprintf(m, sizeof m, "Sending the question...");
    else {
        unsigned long ago_s = (now - d.t_sent_ms) / 1000;
        if (now - d.t_sent_ms < HX_DISC_WINDOW_MS) snprintf(m, sizeof m, "Asked %lu s ago. Listening for answers... %u so far.", ago_s, d.n);
        else if (d.n) snprintf(m, sizeof m, "Asked %lu s ago: %u repeater%s answered.", ago_s, d.n, d.n == 1 ? "" : "s");
        else snprintf(m, sizeof m, "Asked %lu s ago: no repeater answered. None may be in direct range, or they were asked "
                      "too often (each answers about 4 times in 2 minutes).", ago_s);
        if (ft_active()) { size_t l = strlen(m); snprintf(m + l, sizeof m - l, " (field test running: includes its pings)"); }
    }
    set_text_if(t_note, m);
    if (d.seq == s_dc_seen) {                                        // no news: just age the rows every 5 s
        if (now - s_dc_drawn < 5000) return;
        s_dc_drawn = now;
        for (int i = 0; i < s_rows; i++) { char a[24]; snprintf(a, sizeof a, "%lus ago", (unsigned long)((now - s_age_t[i]) / 1000)); set_text_if(s_age[i], a); }
        return;
    }
    s_dc_seen = d.seq; s_dc_drawn = now;
    int n = d.n <= HX_DISC_MAX ? d.n : HX_DISC_MAX;
    qsort(d.r, n, sizeof d.r[0], disc_cmp);
    hx_status_t st; hx_get_status(&st);
    lv_obj_clean(t_list);
    for (int i = 0; i < n; i++) { s_age[i] = disc_row(&d.r[i], &st, now); s_age_t[i] = d.r[i].t_ms; }
    s_rows = n;
}
static void tool_btn_cb(lv_event_t *) {
    if (r_mode == M_DISC) { disc_ask(false); return; }
    if (r_mode == M_TRACE && trace_wait_ok()) { set_text_if(t_note, "Sending the trace..."); trace_post(); }
}
static void tool_btn_tick(void) {
    uint32_t now = now32(), left = 0; char b[48];
    if (r_mode == M_DISC) {
        hx_disc_res_t d; hx_get_discover(&d);
        if (d.sent && now - d.t_sent_ms < HX_DISC_GAP_MS) left = (HX_DISC_GAP_MS - (now - d.t_sent_ms)) / 1000 + 1;
        else if (s_dc_asked && now - s_dc_asked < 3000) left = HX_DISC_GAP_MS / 1000;   // posted, not sent yet
        if (left) snprintf(b, sizeof b, LV_SYMBOL_REFRESH "  Ask again in %lu s", (unsigned long)left);
        tool_btn_set(!left, left ? b : LV_SYMBOL_REFRESH "  Ask again");
        return;
    }
    hx_trace_t t; hx_get_trace(&t);                                  // same rule as trace_wait_ok()
    bool queued = s_tq.posted && t.seq == s_tq.seq0 && now - s_tq.t_post < 3000;   // posted, the mesh task not there yet
    if (t.state == HX_TR_WAIT || queued) { tool_btn_set(false, LV_SYMBOL_REFRESH "  Waiting..."); return; }
    if (t.t_start_ms && now - t.t_start_ms < HX_TRACE_GAP_MS) left = (HX_TRACE_GAP_MS - (now - t.t_start_ms)) / 1000 + 1;
    if (left) snprintf(b, sizeof b, LV_SYMBOL_REFRESH "  Trace again in %lu s", (unsigned long)left);
    tool_btn_set(!left, left ? b : LV_SYMBOL_REFRESH "  Trace again");
}
static void poll_cb(lv_timer_t *) {
    if (!r_ov || lv_obj_has_flag(r_ov, LV_OBJ_FLAG_HIDDEN)) { if (r_tm) lv_timer_pause(r_tm); return; }
    if (r_mode == M_TRACE) trace_tick(); else if (r_mode == M_DISC) disc_tick();
    if (r_mode != M_INFO) tool_btn_tick();
}

// ================= packet / message views =================
static void trace_btn_for(const hx_pkt_t *p, bool ok) {
    // a received flood path, kept whole, with 1- or 2-byte codes, short enough to go there and back
    int hs = p->hash_size;
    s_cur = *p;
    s_cur_ok = ok && !p->tx && p->len && p->route <= 1 && p->ptype != 9 && (hs == 1 || hs == 2) && p->hops >= 1 &&
               p->path_len == p->hops * hs && p->path_len <= sizeof p->path && 2 * p->hops - 1 <= HX_TRACE_MAX;
    if (s_cur_ok) lv_obj_remove_flag(r_trbtn, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(r_trbtn, LV_OBJ_FLAG_HIDDEN);
    bool hash = false; for (int i = 0; i < 8; i++) hash |= p->hash[i] != 0;   // a packet with a hash can be followed
    if (hash) lv_obj_remove_flag(r_fobtn, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(r_fobtn, LV_OBJ_FLAG_HIDDEN);
}
static void follow_cb(lv_event_t *) { hx_pkt_t p = s_cur; hide(); reachpg_follow_pkt(&p); }
void ui_reach_open_pkt(const hx_pkt_t *pin) {
    if (!pin) return;
    if (!r_ov) build();
    hx_pkt_t p = *pin;
    hx_status_t st; hx_get_status(&st);
    lv_obj_clean(r_chain);
    char when[24]; pkt_when(when, sizeof when, &st, (now32() - p.t_ms) / 1000);
    set_text_if(r_title, p.tx ? "SENT PACKET" : "PACKET REACH");
    char sub[96];
    if (p.tx) snprintf(sub, sizeof sub, "Sent by this console. Repeaters add their codes to the path as it travels.");
    else snprintf(sub, sizeof sub, "Heard by this console%s%s.", p.via[0] ? ", last passed on by " : "", p.via);
    set_text_if(r_sub, sub);
    fill_common(&p, &st, 0, when);
    char foot[240] = "";
    set_text_if(r_ptitle, "PATH");
    if (p.tx) { set_text_if(r_pnote, "Our own transmission carries no path yet."); }
    else if (p.ptype == 9) { set_text_if(r_pnote, "Trace packets carry signal readings, not repeater codes."); }
    else if (p.route >= 2) {
        set_text_if(r_pnote, "Direct route: the repeaters it still has to pass (we overheard it).");
        int hs = p.hash_size, nb = (hs >= 1 && hs <= 3 && p.path_len <= sizeof p.path) ? p.path_len / hs : 0;
        for (int i = 0; i < nb; i++) { if (i) arrow(r_chain, "", C_MUTE); hop_chip(r_chain, p.path + i * hs, hs); }
        if (!nb) set_text_if(r_pnote, "Direct, and this console is the last stop (no repeaters left in the route).");
    } else {
        set_text_if(r_pnote, "How it reached this console, first repeater first.");
        path_chain(&p, NULL, NULL, &st, foot, sizeof foot);
    }
    set_text_if(r_foot, foot);
    trace_btn_for(&p, true);
    show(M_INFO);
}

void ui_reach_open_msg(const hx_msg_t *m) {
    if (!m) return;
    if (!r_ov) build();
    hx_status_t st; hx_get_status(&st);
    lv_obj_clean(r_chain);
    hx_pkt_t unsent;                                                 // refused by the send limit: no packet was made
    const hx_pkt_t *p = &m->pk;
    bool none = m->outgoing && !p->tx;
    if (none) { memset(&unsent, 0, sizeof unsent); unsent.tx = true; unsent.route = 1; unsent.ptype = m->kind == HX_MSG_CHAN ? 5 : 2; p = &unsent; }
    char sub[120], foot[240] = "";
    if (m->outgoing) {
        set_text_if(r_title, "YOUR MESSAGE");
        snprintf(sub, sizeof sub, "%s%s", m->kind == HX_MSG_CHAN ? "Channel post" : "Direct message",
                 none ? ": not sent" : m->tries ? " (sent again by you)" : "");
    } else {
        set_text_if(r_title, "MESSAGE REACH");
        if (m->kind == HX_MSG_CHAN) snprintf(sub, sizeof sub, "Channel post signed \"%.32s\" (channel names aren't verified)", m->from[0] ? m->from : "?");
        else snprintf(sub, sizeof sub, "Direct message from %s", m->from[0] ? m->from : "?");
    }
    set_text_if(r_sub, sub);
    fill_common(p, &st, m->t, NULL);
    if (m->outgoing) {
        set_text_if(r_ptitle, "HEARD BY");
        if (none) set_text_if(r_pnote, "It never went on the air, so nobody heard it.");
        else if (p->route >= 2) set_text_if(r_pnote, "Sent on the stored direct route: repeaters don't echo it back to us.");
        else if (!m->heard) set_text_if(r_pnote, "No repeater was heard passing it on in the first 30 s (yet).");
        else {
            char n[96]; snprintf(n, sizeof n, "Repeaters heard passing it on in the first 30 s: %u time%s, %u repeater%s.",
                                 m->heard, m->heard == 1 ? "" : "s", m->heard_n, m->heard_n == 1 ? "" : "s");
            set_text_if(r_pnote, n);
        }
        int nb = m->heard_n < 4 ? m->heard_n : 4;
        for (int i = 0; i < nb; i++) hop_chip(r_chain, m->heard_by[i], 2);
        if (m->heard_n > 4) { char more[16]; snprintf(more, sizeof more, "+%u more", m->heard_n - 4); chip(r_chain, more, "", false, false); }
        snprintf(foot, sizeof foot, "%s", m->state == HX_ST_ACKED ? "Delivered: the other side confirmed it." :
                 m->state == HX_ST_FAILED && m->resent ? (none || m->kind == HX_MSG_CHAN ? "Not sent the first time; you sent it again." : "No confirmation; you sent it again.") :
                 none ? "Held back: chat messages go at most one a second and 10 a minute. Resend it when you're ready." :
                 m->state == HX_ST_FAILED && m->kind == HX_MSG_CHAN ? "The radio couldn't send it. Resend it in a moment." :
                 m->state == HX_ST_FAILED ? "No confirmation came back in time." :
                 m->kind == HX_MSG_DM ? "Waiting for the other side to confirm." : "Channel posts are not confirmed; heard-by shows it got out.");
    } else if (p->len == 0) {
        set_text_if(r_ptitle, "PATH");
        set_text_if(r_pnote, "No packet details were kept for this message.");
    } else if (p->route >= 2) {
        set_text_if(r_ptitle, "PATH");
        set_text_if(r_pnote, "Came on a direct route the sender already knew (the path isn't carried).");
    } else {
        set_text_if(r_ptitle, "PATH");
        set_text_if(r_pnote, "How it reached this console, first repeater first.");
        const hx_contact_t *oc = NULL;
        if (m->kind == HX_MSG_DM) { for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, m->peer, 6)) { oc = &s_oc[i]; break; } }
        else oc = uniq_name(m->from);
        path_chain(p, m->from[0] ? m->from : "?", oc, &st, foot, sizeof foot);
    }
    set_text_if(r_foot, foot);
    trace_btn_for(p, !m->outgoing);
    show(M_INFO);
}
