// Reach page: where this console's packets go. Five tabs: Follow a packet, Test a node, Who hears you, Sent log,
// Trace. Opened from the Map page, the Radio page and a packet's details (the rail is full).
// Data: reach.h (server answers fetched on the Region feed's task, this console's sent log, the last-test store),
// reach_calc.h (verdict, distances), node.h snapshots and the contacts snapshot s_oc. Everything from the air or a
// server is untrusted: names are cleaned again (rg_text) and cut (one_line), every index is bounds-checked before
// use, long lists scroll or are cut with "+N more". Every number shown is "at least".
// Memory: one PSRAM block while the page is open, freed on close. The server is asked only while the page is open,
// one request at a time (reach_net.cpp runs it on the Region task). Nothing goes on the air except from a button.
#include "ui_int.h"
#include "reach.h"
#include "reach_calc.h"
#include "region_parse.h"      // rg_text
#include "map.h"               // the map behind the routes
#include "prefs_fmt.h"         // Web Mercator
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include <stdlib.h>

#define RX_TABS 5
#define TOP 132                                   // content starts under the title and tabs
#define CH (600 - TOP - 10)
#define SEG_MAX 72                                // lines drawn on the follow map (route + observers)
#define SEG_HL (RX_RPATH_MAX + 1)                  // follow map: the picked observer's route, drawn again on top
#define PTS_MAX (RX_HOPS_MAX + RX_REPORTS_MAX + 2)
#define TEST_WAIT_MS 120000u                      // listen this long for a first report (Scope: TEST_WAIT)
#define TEST_AFTER_MS 45000u                      // then this long after the first one (Scope: TEST_AFTER)
#define TEST_POLL_MS 10000u                       // ask the server about this often while a test listens
#define TRACE_ROUTE_MAX 6
#define HERE_UNSURE 0xFF                          // Test: heard here, but not which copy (hops unknown: not counted as direct)

typedef struct { bool ok; double la, lo; } pt_t;
#define DH_MAX 40                                 // Test: "heard it directly" entries kept (more: "+N more")
typedef struct { char code[12], name[RX_NAME_MAX + 20], who[24]; uint8_t kind; bool guess, has_snr; float snr; pt_t at; } dh_t;   // kind: 0 repeater, 1 observer, 2 this console
// Everything big lives here, in PSRAM, only while the page is open.
typedef struct {
    rx_result_t res;                              // newest copy of the server state
    rx_follow_t fol, tf, loc;                     // followed packet, tested node's advert (server), local view
    rx_links_t links; bool links_ok;
    uint8_t nn; rx_node_t nodes[RX_FIND_MAX];
    uint8_t nadv0; uint8_t adv0[RX_ADV_MAX][8];   // the tested node's adverts when listening began
    rx_sent_t sent[RX_SENT_MAX]; int ns;
    hx_pkt_t pk[HX_PKT_HIST]; int npk;
    hx_disc_res_t disc;
    // The pickers' rows, copied when a picker is drawn: the sent log, the packet list and the contacts snapshot are
    // refreshed (and re-sorted, newest first) under an open list, so a row's index into them would name another one.
    rx_sent_t psent[RX_SENT_MAX]; int nps;
    hx_pkt_t ppk[20]; int nppk;
    hx_contact_t poc[30]; int npoc;                // Test > Another node: contacts
    hx_contact_t proc[40]; int nproc;              // Trace > Add repeater
    int8_t sel[RX_HOPS_MAX], up[RX_HOPS_MAX];     // follow map: chosen place, hop it came from
    uint8_t edge[SEG_MAX][2]; int nedge;
    double pla[PTS_MAX], plo[PTS_MAX];
    lv_point_precise_t seg[SEG_MAX + SEG_HL][2], spoke[8][2];
    dh_t dh[DH_MAX]; int ndh, dh_more;            // Test: who heard it directly (rows, map, advice)
    lv_point_precise_t tline[DH_MAX][2];          // Test map: a line to each placed direct hearer
    char tips[1600];                              // Test: what to try
} pg_t;
static pg_t *P;

static lv_obj_t *g_ov, *g_sub, *g_tab[RX_TABS], *g_body[RX_TABS];
static lv_timer_t *g_tm, *g_play_tm;
static int g_cur;
static bool g_dirty[RX_TABS];
static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

// ---------------- small helpers ----------------
static lv_obj_t *plain(lv_obj_t *p, int x, int y, int w, int h) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0); lv_obj_set_style_radius(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static lv_obj_t *vlist(lv_obj_t *p, int x, int y, int w, int h) {         // a list that scrolls up and down
    lv_obj_t *o = plain(p, x, y, w, h);
    lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(o, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_AUTO);
    return o;
}
static lv_obj_t *dot(lv_obj_t *p, int cx, int cy, int d, lv_color_t c, bool hollow) {
    lv_obj_t *o = plain(p, cx - d / 2, cy - d / 2, d, d);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0); no_click(o);
    if (hollow) { lv_obj_set_style_border_width(o, 2, 0); lv_obj_set_style_border_color(o, c, 0); lv_obj_set_style_bg_color(o, C_CARD, 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0); }
    else { lv_obj_set_style_bg_color(o, c, 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0); }
    return o;
}
// LVGL's software renderer dashes only level and upright lines, so a slanted guess would come out solid. A dashed
// segment has line width 0 (LVGL draws nothing) and draws its own dashes here: a few short lines, only when redrawn.
static void dash_cb(lv_event_t *e) {
    lv_obj_t *o = lv_event_get_target_obj(e);
    int w = (int)((intptr_t)lv_event_get_user_data(e) >> 8);
    if (lv_event_get_code(e) == LV_EVENT_REFR_EXT_DRAW_SIZE) { lv_event_set_ext_draw_size(e, w); return; }
    const lv_point_precise_t *p = lv_line_get_points(o);
    if (!p || lv_line_get_point_count(o) < 2) return;
    lv_area_t a; lv_obj_get_coords(o, &a);
    float x1 = a.x1 + (float)p[0].x, y1 = a.y1 + (float)p[0].y, dx = (float)p[1].x - (float)p[0].x, dy = (float)p[1].y - (float)p[0].y;
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1) return;
    lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
    d.base.layer = lv_event_get_layer(e); d.base.obj = o;
    d.color = lv_obj_get_style_line_color(o, 0); d.width = w; d.opa = (lv_opa_t)((intptr_t)lv_event_get_user_data(e) & 0xFF);
    d.round_start = d.round_end = 1;
    float step = fmaxf(11.0f, len / 60);                  // 6 on, 5 off; never more than 60 dashes
    for (float s = 0; s < len; s += step) {
        float t0 = s / len, t1 = fminf(s + step * 6 / 11, len) / len;
        d.p1.x = (lv_value_precise_t)lroundf(x1 + dx * t0); d.p1.y = (lv_value_precise_t)lroundf(y1 + dy * t0);
        d.p2.x = (lv_value_precise_t)lroundf(x1 + dx * t1); d.p2.y = (lv_value_precise_t)lroundf(y1 + dy * t1);
        lv_draw_line(d.base.layer, &d);
    }
}
static lv_obj_t *seg(lv_obj_t *p, lv_point_precise_t *pt, lv_color_t c, int w, bool dashed, lv_opa_t opa = LV_OPA_COVER) {
    lv_obj_t *l = lv_line_create(p);
    lv_line_set_points(l, pt, 2); no_click(l);
    lv_obj_set_style_line_color(l, c, 0); lv_obj_set_style_line_width(l, dashed ? 0 : w, 0); lv_obj_set_style_line_rounded(l, true, 0);
    lv_obj_set_style_line_opa(l, opa, 0);
    if (dashed) {
        lv_obj_add_event_cb(l, dash_cb, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)(w << 8 | opa));
        lv_obj_add_event_cb(l, dash_cb, LV_EVENT_REFR_EXT_DRAW_SIZE, (void *)(intptr_t)(w << 8 | opa));
        lv_obj_refresh_ext_draw_size(l);
    }
    return l;
}
static lv_obj_t *wrap(lv_obj_t *p, const lv_font_t *f, lv_color_t c, int x, int y, int w, const char *t) {
    lv_obj_t *l = text(p, f, c, x, y, t); lv_obj_set_width(l, w); lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP); return l;
}
static lv_obj_t *row(lv_obj_t *p, int y, int w) {
    lv_obj_t *r = plain(p, 0, y, w, 46); no_click(r);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_border_color(r, C_LINE, 0);
    return r;
}
static lv_obj_t *tap_row(lv_obj_t *p, int y, int w, int h, lv_event_cb_t cb, intptr_t ud) {   // a row that opens something
    lv_obj_t *r = row(p, y, w); lv_obj_set_height(r, h);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(r, C_ACC, LV_STATE_PRESSED); lv_obj_set_style_bg_opa(r, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, (void *)ud);
    return r;
}
static lv_obj_t *chip(lv_obj_t *p, int x, int y, const char *t, lv_color_t c, bool guess) {
    lv_obj_t *b = plain(p, x, y, LV_SIZE_CONTENT, 28); no_click(b);
    lv_obj_set_style_pad_hor(b, 10, 0); lv_obj_set_style_radius(b, 4, 0);
    lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_border_color(b, c, 0);
    if (guess) { lv_obj_set_style_border_opa(b, LV_OPA_50, 0); }
    lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t);
    lv_obj_set_style_text_font(l, &hx_f14, 0); lv_obj_set_style_text_color(l, guess ? C_SOFT : C_TEXT, 0); lv_obj_center(l);
    return b;
}
static int width_of(lv_obj_t *o) { lv_obj_update_layout(o); return lv_obj_get_width(o); }
// A name from the air or a server: cleaned (control characters, broken UTF-8) and cut to one line of width w.
static lv_obj_t *ctext(lv_obj_t *p, const lv_font_t *f, lv_color_t c, int x, int y, int w, const char *s) {
    char b[RX_NAME_MAX + 32]; rg_text(b, sizeof b, s ? s : "");
    lv_obj_t *l = text(p, f, c, x, y, b[0] ? b : "?"); one_line(l, w); return l;
}
static void enable(lv_obj_t *b, bool on) {
    if (on == lv_obj_has_state(b, LV_STATE_DISABLED)) { if (on) lv_obj_remove_state(b, LV_STATE_DISABLED); else lv_obj_add_state(b, LV_STATE_DISABLED); }
}
static void btn_text(lv_obj_t *b, const char *t) { set_text_if(lv_obj_get_child(b, 0), t); }
static void hexs(char *o, size_t n, const uint8_t *b, int k) { o[0] = 0; for (int i = 0; i < k && 2 * i + 3 <= (int)n; i++) snprintf(o + 2 * i, 3, "%02X", b[i]); }
static bool zero8(const uint8_t *h) { for (int i = 0; i < 8; i++) if (h[i]) return false; return true; }
static pt_t mk_pt(bool ok, double la, double lo) { pt_t p = { ok && rx_placed(la, lo), la, lo }; return p; }
static pt_t my_pos(void) { hx_status_t st; hx_get_status(&st); return mk_pt(st.gps_fix, st.lat, st.lon); }
static pt_t contact_pt(const hx_contact_t *c) { return c ? mk_pt(c->lat || c->lon, c->lat / 1e6, c->lon / 1e6) : mk_pt(false, 0, 0); }
static double km_pt(pt_t a, pt_t b) { return a.ok && b.ok ? rx_km(a.la, a.lo, b.la, b.lo) : -1; }
static int sf_now(void) { hx_status_t st; hx_get_status(&st); return st.sf; }
static int code_hs(const rx_hop_t *h) { return h->hs >= 1 && h->hs <= 3 ? h->hs : 1; }
// A cleaned name cut to at most maxc characters, with "..." when cut (never silently, so a reader knows).
static void short_name(char *o, size_t n, const char *s, int maxc) {
    char b[RX_NAME_MAX + 8]; rg_text(b, sizeof b, s ? s : "");
    int ch = 0; size_t i = 0, cut = 0;
    for (; b[i]; i++) if (((unsigned char)b[i] & 0xC0) != 0x80) { if (ch == maxc - 1) cut = i; if (++ch > maxc) break; }
    if (ch > maxc) { while (cut && b[cut - 1] == ' ') cut--; b[cut] = 0; strlcat(b, "...", sizeof b); }   // (no "%s..." format: -Os warns it may cut)
    snprintf(o, n, "%s", b);
}
// A path code as a person reads it: the name of the first contact with it (marked "?" when several share it), or
// the code itself. 1-byte codes are always a guess (too many share one).
static void code_name(char *o, size_t n, const uint8_t *c, int hs, bool *guess, int maxc = 18) {
    int users = ui_prefix_users(c, hs);
    const hx_contact_t *hit = NULL;
    for (int i = 0; i < s_oc_n && !hit; i++) if (!memcmp(s_oc[i].pub, c, hs)) hit = &s_oc[i];
    char nm[RX_NAME_MAX + 8] = ""; if (hit) short_name(nm, sizeof nm, hit->name, maxc);
    char cd[8]; hexs(cd, sizeof cd, c, hs);
    bool g = users != 1 || hs < 2;
    if (guess) *guess = g;
    snprintf(o, n, "%s%s", nm[0] ? nm : cd, g && (users >= 2 || hs < 2) ? "?" : "");
}
static const hx_contact_t *contact_by6(const uint8_t *k) { for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, k, 6)) return &s_oc[i]; return NULL; }
static void clock_or_ago(char *o, size_t n, uint32_t t, uint32_t t_ms) {
    hx_status_t st; hx_get_status(&st);
    if (st.clock_set && t > 1700000000u) { time_t tt = t; struct tm tm; localtime_r(&tt, &tm); prefs_time(o, n, "%H:%M", &tm); }
    else if (t_ms) { char a[12]; ago(a, sizeof a, now_ms() / 1000, t_ms / 1000); snprintf(o, n, "%s ago", a); }
    else snprintf(o, n, "earlier");
}
static void my_key(uint8_t k[32]) { hx_node_pubkey(k); }

// ---------------- server requests ----------------
// One request at a time; the newest ask replaces a queued one. The tab that asked last owns the BUSY/ERROR state.
// An ask the server side refuses (in back-off after failures) is kept and tried again by the poll; with no server
// set it is dropped.
static int g_owner = -1, g_want;                  // g_want: RX_Q_* still to send
static uint8_t g_ask_hash[8]; static char g_ask_key[RX_KEY_HEX + 1], g_ask_q[32];
static uint32_t g_seq, g_res_ms, g_try_ms, g_sent_v, g_sent_ms;
// Adverts and search answers don't say which node or words they are for: one counts only if it came after the ask
// for this test / this search was taken (an older one's answer may still be the newest result). 0 = not taken yet.
static uint32_t g_adv_seq, g_find_seq;
static bool no_server(void) { return !P || P->res.state == RX_ST_NOSERVER || !P->res.host[0]; }
static bool no_wifi(void) { return P && P->res.state == RX_ST_NOWIFI; }
static bool srv_ok(void) { return !no_server() && !no_wifi(); }
static uint32_t wait_left(void) {                 // back-off seconds still to run (the snapshot's, aged)
    uint32_t el = (now_ms() - g_res_ms) / 1000;
    return P && P->res.wait_s > el ? P->res.wait_s - el : 0;
}
static bool ask_now(int kind) {
    bool ok = true;
    switch (kind) {
    case RX_Q_PACKET: ok = reach_ask_packet(g_ask_hash); break;
    case RX_Q_LINKS: ok = reach_ask_links(g_ask_key); break;
    case RX_Q_FIND: ok = reach_ask_find(g_ask_q); if (ok) g_find_seq = reach_seq(); break;
    case RX_Q_ADVERTS: ok = reach_ask_adverts(g_ask_key); if (ok) g_adv_seq = reach_seq(); break;
    }
    // taken: the server side is busy with it now. Say so in our copy too, so until the next poll copies it the tab
    // never shows the previous answer or error ("Nothing found" from the last search) as this ask's
    if (ok && P) { P->res.state = RX_ST_BUSY; P->res.kind = (uint8_t)kind; P->res.err[0] = 0; }
    return ok;
}
static void ask(int tab, int kind) {
    g_owner = tab; g_want = kind; g_try_ms = now_ms();
    if (ask_now(kind)) g_want = RX_Q_NONE;
}
static bool mine_busy(int tab) { return g_owner == tab && P && (g_want || P->res.state == RX_ST_BUSY); }
static bool mine_error(int tab) { return g_owner == tab && P && P->res.state == RX_ST_ERROR; }
// The server's error in plain words, with the back-off when a retry waits for it ("Try again in N s" is the page's).
// The server side's words are whole sentences ("...seen that packet."): the full stop goes, the page adds its own.
static void err_txt(char *o, size_t n) {
    char e[72]; rg_text(e, sizeof e, P->res.err); uint32_t w = wait_left();
    size_t L = strlen(e); while (L && e[L - 1] == '.') e[--L] = 0;
    if (g_want && w) snprintf(o, n, "%s. Trying again in %lu s", e[0] ? e : "That didn't work", (unsigned long)w);
    else snprintf(o, n, "%s", e[0] ? e : "That didn't work");
}

// ================= 1. Follow a packet =================
// asked: the server was asked about it. osel/oseli: the observer picked under Route to (its key, its row; "" = farthest)
static struct { bool on, mine, has_pk, has_s, got, nf, asked; uint8_t hash[8]; hx_pkt_t pk; rx_sent_t s; char osel[13]; int8_t oseli; } F;
static lv_obj_t *f_title, *f_sub, *f_sum, *f_layer, *f_stat, *f_retry, *f_tile[4], *f_list, *f_pick, *f_plist, *f_scale, *f_scalel, *f_note;
static lv_obj_t *f_rt, *f_rtl, *f_long1, *f_long2, *f_opick, *f_olist, *f_slider, *f_step1, *f_step2;
static int g_play_d, g_play_max;
// Route to: one report per observer (farthest first) and the picked row; observers reached by each replay step
static uint8_t f_obs[RX_REPORTS_MAX], f_at[RX_RPATH_MAX + 2]; static int f_nobs; static bool f_srv;

// Candidates for a path code from this console's own contacts (the no-server view): the first RX_CAND_MAX matches.
static void cand_from_contacts(rx_hop_t *h, const uint8_t *code, int hs) {
    memset(h, 0, sizeof *h); memcpy(h->code, code, hs); h->hs = (uint8_t)hs;
    int n = 0;
    for (int i = 0; i < s_oc_n; i++) {
        if (memcmp(s_oc[i].pub, code, hs)) continue;
        if (n < RX_CAND_MAX) {
            rx_place_t *c = &h->c[n];
            rg_text(c->name, sizeof c->name, s_oc[i].name); hexs(c->key, sizeof c->key, s_oc[i].pub, 6);
            pt_t p = contact_pt(&s_oc[i]); c->placed = p.ok; c->lat = (float)p.la; c->lon = (float)p.lo;
        }
        n++;
    }
    h->nc = (uint8_t)(n > 255 ? 255 : n); h->sure = n == 1 && hs >= 2;
}
static int hop_index(rx_follow_t *f, const uint8_t *code, int hs) {       // same code twice in a path: one hop
    for (int i = 0; i < f->nh; i++) if (f->hop[i].hs == hs && !memcmp(f->hop[i].code, code, hs)) return i;
    if (f->nh >= RX_HOPS_MAX) { f->cut = true; return -1; }
    cand_from_contacts(&f->hop[f->nh], code, hs);
    return f->nh++;
}
// The follow view from what this console heard itself, in the server's shape so one drawing serves both.
// Our own send: each repeater heard passing it on heard us directly. A heard flood packet: its path, then us.
static const rx_follow_t *local_follow(void) {
    rx_follow_t *f = &P->loc; memset(f, 0, sizeof *f); memcpy(f->hash, F.hash, 8); f->ptype = -1;
    pt_t me = my_pos();
    if (F.has_s) {
        f->ptype = (int8_t)F.s.ptype; f->flood = F.s.route <= 1;
        int n = F.s.n_by < RX_BY_MAX ? F.s.n_by : RX_BY_MAX;
        for (int i = 0; i < n && f->nr < RX_REPORTS_MAX; i++) {
            int hs = F.s.by[i].hs == 1 ? 1 : 2;
            int h = hop_index(f, F.s.by[i].code, hs); if (h < 0) break;
            rx_report_t *r = &f->r[f->nr++];
            snprintf(r->name, sizeof r->name, "This console (heard it)"); snprintf(r->key, sizeof r->key, "ME");
            r->placed = me.ok; r->lat = (float)me.la; r->lon = (float)me.lo;
            r->snr = F.s.by[i].snr4 / 4.0f; r->has_snr = F.s.by[i].snr4 != -128; r->np = 1; r->p[0] = (uint8_t)h;
        }
    } else if (F.has_pk) {
        const hx_pkt_t *p = &F.pk;
        f->ptype = (int8_t)p->ptype; f->flood = p->route <= 1;
        int hs = p->hash_size, n = (f->flood && hs >= 1 && hs <= 3 && p->path_len <= sizeof p->path) ? p->path_len / hs : 0;
        rx_report_t *r = &f->r[f->nr++];
        snprintf(r->name, sizeof r->name, "This console"); snprintf(r->key, sizeof r->key, "ME");
        r->placed = me.ok; r->lat = (float)me.la; r->lon = (float)me.lo;
        r->has_snr = !p->tx && isfinite(p->snr); r->snr = r->has_snr ? p->snr : 0;
        for (int i = 0; i < n && r->np < RX_RPATH_MAX; i++) {
            int h = hop_index(f, p->path + i * hs, hs); if (h < 0) break;
            r->p[r->np++] = (uint8_t)h;
        }
        if (f->flood && p->hops > r->np) f->cut = true;   // a direct packet's count is the route still ahead, never listed
    }
    return f;
}
static const rx_follow_t *cur_follow(void) {
    if (!P || !F.on) return NULL;
    if (F.got && !F.nf) return &P->fol;
    if (F.has_s || F.has_pk) return local_follow();
    return NULL;
}
// This console may upload what it hears to the same server: its own report isn't someone the packet reached.
static void drop_me(rx_follow_t *f) {
    uint8_t k[32]; my_key(k); char me[13]; hexs(me, sizeof me, k, 6);
    int n = 0, nr = f->nr < RX_REPORTS_MAX ? f->nr : RX_REPORTS_MAX;
    for (int i = 0; i < nr; i++) if (strcmp(f->r[i].key, me)) f->r[n++] = f->r[i];
    f->nr = (uint8_t)n;
}
// One observer can report a packet more than once (heard over several routes): it counts once. direct: among the
// reports that heard it with no repeater between.
static bool rep_seen(const rx_follow_t *f, int k, bool direct) {
    for (int j = 0; j < k; j++) if ((!direct || !f->r[j].np) && !strcmp(f->r[j].key, f->r[k].key)) return true;
    return false;
}
static int obs_count(const rx_follow_t *f) {
    int n = 0; for (int k = 0; k < f->nr && k < RX_REPORTS_MAX; k++) n += !rep_seen(f, k, false) && strcmp(f->r[k].key, "ME");
    return n;
}
static bool place_of(const rx_follow_t *f, int h, pt_t *o) {
    if (h < 0 || h >= f->nh || h >= RX_HOPS_MAX) return false;
    int s = P->sel[h]; if (s < 0 || s >= RX_CAND_MAX) return false;
    const rx_place_t *c = &f->hop[h].c[s];
    *o = mk_pt(c->placed, c->lat, c->lon); return o->ok;
}
static bool hop_guess(const rx_hop_t *h) { return !(h->sure && h->nc == 1); }
// Which place a code stands for: the only one, or the candidate nearest to where the packet just was (a guess).
static int choose(const rx_hop_t *h, pt_t near) {
    int n = h->nc < RX_CAND_MAX ? h->nc : RX_CAND_MAX, best = -1; double bd = 1e18;
    for (int i = 0; i < n; i++) {
        pt_t q = mk_pt(h->c[i].placed, h->c[i].lat, h->c[i].lon);
        if (!q.ok) continue;
        if (!near.ok) return i;
        double d = km_pt(near, q);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
// Walk every report's route (origin first) so each hop gets the hop it came from. Returns the longest route.
static int resolve(const rx_follow_t *f, pt_t org) {
    int nh = f->nh < RX_HOPS_MAX ? f->nh : RX_HOPS_MAX, nr = f->nr < RX_REPORTS_MAX ? f->nr : RX_REPORTS_MAX, depth = 0;
    for (int i = 0; i < RX_HOPS_MAX; i++) { P->sel[i] = -1; P->up[i] = -2; }
    for (int k = 0; k < nr; k++) {
        const rx_report_t *r = &f->r[k];
        int np = r->np < RX_RPATH_MAX ? r->np : RX_RPATH_MAX, prev = -1;
        for (int i = 0; i < np; i++) {
            int h = r->p[i]; if (h >= nh) break;
            if (i + 1 > depth) depth = i + 1;
            if (P->up[h] == -2) {
                pt_t near = org; if (prev >= 0) { pt_t q; if (place_of(f, prev, &q)) near = q; }
                P->up[h] = (int8_t)prev; P->sel[h] = (int8_t)choose(&f->hop[h], near);
            }
            prev = h;
        }
    }
    for (int h = 0; h < nh; h++) if (P->up[h] == -2) { P->up[h] = -1; P->sel[h] = (int8_t)choose(&f->hop[h], org); }
    return depth;
}
// Map projection: Web Mercator, the same as the map tiles, so a dot sits on its real place on the map behind it (and
// without a map the picture is the same shape). Longitudes are unwrapped around the first point so a route across 180
// degrees stays together. S = pixels round the whole world; with a map it is a whole zoom (tiles are never scaled).
// Hides the map behind a drawing when that drawing ends without having asked for it (no flicker when it asks again).
struct under_t { bool on = false; ~under_t() { if (!on) map_under_hide(); } };
typedef struct { double x0, y0, lo_ref, la0, S, mpp; int cx, cy, z; } proj_t;   // mpp: miles per pixel; z: map zoom, -1 none
static int f_zo, f_px, f_py;                       // Follow map: zoom steps and pixels moved by hand since the last fit
static double unwrap(double lo, double ref) { while (lo - ref > 180) lo -= 360; while (lo - ref < -180) lo += 360; return lo; }
static bool map_on(void) { return prefs()->rmap != 0; }
static void proj_fit(proj_t *pj, int n, int w, int h, int cx, int cy) {
    double a = 1e9, b = -1e9, c = 1e9, d = -1e9; pj->lo_ref = n ? P->plo[0] : 0;
    for (int i = 0; i < n; i++) { double x = hx_mx(unwrap(P->plo[i], pj->lo_ref)), y = hx_my(P->pla[i]); a = fmin(a, y); b = fmax(b, y); c = fmin(c, x); d = fmax(d, x); }
    if (!n) { a = b = c = d = 0.5; }
    pj->x0 = (c + d) / 2; pj->y0 = (a + b) / 2;
    pj->la0 = 180 / M_PI * atan(sinh(M_PI * (1 - 2 * pj->y0)));
    double sx = fmax(d - c, 0.02 / 360), sy = fmax(b - a, 0.02 / 360), z = log2(fmin(w / sx, h / sy) / 256);   // at least ~1 mi across
    pj->z = -1;
    if (map_on() && n && floor(z + 0.04) >= MAP_UNDER_ZMIN) {
        int top = map_under_zmax(), zi = (int)floor(z + 0.04); if (zi > top) zi = top;
        if (zi + f_zo > top) f_zo = top - zi;
        if (zi + f_zo < MAP_UNDER_ZMIN) f_zo = MAP_UNDER_ZMIN - zi;
        pj->z = zi + f_zo; z = pj->z;
    } else { if (f_zo < -4) f_zo = -4; if (f_zo > 6) f_zo = 6; z += f_zo; }
    pj->S = 256 * exp2(z); pj->mpp = hx_mi_px(pj->la0, pj->S);
    pj->cx = cx + f_px; pj->cy = cy + f_py;
}
static void proj(const proj_t *pj, double la, double lo, int *x, int *y) {
    double px = pj->cx + (hx_mx(unwrap(lo, pj->lo_ref)) - pj->x0) * pj->S, py = pj->cy + (hx_my(la) - pj->y0) * pj->S;
    *x = (int)lround(fmax(-12000, fmin(12000, px))); *y = (int)lround(fmax(-12000, fmin(12000, py)));   // far off the view: still a sane line
}
static bool add_edge(int from, int to) {                                      // from -1 = the sender; dedupe
    for (int i = 0; i < P->nedge; i++) if (P->edge[i][0] == (uint8_t)(from + 1) && P->edge[i][1] == (uint8_t)to) return false;
    if (P->nedge >= SEG_MAX) return false;
    P->edge[P->nedge][0] = (uint8_t)(from + 1); P->edge[P->nedge][1] = (uint8_t)to; P->nedge++;
    return true;
}
static void route_txt(char *o, size_t n, const rx_follow_t *f, const rx_report_t *r) {
    o[0] = 0; size_t k = 0;
    int np = r->np < RX_RPATH_MAX ? r->np : RX_RPATH_MAX;
    if (!np) { snprintf(o, n, "heard it directly"); return; }
    for (int i = 0; i < np && k + 12 < n; i++) {
        int h = r->p[i]; if (h >= f->nh || h >= RX_HOPS_MAX) break;
        char cd[8]; hexs(cd, sizeof cd, f->hop[h].code, code_hs(&f->hop[h]));
        k += snprintf(o + k, n - k, "%s%s%s", i ? " > " : "", cd, hop_guess(&f->hop[h]) ? "?" : "");
    }
}
static void tile_set(int i, const char *v) { set_text_if(lv_obj_get_child(f_tile[i], 1), v); }
static void fol_status(void);
static void play_show(int d);
static void play_stop(void) { if (g_play_tm) lv_timer_pause(g_play_tm); g_play_d = 0; }
static void line_pts(int k, int x1, int y1, int x2, int y2) {
    P->seg[k][0] = { (lv_value_precise_t)x1, (lv_value_precise_t)y1 }; P->seg[k][1] = { (lv_value_precise_t)x2, (lv_value_precise_t)y2 };
}

// a code or name on the map: on a solid patch of the card's own colour, so a line passing under it never crosses the text
static lv_obj_t *map_label(int x, int y, const char *s, lv_color_t c) {
    lv_obj_t *t = text(f_layer, &hx_mono12, c, x, y, s);
    lv_obj_set_style_bg_color(t, C_CARD, 0); lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(t, 2, 0);
    return t;
}
// A name from a fixed-size field (never trusted to end in a NUL), cleaned and cut to maxc characters.
static void field_name(char *o, size_t n, const char *s, size_t cap, int maxc) {
    char raw[RX_NAME_MAX]; size_t k = cap < sizeof raw ? cap : sizeof raw; memcpy(raw, s, k); raw[k - 1] = 0;
    short_name(o, n, raw, maxc);
}
// A repeater as a person reads it: the name of the place chosen for its code (the first one offered when none is
// placed), else the code; "?" when the code is a guess.
static void hop_name(char *o, size_t n, const rx_follow_t *f, int h, int maxc) {
    if (h < 0 || h >= f->nh || h >= RX_HOPS_MAX) { snprintf(o, n, "?"); return; }
    const rx_hop_t *hp = &f->hop[h]; int nc = hp->nc < RX_CAND_MAX ? hp->nc : RX_CAND_MAX, s = P->sel[h];
    char nm[RX_NAME_MAX + 8] = "";
    if (nc > 0) field_name(nm, sizeof nm, hp->c[s >= 0 && s < nc ? s : 0].name, RX_NAME_MAX, maxc);
    if (!nm[0]) hexs(nm, sizeof nm, hp->code, code_hs(hp));
    snprintf(o, n, "%s%s", nm, hop_guess(hp) ? "?" : "");
}
static bool is_me(const rx_report_t *r) { return !strncmp(r->key, "ME", sizeof r->key); }
static pt_t obs_pt(const rx_report_t *r) { return mk_pt(r->placed, r->lat, r->lon); }
// Route to: each observer once, by its shortest route (this console's own rows each name another repeater), farthest
// from ref first, no place last.
static void obs_list(const rx_follow_t *f, pt_t ref) {
    int nr = f->nr < RX_REPORTS_MAX ? f->nr : RX_REPORTS_MAX; double km[RX_REPORTS_MAX]; f_nobs = 0;
    for (int k = 0; k < nr; k++) {
        bool me = is_me(&f->r[k]);
        if (!me && rep_seen(f, k, false)) continue;
        int best = k;
        for (int j = k + 1; j < nr && !me; j++) if (!strncmp(f->r[j].key, f->r[k].key, sizeof f->r[k].key) && f->r[j].np < f->r[best].np) best = j;
        double d = me ? -1 : km_pt(ref, obs_pt(&f->r[best]));
        int i = f_nobs++;
        while (i > 0 && km[i - 1] < d) { f_obs[i] = f_obs[i - 1]; km[i] = km[i - 1]; i--; }
        f_obs[i] = (uint8_t)best; km[i] = d;
    }
}
static int obs_pick(const rx_follow_t *f) {      // the picked observer if it is still there, else the farthest
    int sel = -1;
    if (F.osel[0]) for (int i = 0; i < f_nobs; i++) if (!strncmp(f->r[f_obs[i]].key, F.osel, sizeof F.osel) && (sel < 0 || i == F.oseli)) sel = i;
    return sel >= 0 ? sel : f_nobs ? 0 : -1;
}
// One line under the title: only what the reports show.
static void fol_summary(char *o, size_t n, const rx_follow_t *f, bool server) {
    int nh = f->nh < RX_HOPS_MAX ? f->nh : RX_HOPS_MAX, nr = f->nr < RX_REPORTS_MAX ? f->nr : RX_REPORTS_MAX;
    if (!server) {
        if (F.has_s) {
            if (nh) snprintf(o, n, "This console heard %d repeater%s pass it on.", nh, nh == 1 ? "" : "s");
            else snprintf(o, n, "No repeater heard passing it on here yet.");
        } else {
            int np = nr ? (f->r[0].np < RX_RPATH_MAX ? f->r[0].np : RX_RPATH_MAX) : 0;
            if (!f->flood) snprintf(o, n, "It came on a set route: its path doesn't name who carried it.");
            else if (np) snprintf(o, n, "It came here over %d%s repeater%s.", np, f->cut ? "+" : "", np == 1 && !f->cut ? "" : "s");
            else snprintf(o, n, "Heard here straight from the sender.");
        }
        return;
    }
    int tot = obs_count(f);
    if (!tot) { snprintf(o, n, "No observer reported it yet."); return; }
    if (!f->flood) { snprintf(o, n, "%d observer%s reported it. A set route doesn't name who carried it.", tot, tot == 1 ? "" : "s"); return; }
    int best = -1, bn = 0;                       // the first repeater the most observers' routes start with
    for (int h = 0; h < nh; h++) {
        int c = 0;
        for (int k = 0; k < nr; k++) {
            if (is_me(&f->r[k]) || rep_seen(f, k, false)) continue;          // each observer once
            bool via = false;
            for (int j = k; j < nr && !via; j++) via = !strncmp(f->r[j].key, f->r[k].key, sizeof f->r[k].key) && f->r[j].np && f->r[j].p[0] == h;
            c += via;
        }
        if (c > bn) { bn = c; best = h; }
    }
    if (best < 0) { snprintf(o, n, "%d observer%s heard it straight from %s.", tot, tot == 1 ? "" : "s", F.mine ? "you" : "the sender"); return; }
    char nm[48]; hop_name(nm, sizeof nm, f, best, 22);
    const char *who = F.mine ? "your" : "its";
    if (tot == 1) snprintf(o, n, "The only observer got it through %s first repeater, %s.", who, nm);
    else if (bn == tot) snprintf(o, n, "All %d observers got it through %s first repeater, %s.", tot, who, nm);
    else snprintf(o, n, "%d of %d observers got it through %s first repeater, %s.", bn, tot, who, nm);
}
// Distance rings round the sender (or this console): a round step so about three fit the farthest point.
static void fol_rings(const proj_t *pj, pt_t c, int npt) {
    if (!c.ok || !(pj->S > 0)) return;
    int cx, cy; proj(pj, c.la, c.lo, &cx, &cy);
    double mpp = mi_to_unit(hx_mi_px(c.la, pj->S)), ext = 60, corner = 0;   // in the chosen unit
    for (int i = 0; i < npt && i < PTS_MAX; i++) { int x, y; proj(pj, P->pla[i], P->plo[i], &x, &y); ext = fmax(ext, hypot(x - cx, y - cy)); }
    for (int i = 0; i < 4; i++) corner = fmax(corner, hypot((i & 1 ? 578 : 0) - cx, (i & 2 ? 304 : 0) - cy));
    if (f_zo) ext = 260;                          // zoomed by hand: rings that suit what is on screen
    double want = ext * mpp / 3, p10 = pow(10, floor(log10(want))), step = p10;
    if (!isfinite(want) || want <= 0) return;
    if (want >= 5 * p10) step = 5 * p10; else if (want >= 2.5 * p10) step = 2.5 * p10; else if (want >= 2 * p10) step = 2 * p10;
    for (int k = 1, drawn = 0; k <= 12 && drawn < 6; k++) {
        double r = k * step / mpp;
        if (r > corner || r > 2000) break;
        if (r < 14) continue;
        int ri = (int)lround(r);
        lv_obj_t *o = plain(f_layer, cx - ri, cy - ri, 2 * ri, 2 * ri); no_click(o);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_border_width(o, 1, 0);
        lv_obj_set_style_border_color(o, pj->z >= 0 ? C_FAINT : C_LINE, 0); drawn++;
        char t[16]; snprintf(t, sizeof t, "%g %s", k * step, dist_unit());
        int ly = cy - ri + 2 >= 40 ? cy - ri + 2 : cy + ri - 16 <= 264 ? cy + ri - 16 : -1;
        if (ly >= 0 && cx + 4 < 540) { lv_obj_t *rl = text(f_layer, &hx_mono12, pj->z >= 0 ? C_DIM : C_MUTE, cx + 4, ly, t); no_click(rl); }
    }
}
// A card in the hop chain under Route to.
static int chain_card(int y, const char *title, const char *sub, const char *right, lv_color_t rc, bool hl) {
    lv_obj_t *c = plain(f_list, 0, y, 340, 38); no_click(c);
    lv_obj_set_style_border_width(c, 1, 0); lv_obj_set_style_border_color(c, hl ? C_GOOD : C_LINE, 0); lv_obj_set_style_radius(c, 4, 0);
    bool r = right && right[0];
    lv_obj_t *t = text(c, &hx_f16, C_TEXT, 10, 1, title); one_line(t, r ? 222 : 318);
    if (r) { lv_obj_t *l = text(c, &hx_mono12, rc, 0, 4, right); lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -8, 4); }
    lv_obj_t *s = text(c, &hx_mono12, C_DIM, 10, 20, sub); one_line(s, 318);
    return y + 38;
}
static int chain_link(int y) {
    lv_obj_t *l = plain(f_list, 18, y, 2, 6); no_click(l);
    lv_obj_set_style_bg_color(l, C_ACC, 0); lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    return y + 6;
}
// The picked observer's hops: who repeated it, each hop's length where both ends have a place, and the longest one.
// The signal at each hop isn't known here (only the observer's own), so none is shown.
static int fol_chain(const rx_follow_t *f, pt_t org, int osel, bool server) {
    char a[64], b[80], c[24], d1[16], l1[120], l2[100];
    if (osel < 0 || osel >= f_nobs) {
        text(f_list, &hx_f14, C_MUTE, 0, 6, server ? "No observer reported it." : "Nothing heard yet.");
        set_text_if(f_long1, "Longest hop: -"); set_text_if(f_long2, "No route to measure yet.");
        return 30;
    }
    const rx_report_t *r = &f->r[f_obs[osel]];
    int nh = f->nh < RX_HOPS_MAX ? f->nh : RX_HOPS_MAX, np = r->np < RX_RPATH_MAX ? r->np : RX_RPATH_MAX, y;
    char from[32];
    if (F.mine) { snprintf(b, sizeof b, "YOU \xC2\xB7 this console sent it"); snprintf(from, sizeof from, "you"); }
    else {
        a[0] = 0; if (f->has_origin) field_name(a, sizeof a, f->origin.name, sizeof f->origin.name, 26);
        snprintf(b, sizeof b, "%s \xC2\xB7 sent it", a[0] ? a : "The sender (not named)");
        from[0] = 0; if (f->has_origin) field_name(from, sizeof from, f->origin.name, sizeof f->origin.name, 18);
        if (!from[0]) snprintf(from, sizeof from, "sender");
    }
    lv_obj_t *st = text(f_list, &hx_f14, C_SOFT, 4, 2, b); one_line(st, 330); y = 22;
    pt_t pa = org; bool pok = org.ok, pg = false;
    double best = -1; char bfrom[32] = "", bto[32] = ""; bool bguess = false; int unk = 0;
    for (int i = 0; i <= np; i++) {
        bool last = i == np;
        int h = last ? -1 : r->p[i];
        if (!last && h >= nh) break;
        const rx_hop_t *hp = last ? NULL : &f->hop[h];
        bool g = hp && hop_guess(hp);
        pt_t q = mk_pt(false, 0, 0); bool qok;
        if (last) { q = is_me(r) ? my_pos() : obs_pt(r); qok = q.ok; }
        else qok = place_of(f, h, &q);
        double km = pok && qok ? km_pt(pa, q) : -1;
        c[0] = 0;
        if (km >= 0) { rx_dist(d1, sizeof d1, km, !prefs()->km, false); snprintf(c, sizeof c, "%s hop%s", d1, g || pg ? "?" : ""); } else unk++;
        char nm[32];
        if (last) {
            if (is_me(r)) snprintf(a, sizeof a, "This console"); else field_name(a, sizeof a, r->name, sizeof r->name, 26);
            if (!a[0]) snprintf(a, sizeof a, "?");
            snprintf(nm, sizeof nm, "%s", is_me(r) ? "this console" : "");
            if (!nm[0]) field_name(nm, sizeof nm, r->name, sizeof r->name, 18);
            char s[24] = ""; if (r->has_snr && isfinite(r->snr) && fabsf(r->snr) < 100) snprintf(s, sizeof s, " at %+.1f dB", r->snr);
            snprintf(b, sizeof b, "%s%s", is_me(r) ? "this console \xC2\xB7 heard it" : "observer \xC2\xB7 reported it", s);
        } else {
            hop_name(a, sizeof a, f, h, 26); hop_name(nm, sizeof nm, f, h, 18);
            char cd[8]; hexs(cd, sizeof cd, hp->code, code_hs(hp));
            if (!hp->nc) snprintf(b, sizeof b, "%s \xC2\xB7 repeated it \xC2\xB7 repeater not known", cd);
            else if (hp->nc > 1) snprintf(b, sizeof b, "%s? \xC2\xB7 repeated it \xC2\xB7 %u share the code", cd, (unsigned)hp->nc);
            else if (g) snprintf(b, sizeof b, "%s? \xC2\xB7 repeated it \xC2\xB7 short code, likely", cd);
            else snprintf(b, sizeof b, "%s \xC2\xB7 repeated it", cd);
        }
        if (km > best) { best = km; snprintf(bfrom, sizeof bfrom, "%s", from); snprintf(bto, sizeof bto, "%s", nm); bguess = g || pg; }
        y = chain_link(y); y = chain_card(y, a, b, c, g || pg ? C_SOFT : C_TEXT, last);
        snprintf(from, sizeof from, "%s", nm); pa = q; pok = qok; pg = g;
    }
    if (best >= 0) {
        rx_dist(d1, sizeof d1, best, !prefs()->km, false);
        snprintf(l1, sizeof l1, "%s: %s%s", unk ? "Longest placed hop" : "Longest hop", d1, bguess ? ", likely" : "");
        snprintf(l2, sizeof l2, "%s \xE2\x86\x92 %s", bfrom, bto);
    } else { snprintf(l1, sizeof l1, "Longest hop: unknown"); snprintf(l2, sizeof l2, "No hop on this route has both ends placed."); }
    set_text_if(f_long1, l1); set_text_if(f_long2, l2);
    return y;
}
// Route to's picker rows (only while it is open): name, distance, the signal at the observer
static void orow_cb(lv_event_t *e);
static void opick_rows(const rx_follow_t *f, pt_t ref, int osel) {
    lv_obj_clean(f_olist);
    char a[64], t[48], d1[16];
    for (int i = 0; i < f_nobs; i++) {
        const rx_report_t *r = &f->r[f_obs[i]];
        lv_obj_t *w = tap_row(f_olist, i * 48, 334, 46, orow_cb, i);
        if (is_me(r)) { char h[40]; hop_name(h, sizeof h, f, r->np ? r->p[0] : -1, 14); snprintf(a, sizeof a, "This console%s%s", F.mine && r->np ? " \xC2\xB7 via " : "", F.mine && r->np ? h : ""); }
        else field_name(a, sizeof a, r->name, sizeof r->name, 30);
        lv_obj_t *l = text(w, &hx_f16, i == osel ? C_ACC : C_TEXT, 6, 3, a[0] ? a : "?"); one_line(l, 230);
        double km = is_me(r) ? -1 : km_pt(ref, obs_pt(r));
        if (km >= 0) { rx_dist(d1, sizeof d1, km, !prefs()->km, false); lv_obj_t *k = text(w, &hx_mono12, C_SOFT, 0, 6, d1); lv_obj_align(k, LV_ALIGN_TOP_RIGHT, -6, 6); }
        int np = r->np < RX_RPATH_MAX ? r->np : RX_RPATH_MAX;
        char s[20] = "no SNR"; if (r->has_snr && isfinite(r->snr) && fabsf(r->snr) < 100) snprintf(s, sizeof s, "%+.1f dB", r->snr);
        if (np) snprintf(t, sizeof t, "%s \xC2\xB7 %d hop%s", s, np, np == 1 ? "" : "s"); else snprintf(t, sizeof t, "%s \xC2\xB7 heard it directly", s);
        lv_obj_t *u = text(w, &hx_mono12, C_DIM, 6, 25, t); one_line(u, 320);
    }
}
// Follow map: + and - zoom a step, the third button fits everything again, the fourth shows or hides the map.
static lv_obj_t *f_mb[4], *f_credit, *f_legend; static bool f_drag;
static void fol_map_ui(bool mapped, bool any) {
    for (int i = 0; i < 3; i++) show_if(f_mb[i], any);
    lv_obj_set_style_border_color(f_mb[3], map_on() ? C_ACC : C_LINE, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(f_mb[3], 0), map_on() ? C_ACC : C_DIM, 0);
    show_if(f_credit, mapped);
    if (mapped) { set_text_if(f_credit, map_credit()); lv_obj_align(f_credit, LV_ALIGN_TOP_RIGHT, -4, 314); }
    lv_opa_t o = mapped ? LV_OPA_80 : LV_OPA_TRANSP;             // text over the map gets a patch of the card's colour
    if (lv_obj_get_style_bg_opa(f_legend, 0) != o) { lv_obj_set_style_bg_opa(f_legend, o, 0); lv_obj_set_style_bg_opa(f_note, o, 0); }
}
static void fol_draw(void);
static void map_toggle(void) {
    prefs_save("rmap", &prefs_mut()->rmap, map_on() ? 0 : 1);
    if (map_on() && !prefs()->maps) toast("Map on. Downloads are off in Settings > Options, so only saved parts show");
}
static void mbtn_cb(lv_event_t *e) {
    if (!P) return;
    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case 0: if (f_zo < 12) { f_zo++; f_px *= 2; f_py *= 2; } break;
    case 1: if (f_zo > -12) { f_zo--; f_px /= 2; f_py /= 2; } break;
    case 2: f_zo = f_px = f_py = 0; break;
    default: map_toggle(); f_zo = f_px = f_py = 0; break;
    }
    fol_draw();
}
// Dragging moves what is already drawn (lines, dots, names and the tiles); it is drawn afresh once the finger lifts.
static void fdrag_cb(lv_event_t *e) {
    if (!P) return;
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) { f_drag = false; return; }
    if (c == LV_EVENT_PRESSING) {
        lv_point_t v; lv_indev_get_vect(lv_indev_active(), &v);
        if ((!v.x && !v.y) || !F.on || !lv_obj_get_child_count(f_layer)) return;
        f_drag = true; f_px += v.x; f_py += v.y;
        lv_obj_invalidate(f_layer);
        for (uint32_t i = 0; i < lv_obj_get_child_count(f_layer); i++) { lv_obj_t *o = lv_obj_get_child(f_layer, (int32_t)i); lv_obj_set_pos(o, lv_obj_get_style_x(o, 0) + v.x, lv_obj_get_style_y(o, 0) + v.y); }
        map_under_pan(v.x, v.y);
        return;
    }
    if (f_drag) { f_drag = false; fol_draw(); }
}
static void fol_draw(void) {
    if (!P) return;
    play_stop();
    lv_obj_clean(f_layer); lv_obj_clean(f_list);
    const rx_follow_t *f = cur_follow();
    char t[160], h[20];
    hexs(h, sizeof h, F.hash, 8);
    if (!F.on) { set_text_if(f_title, "No packet picked"); set_text_if(f_sub, "Tap Pick packet"); }
    else {
        int pt = F.has_s ? F.s.ptype : F.has_pk ? F.pk.ptype : f && f->ptype >= 0 ? f->ptype : -1;
        char what[32] = ""; if (F.has_s) rg_text(what, sizeof what, F.s.what);
        if (what[0]) snprintf(t, sizeof t, "%s", what);
        else snprintf(t, sizeof t, "%s%s", pt >= 0 ? ptype_name((uint8_t)pt) : "PACKET", F.has_pk && !F.mine ? " \xC2\xB7 heard here" : "");
        set_text_if(f_title, t);
        char w[24] = "-";
        if (F.has_s) clock_or_ago(w, sizeof w, F.s.t, F.s.t_ms); else if (F.has_pk) clock_or_ago(w, sizeof w, 0, F.pk.t_ms);
        snprintf(t, sizeof t, "%s %s \xC2\xB7 %s", F.mine ? "you sent it" : "heard", w, zero8(F.hash) ? "no hash kept" : h);
        set_text_if(f_sub, t);
    }
    fol_status();
    if (!f) {
        for (int i = 0; i < 4; i++) tile_set(i, "-");
        set_text_if(f_note, ""); set_text_if(f_sum, ""); show_if(f_scale, false); show_if(f_scalel, false);
        f_nobs = 0; g_play_max = 0; memset(f_at, 0, sizeof f_at); play_show(0);
        set_text_if(f_rtl, "No observer yet"); enable(f_rt, false); lv_obj_add_flag(f_opick, LV_OBJ_FLAG_HIDDEN);
        text(f_list, &hx_f14, C_MUTE, 0, 6, F.on ? "Nothing heard yet." : "Pick a packet to see who heard it.");
        set_text_if(f_long1, "Longest hop: -"); set_text_if(f_long2, "No route to measure yet.");
        map_under_hide(); fol_map_ui(false, false);
        return;
    }
    pt_t me = my_pos(), org = F.mine ? me : f->has_origin ? mk_pt(f->origin.placed, f->origin.lat, f->origin.lon) : mk_pt(false, 0, 0);
    int depth = resolve(f, org);
    int nh = f->nh < RX_HOPS_MAX ? f->nh : RX_HOPS_MAX, nr = f->nr < RX_REPORTS_MAX ? f->nr : RX_REPORTS_MAX;
    bool server = F.got && !F.nf; f_srv = server;
    pt_t ref = org.ok ? org : me;
    obs_list(f, ref);
    int osel = obs_pick(f);
    const rx_report_t *sr = osel >= 0 ? &f->r[f_obs[osel]] : NULL;
    fol_summary(t, sizeof t, f, server); set_text_if(f_sum, t);
    // fit every known place: the sender, the chosen repeater places, the observers, this console
    int n = 0;
    if (org.ok) { P->pla[n] = org.la; P->plo[n++] = org.lo; }
    for (int i = 0; i < nh; i++) { pt_t q; if (place_of(f, i, &q)) { P->pla[n] = q.la; P->plo[n++] = q.lo; } }
    for (int i = 0; i < nr && n < PTS_MAX - 1; i++) { pt_t q = obs_pt(&f->r[i]); if (q.ok) { P->pla[n] = q.la; P->plo[n++] = q.lo; } }
    if (me.ok && n < PTS_MAX) { P->pla[n] = me.la; P->plo[n++] = me.lo; }
    proj_t pj; proj_fit(&pj, n, 480, 196, 262, 154);        // clear of the map buttons on the right
    bool mapped = pj.z >= 0 && map_under_show(0, pj.la0, 360 * pj.x0 - 180, pj.z, pj.cx, pj.cy);
    if (!mapped) map_under_hide();
    fol_map_ui(mapped, n > 0);
    fol_rings(&pj, ref, n);
    bool rings = lv_obj_get_child_count(f_layer) > 0;
    int base = (int)lv_obj_get_child_count(f_layer);
    // lines: every step a report really showed (solid when both ends name one repeater, dashed when either is a guess)
    P->nedge = 0; int ns = 0, unplaced = 0, unobs = 0;
    for (int k = 0; k < nr; k++) {
        const rx_report_t *r = &f->r[k];
        int np = r->np < RX_RPATH_MAX ? r->np : RX_RPATH_MAX;
        for (int i = 0; i < np; i++) {
            int to = r->p[i], from = i ? r->p[i - 1] : -1;
            if (to >= nh || from >= nh || !add_edge(from, to)) continue;
            pt_t a = org, b; bool okb = place_of(f, to, &b), oka = from < 0 ? org.ok : place_of(f, from, &a);
            if (!oka || !okb || ns >= SEG_MAX) continue;
            int x1, y1, x2, y2; proj(&pj, a.la, a.lo, &x1, &y1); proj(&pj, b.la, b.lo, &x2, &y2);
            line_pts(ns, x1, y1, x2, y2);
            lv_obj_t *l = seg(f_layer, P->seg[ns++], C_ACC, 3, hop_guess(&f->hop[to]) || (from >= 0 && hop_guess(&f->hop[from])));
            lv_obj_set_user_data(l, (void *)(intptr_t)(i + 1));
        }
    }
    for (int k = 0; k < nr && ns < SEG_MAX; k++) {                               // observers hang off the last repeater
        const rx_report_t *r = &f->r[k];
        if (F.mine && is_me(r)) continue;                                        // our own echo: the route line says it
        int np = r->np < RX_RPATH_MAX ? r->np : RX_RPATH_MAX, last = np ? r->p[np - 1] : -1;
        pt_t a = org, b = obs_pt(r);
        bool oka = last < 0 ? org.ok : place_of(f, last, &a);
        if (!oka || !b.ok || last >= nh) continue;
        int x1, y1, x2, y2; proj(&pj, a.la, a.lo, &x1, &y1); proj(&pj, b.la, b.lo, &x2, &y2);
        line_pts(ns, x1, y1, x2, y2);
        lv_obj_t *l = seg(f_layer, P->seg[ns++], C_GOOD, 1, last >= 0 && hop_guess(&f->hop[last]), LV_OPA_60);   // from a guess: a guess
        lv_obj_set_user_data(l, (void *)(intptr_t)(np + 1));
    }
    // the picked observer's route again, bright and on top (its own SEG_HL slots: never crowded out)
    int nl = ns; uint32_t onroute = 0;
    if (sr) {
        int np = sr->np < RX_RPATH_MAX ? sr->np : RX_RPATH_MAX, k = SEG_MAX; pt_t a = org; bool oka = org.ok, ga = false;
        for (int i = 0; i <= np && k < SEG_MAX + SEG_HL; i++) {
            bool last = i == np; int to = last ? -1 : sr->p[i];
            if (!last && to >= nh) break;
            if (last && F.mine && is_me(sr)) break;
            pt_t b = mk_pt(false, 0, 0); bool okb = last ? (b = obs_pt(sr)).ok : place_of(f, to, &b), g = !last && hop_guess(&f->hop[to]);
            if (!last) onroute |= 1u << to;
            if (oka && okb) {
                int x1, y1, x2, y2; proj(&pj, a.la, a.lo, &x1, &y1); proj(&pj, b.la, b.lo, &x2, &y2);
                line_pts(k, x1, y1, x2, y2);
                lv_obj_t *l = seg(f_layer, P->seg[k++], C_GOOD, last ? 2 : 4, g || ga); nl++;
                lv_obj_set_user_data(l, (void *)(intptr_t)(i + 1));
            }
            a = b; oka = okb; ga = g;
        }
    }
    g_play_max = depth + 1;
    for (int k = 0; k < nr; k++) {
        if (is_me(&f->r[k])) continue;                                           // this console is the YOU dot
        pt_t b = obs_pt(&f->r[k]); if (!b.ok) { unobs++; continue; }
        int x, y; proj(&pj, b.la, b.lo, &x, &y);
        if (sr && !strncmp(f->r[k].key, sr->key, sizeof sr->key)) dot(f_layer, x, y, 20, C_GOOD, true);
        lv_obj_t *d = dot(f_layer, x, y, 10, C_GOOD, false); lv_obj_set_style_radius(d, 2, 0);
    }
    // code labels: one is left out where it would sit on a label already placed (YOU and FROM go first)
    lv_area_t lab[24]; int nlab = 0; lv_obj_t *labo[RX_HOPS_MAX + 24]; int nlo = 0;
    const int LABO = (int)(sizeof labo / sizeof labo[0]);
    if (me.ok) { int x, y; proj(&pj, me.la, me.lo, &x, &y); lab[nlab++] = { x + 12, y - 8, x + 42, y + 8 }; }
    if (org.ok && !F.mine && nlab < 24) { int x, y; proj(&pj, org.la, org.lo, &x, &y); lab[nlab++] = { x + 12, y - 8, x + 50, y + 8 }; }
    int16_t hx[RX_HOPS_MAX], hy[RX_HOPS_MAX]; bool hon[RX_HOPS_MAX];         // repeater dots, so no code sits on one
    for (int i = 0; i < nh; i++) { pt_t q; int x = 0, y = 0; hon[i] = place_of(f, i, &q); if (hon[i]) proj(&pj, q.la, q.lo, &x, &y); hx[i] = (int16_t)x; hy[i] = (int16_t)y; }
    for (int i = 0; i < nh; i++) {
        if (!hon[i]) { unplaced++; continue; }
        int x = hx[i], y = hy[i];
        bool g = hop_guess(&f->hop[i]);
        dot(f_layer, x, y, 14, (onroute >> i) & 1 ? C_GOOD : C_ACC, g);
        char cd[12]; hexs(cd, sizeof cd, f->hop[i].code, code_hs(&f->hop[i])); if (g) strcat(cd, "?");
        int lw = 2 + 8 * (int)strlen(cd), lx = x + 8 + lw > 576 ? x - 8 - lw : x + 8;   // at the right edge: on the left
        lv_area_t r = { lx, y - 21, lx + lw, y - 5 };
        bool clash = nlab >= 24;
        for (int k = 0; k < nlab && !clash; k++) clash = r.x1 <= lab[k].x2 && r.x2 >= lab[k].x1 && r.y1 <= lab[k].y2 && r.y2 >= lab[k].y1;
        for (int k = 0; k < nh && !clash; k++) clash = k != i && hon[k] && r.x1 <= hx[k] + 7 && r.x2 >= hx[k] - 7 && r.y1 <= hy[k] + 7 && r.y2 >= hy[k] - 7;
        if (clash) continue;
        lab[nlab++] = r;
        lv_obj_t *t2 = map_label(lx, y - 20, cd, g ? C_SOFT : C_TEXT);
        if (nlo < LABO) labo[nlo++] = t2;
    }
    if (sr) {                                                                    // the picked route's hops, numbered
        int np = sr->np < RX_RPATH_MAX ? sr->np : RX_RPATH_MAX; uint32_t done = 0;
        for (int i = 0; i < np; i++) {
            int to = sr->p[i]; if (to >= nh) break;
            if (!hon[to] || ((done >> to) & 1)) continue;
            done |= 1u << to;
            char nb[4]; snprintf(nb, sizeof nb, "%d", i + 1);
            lv_obj_t *t2 = map_label(hx[to] - 4, hy[to] + 8, nb, C_GOOD);
            if (nlo < LABO) labo[nlo++] = t2;
        }
    }
    if (org.ok && !F.mine) { int x, y; proj(&pj, org.la, org.lo, &x, &y); dot(f_layer, x, y, 18, C_MINE, true); lv_obj_t *t2 = map_label(x + 12, y - 6, "FROM", C_TEXT); if (nlo < LABO) labo[nlo++] = t2; }
    if (me.ok) { int x, y; proj(&pj, me.la, me.lo, &x, &y); dot(f_layer, x, y, 18, C_TEXT, false); lv_obj_t *t2 = map_label(x + 12, y - 6, "YOU", C_TEXT); if (nlo < LABO) labo[nlo++] = t2; }
    // names go right above the lines and under every dot: a line never crosses a name, and a name's patch never hides a dot
    for (int i = 0; i < nlo; i++) lv_obj_move_to_index(labo[i], base + nl);
    if (!n) text(f_layer, &hx_f16, C_MUTE, 110, 140, "No positions known: nothing to place on the map.");
    // with no rings (no centre known), a scale bar: a round distance about 100 px long
    double mpp = mi_to_unit(pj.mpp), want = 100 * mpp, p10 = pow(10, floor(log10(want))), nice = p10;
    if (want >= 5 * p10) nice = 5 * p10; else if (want >= 2 * p10) nice = 2 * p10;
    int bw = (int)lround(nice / mpp); if (bw < 4) bw = 4; if (bw > 200) bw = 200;
    lv_obj_set_width(f_scale, bw); lv_obj_set_x(f_scale, 578 - bw);
    snprintf(t, sizeof t, nice < 1 ? "%.1f %s" : "%.0f %s", nice, dist_unit()); set_text_if(f_scalel, t);
    lv_obj_align_to(f_scalel, f_scale, LV_ALIGN_OUT_TOP_RIGHT, 0, -2);
    show_if(f_scale, n > 0 && !rings); show_if(f_scalel, n > 0 && !rings);
    // numbers, always "at least"; farthest from the sender (or this console when the sender isn't known)
    double far = -1;
    for (int k = 0; k < nr; k++) if (!is_me(&f->r[k])) far = fmax(far, km_pt(ref, obs_pt(&f->r[k])));
    for (int i = 0; i < nh; i++) { pt_t q; if (!hop_guess(&f->hop[i]) && place_of(f, i, &q)) far = fmax(far, km_pt(ref, q)); }
    rx_atleast(t, sizeof t, (unsigned)nh, true); tile_set(0, t);
    if (server) rx_atleast(t, sizeof t, (unsigned)obs_count(f), true); else snprintf(t, sizeof t, "-"); tile_set(1, t);
    rx_atleast(t, sizeof t, (unsigned)depth, true); tile_set(2, t);
    rx_dist(t, sizeof t, far, !prefs()->km, true); tile_set(3, t);
    t[0] = 0;
    if (unplaced || unobs) snprintf(t, sizeof t, "Not on the map (no position): %d repeater%s, %d observer%s", unplaced, unplaced == 1 ? "" : "s", unobs, unobs == 1 ? "" : "s");
    set_text_if(f_note, t);
    // replay: observers reached by each step (an observer counts once, at its shortest route)
    memset(f_at, 0, sizeof f_at);
    for (int k = 0; k < nr; k++) {
        if (is_me(&f->r[k]) || rep_seen(f, k, false)) continue;
        int m = RX_RPATH_MAX;
        for (int j = k; j < nr; j++) if (!strncmp(f->r[j].key, f->r[k].key, sizeof f->r[k].key)) m = f->r[j].np < m ? f->r[j].np : m;
        for (int d = m + 1; d <= g_play_max && d < (int)sizeof f_at; d++) if (f_at[d] < 255) f_at[d]++;
    }
    play_show(g_play_max);
    // Route to: the picked observer and its hop chain
    if (sr) {
        char a[64], d1[16], s[16] = "";
        if (is_me(sr)) { char hn[24]; hop_name(hn, sizeof hn, f, sr->np ? sr->p[0] : -1, 12); snprintf(a, sizeof a, "This console%s%s", F.mine && sr->np ? " \xC2\xB7 via " : "", F.mine && sr->np ? hn : ""); }
        else field_name(a, sizeof a, sr->name, sizeof sr->name, 22);
        double km = is_me(sr) ? -1 : km_pt(ref, obs_pt(sr));
        if (km >= 0) { rx_dist(d1, sizeof d1, km, !prefs()->km, false); } else snprintf(d1, sizeof d1, "%s", is_me(sr) ? "" : "no place");
        if (sr->has_snr && isfinite(sr->snr) && fabsf(sr->snr) < 100) snprintf(s, sizeof s, "%+.1f dB", sr->snr);
        snprintf(t, sizeof t, "%s%s%s%s%s", a, d1[0] ? " \xC2\xB7 " : "", d1, s[0] ? " \xC2\xB7 " : "", s);
        set_text_if(f_rtl, t);
    } else set_text_if(f_rtl, server ? "No observer reported it" : "Nothing heard yet");
    enable(f_rt, f_nobs > 1);
    int cy = fol_chain(f, org, osel, server);
    if (f->cut) { lv_obj_t *l = text(f_list, &hx_f14, C_MUTE, 0, cy + 8, "+ more than shown: the list was cut"); one_line(l, 330); }
    if (f_nobs > 1 && !lv_obj_has_flag(f_opick, LV_OBJ_FLAG_HIDDEN)) opick_rows(f, ref, osel); else lv_obj_add_flag(f_opick, LV_OBJ_FLAG_HIDDEN);
}
static void fol_status(void) {
    char m[200]; const char *host = P ? P->res.host : "";
    bool retry = false;
    if (!F.on) snprintf(m, sizeof m, "Pick a packet: one this console sent, or one it heard.");
    else if (zero8(F.hash)) snprintf(m, sizeof m, "No packet hash was kept, so only what this console heard is shown.");
    else if (no_server()) snprintf(m, sizeof m, "No server set: only what this console heard. Set one on the Region page.");
    else if (no_wifi()) snprintf(m, sizeof m, "No Wi-Fi: only what this console heard. Asks again when it's back.");
    else if (F.got && !F.nf) {
        char w[24], iso[41]; int64_t ut; snprintf(iso, sizeof iso, "%.23s", P->fol.when);
        if (rg_iso(iso, &ut)) { time_t tt = (time_t)ut; struct tm tm; localtime_r(&tt, &tm); prefs_time(w, sizeof w, "%H:%M:%S", &tm); }   // the server's UTC, as this console's clock shows it
        else {
        rg_text(w, sizeof w, P->fol.when);
        char *c = strrchr(w, 'T'); if (!c) c = strrchr(w, ' '); if (c && strchr(c, ':')) memmove(w, c + 1, strlen(c));   // the time is enough
        if (strlen(w) > 8) { int k = 8; while (k && ((uint8_t)w[k] & 0xC0) == 0x80) k--; w[k] = 0; }   // never mid-character
        }
        if (!P->fol.flood) snprintf(m, sizeof m, "Sent along a set route, so it doesn't list who carried it: only its observers. From %s.", host);
        else snprintf(m, sizeof m, "Dashed = likely (shared code)%s%s. From %s.", w[0] ? ", first seen " : "", w, host); }   // time first: a long host is cut, not it
    else if (F.got) { snprintf(m, sizeof m, "%s has no reports of it (yet): what this console heard.", host); retry = true; }
    else if (mine_error(0)) {
        char e[120]; err_txt(e, sizeof e); uint32_t w = wait_left();
        if (w && !g_want) snprintf(m, sizeof m, "%s. Showing what this console heard. Try again in %lu s.", e, (unsigned long)w);
        else snprintf(m, sizeof m, "%s. Showing what this console heard.", e);
        retry = !g_want;
    } else if (F.asked && !mine_busy(0)) {         // another tab's ask took the server before ours was answered
        snprintf(m, sizeof m, "Showing what this console heard. Try again to ask %s.", host); retry = true;
    } else snprintf(m, sizeof m, "Asking %s about this packet...", host);
    set_text_if(f_stat, m);
    show_if(f_retry, retry); if (retry) enable(f_retry, !wait_left());
}
static void fol_ask(void) {
    if (!F.on || zero8(F.hash) || !srv_ok()) return;
    memcpy(g_ask_hash, F.hash, 8); F.asked = true; ask(0, RX_Q_PACKET);
}
static void fol_start(void) { f_zo = f_px = f_py = 0; F.got = F.nf = false; fol_ask(); fol_draw(); }
static void fol_from_sent(const rx_sent_t *s) {
    memset(&F, 0, sizeof F); F.on = F.mine = F.has_s = true; F.s = *s; memcpy(F.hash, s->hash, 8);
}
static void fol_from_pkt(const hx_pkt_t *p) {
    memset(&F, 0, sizeof F); F.on = F.has_pk = true; F.mine = p->tx; F.pk = *p; memcpy(F.hash, p->hash, 8);
    if (p->tx && !zero8(p->hash) && P) for (int i = 0; i < P->ns; i++) if (!memcmp(P->sent[i].hash, p->hash, 8)) { fol_from_sent(&P->sent[i]); break; }
}
// replay: the route lines appear one step at a time (a few objects shown per tick, no per-frame redraw); the scrubber
// shows and sets the step
static void play_show(int d) {
    if (d < 0) d = 0;
    if (d > g_play_max) d = g_play_max;
    uint32_t n = lv_obj_get_child_count(f_layer);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *o = lv_obj_get_child(f_layer, (int32_t)i);
        if (lv_obj_check_type(o, &lv_line_class)) show_if(o, (intptr_t)lv_obj_get_user_data(o) <= d);
    }
    lv_slider_set_range(f_slider, 0, g_play_max > 0 ? g_play_max : 1);
    lv_slider_set_value(f_slider, d, LV_ANIM_OFF);
    int depth = g_play_max - 1, ob = d < (int)sizeof f_at ? f_at[d] : 0;
    char t[40];
    if (g_play_max <= 0) snprintf(t, sizeof t, "-");
    else if (d == 0) snprintf(t, sizeof t, "sent");
    else if (depth <= 0) snprintf(t, sizeof t, "heard directly");
    else if (d <= depth) snprintf(t, sizeof t, "hop %d of %d", d, depth);
    else snprintf(t, sizeof t, "all %d hop%s", depth, depth == 1 ? "" : "s");
    set_text_if(f_step1, t);
    snprintf(t, sizeof t, "%d observer%s", ob, ob == 1 ? "" : "s"); set_text_if(f_step2, g_play_max > 0 && f_srv ? t : "");
}
static void play_cb(lv_timer_t *) {
    if (!P) return;
    g_play_d++; play_show(g_play_d);
    if (g_play_d >= g_play_max) play_stop();
}
static void play_btn_cb(lv_event_t *) {
    if (!P || g_play_max <= 0) return;
    if (!g_play_tm) g_play_tm = lv_timer_create(play_cb, 600, NULL);
    g_play_d = 0; play_show(0); lv_timer_resume(g_play_tm);
}
static void scrub_cb(lv_event_t *) {
    if (!P) return;
    if (g_play_tm) lv_timer_pause(g_play_tm);
    g_play_d = (int)lv_slider_get_value(f_slider); play_show(g_play_d);
}
// Route to picker: a list over the hop chain, filled from the drawing (fol_draw) so rows always match f_obs
static void orow_cb(lv_event_t *e) {
    intptr_t i = (intptr_t)lv_event_get_user_data(e);
    const rx_follow_t *f = cur_follow();
    lv_obj_add_flag(f_opick, LV_OBJ_FLAG_HIDDEN);
    if (!f || i < 0 || i >= f_nobs || f_obs[i] >= f->nr || f_obs[i] >= RX_REPORTS_MAX) return;
    snprintf(F.osel, sizeof F.osel, "%.12s", f->r[f_obs[i]].key); F.oseli = (int8_t)i;
    fol_draw();
}
static void rt_cb(lv_event_t *) {
    if (!P) return;
    if (!lv_obj_has_flag(f_opick, LV_OBJ_FLAG_HIDDEN)) { lv_obj_add_flag(f_opick, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_remove_flag(f_opick, LV_OBJ_FLAG_HIDDEN); fol_draw(); lv_obj_scroll_to_y(f_olist, 0, LV_ANIM_OFF);
}
// packet picker: this console's sent log, then recently heard packets
static void pick_close(void) { lv_obj_clean(f_plist); lv_obj_add_flag(f_pick, LV_OBJ_FLAG_HIDDEN); }
static void pick_row_cb(lv_event_t *e) {
    intptr_t i = (intptr_t)lv_event_get_user_data(e);
    if (!P) return;
    if (i < 1000) { if (i >= 0 && i < P->nps) fol_from_sent(&P->psent[i]); }
    else if (i - 1000 < P->nppk) fol_from_pkt(&P->ppk[i - 1000]);
    pick_close(); fol_start();
}
static void pick_open_cb(lv_event_t *) {
    if (!P) return;
    P->npk = hx_get_packets(P->pk, HX_PKT_HIST);
    if (P->npk < 0) P->npk = 0;
    P->nps = P->ns; memcpy(P->psent, P->sent, sizeof P->psent); P->nppk = 0;
    lv_obj_clean(f_plist);
    int y = 0; char t[96], w[24];
    hud_label(f_plist, 0, y, "SENT BY THIS CONSOLE"); y += 28;
    for (int i = 0; i < P->nps; i++, y += 48) {
        const rx_sent_t *s = &P->psent[i];
        lv_obj_t *r = tap_row(f_plist, y, 560, 46, pick_row_cb, i);
        clock_or_ago(w, sizeof w, s->t, s->t_ms); lv_obj_t *a = text(r, &hx_mono14, C_TEXT, 4, 13, w); one_line(a, 100);
        ctext(r, &hx_f16, C_TEXT, 110, 11, 290, s->what);
        if (s->n_by) snprintf(t, sizeof t, "picked up by %u+", s->n_by); else snprintf(t, sizeof t, "no echo heard");
        text(r, &hx_mono12, C_DIM, 410, 15, t);
    }
    if (!P->nps) { text(f_plist, &hx_f14, C_MUTE, 0, y, "Nothing sent yet."); y += 30; }
    hud_label(f_plist, 0, y + 6, "HEARD RECENTLY"); y += 34;
    int shown = 0;
    for (int i = 0; i < P->npk && shown < 20; i++) {
        if (P->pk[i].tx) continue;
        const hx_pkt_t *p = &P->ppk[shown]; P->ppk[shown] = P->pk[i]; P->nppk = shown + 1;
        lv_obj_t *r = tap_row(f_plist, y, 560, 46, pick_row_cb, 1000 + shown); y += 48; shown++;
        clock_or_ago(w, sizeof w, 0, p->t_ms); lv_obj_t *a = text(r, &hx_mono14, C_TEXT, 4, 13, w); one_line(a, 100);
        text(r, &hx_f16, C_TEXT, 110, 11, ptype_name(p->ptype));
        snprintf(t, sizeof t, "%s \xC2\xB7 %u hop%s%s", p->route <= 1 ? "flood" : "direct", p->hops, p->hops == 1 ? "" : "s", zero8(p->hash) ? " \xC2\xB7 no hash" : "");
        text(r, &hx_mono12, C_DIM, 260, 15, t);
    }
    if (!shown) text(f_plist, &hx_f14, C_MUTE, 0, y, "Nothing heard yet.");
    lv_obj_remove_flag(f_pick, LV_OBJ_FLAG_HIDDEN); lv_obj_scroll_to_y(f_plist, 0, LV_ANIM_OFF);
}
static lv_obj_t *tile(lv_obj_t *p, int x, int y, int w, const char *cap) {
    lv_obj_t *c = hud_card(p, x, y, w, 58, NULL, true); lv_obj_set_style_pad_all(c, 7, 0);
    lv_obj_t *k = text(c, &hx_mono12, C_DIM, 2, -1, cap); one_line(k, w - 18);
    lv_obj_t *v = text(c, &hx_ox24, C_ACC, 2, 13, "-"); one_line(v, w - 18);
    return c;
}
static void build_follow(lv_obj_t *b) {
    // left: the packet, a one-line summary and the map; under it the replay
    lv_obj_t *m = hud_card(b, 20, 0, 600, 392, NULL, true);
    f_title = text(m, &hx_ox18, C_TEXT, 4, 0, ""); one_line(f_title, 400);
    f_sub = text(m, &hx_mono12, C_DIM, 4, 25, ""); one_line(f_sub, 400);
    button(m, 420, -4, 160, 44, LV_SYMBOL_LIST " Pick packet", pick_open_cb, NULL, false);
    f_sum = text(m, &hx_f14, C_GOOD, 4, 45, ""); one_line(f_sum, 572);
    lv_obj_t *g = box(m, 0, 66, 578, 1, C_LINE); lv_obj_set_style_bg_opa(g, LV_OPA_40, 0);
    map_under_build(0, m, 0, 67, 578, 303);          // the map, under the drawing
    f_layer = plain(m, 0, 66, 578, 304);
    lv_obj_remove_flag(f_layer, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_event_cb(f_layer, fdrag_cb, LV_EVENT_PRESSED, NULL); lv_obj_add_event_cb(f_layer, fdrag_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(f_layer, fdrag_cb, LV_EVENT_RELEASED, NULL); lv_obj_add_event_cb(f_layer, fdrag_cb, LV_EVENT_PRESS_LOST, NULL);
    f_stat = text(m, &hx_f14, C_SOFT, 0, 70, ""); lv_obj_set_size(f_stat, 460, 38); lv_label_set_long_mode(f_stat, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_bg_color(f_stat, C_CARD, 0); lv_obj_set_style_bg_opa(f_stat, LV_OPA_80, 0);
    f_retry = button(m, 474, 70, 104, 44, "Try again", [](lv_event_t *) { F.got = F.nf = false; fol_ask(); fol_status(); }, NULL, false);
    f_note = text(m, &hx_mono12, C_MUTE, 0, 334, ""); one_line(f_note, 460);
    lv_obj_t *lg = text(m, &hx_mono12, C_DIM, 0, 352, "\xE2\x97\x8F repeater  \xE2\x96\xA0 observer  - - likely (shared code)  \xE2\x80\x94 route to the one you picked"); one_line(lg, 578);
    f_legend = lg; lv_obj_set_style_bg_color(lg, C_CARD, 0); lv_obj_set_style_bg_color(f_note, C_CARD, 0);
    f_scale = box(m, 476, 330, 100, 2, C_SOFT); lv_obj_set_style_pad_all(f_scale, 0, 0); lv_obj_set_style_border_width(f_scale, 0, 0);
    f_scalel = text(m, &hx_mono12, C_SOFT, 500, 312, "");
    f_credit = text(m, &hx_mono12, C_MUTE, 0, 314, "");
    lv_obj_set_style_bg_color(f_credit, C_CARD, 0); lv_obj_set_style_bg_opa(f_credit, LV_OPA_80, 0); lv_obj_set_style_pad_hor(f_credit, 3, 0);
    lv_obj_add_flag(f_credit, LV_OBJ_FLAG_HIDDEN);
    static const char *const MB[4] = { LV_SYMBOL_PLUS, LV_SYMBOL_MINUS, LV_SYMBOL_REFRESH, LV_SYMBOL_IMAGE };
    for (int i = 0; i < 4; i++) {
        f_mb[i] = button(m, 534, 118 + i * 48, 44, 44, MB[i], mbtn_cb, (void *)(intptr_t)i, false);
        lv_obj_set_style_pad_all(f_mb[i], 0, 0); lv_obj_set_style_bg_opa(f_mb[i], LV_OPA_80, 0);
    }
    lv_obj_t *rp = hud_card(b, 20, 400, 600, 58, NULL, true); lv_obj_set_style_pad_ver(rp, 6, 0);
    button(rp, 0, 0, 120, 44, LV_SYMBOL_PLAY " Replay", play_btn_cb, NULL, true);
    f_slider = lv_slider_create(rp); lv_obj_set_pos(f_slider, 142, 17); lv_obj_set_size(f_slider, 280, 10);
    lv_obj_set_ext_click_area(f_slider, 16); lv_slider_set_range(f_slider, 0, 1);
    lv_obj_add_event_cb(f_slider, scrub_cb, LV_EVENT_VALUE_CHANGED, NULL);
    f_step1 = text(rp, &hx_f14, C_TEXT, 442, 2, ""); one_line(f_step1, 134);
    f_step2 = text(rp, &hx_mono12, C_DIM, 442, 24, ""); one_line(f_step2, 134);
    // right: the numbers, then Route to
    f_tile[0] = tile(b, 630, 0, 88, "REPEATERS");
    f_tile[1] = tile(b, 724, 0, 88, "OBSERVERS");
    f_tile[2] = tile(b, 818, 0, 64, "HOPS");
    f_tile[3] = tile(b, 888, 0, 116, "FARTHEST");
    lv_obj_t *w = hud_card(b, 630, 66, 374, 392, "ROUTE TO", true);
    f_rt = button(w, 0, 22, 352, 44, "", rt_cb, NULL, false);
    f_rtl = lv_obj_get_child(f_rt, 0); lv_obj_set_style_text_font(f_rtl, &hx_f16, 0); lv_obj_set_style_text_align(f_rtl, LV_TEXT_ALIGN_LEFT, 0);
    one_line(f_rtl, 280); lv_obj_align(f_rtl, LV_ALIGN_LEFT_MID, 2, 0);
    lv_obj_t *dn = lv_label_create(f_rt); lv_label_set_text(dn, LV_SYMBOL_DOWN); lv_obj_align(dn, LV_ALIGN_RIGHT_MID, -4, 0);
    f_list = vlist(w, 0, 72, 352, 206);
    lv_obj_t *lb = plain(w, 0, 282, 352, 44); no_click(lb);
    lv_obj_set_style_border_width(lb, 1, 0); lv_obj_set_style_border_color(lb, C_ACC, 0); lv_obj_set_style_radius(lb, 4, 0);
    f_long1 = text(lb, &hx_f14, C_ACC, 8, 3, ""); one_line(f_long1, 334);
    f_long2 = text(lb, &hx_mono12, C_SOFT, 8, 23, ""); one_line(f_long2, 334);
    wrap(w, &hx_mono12, C_MUTE, 0, 334, 352, "Every number is the least it did. Dashed or ? = likely guess (a shared code). Signal: only at the observer.");
    f_opick = plain(w, 0, 70, 352, 300);
    lv_obj_set_style_bg_color(f_opick, C_CARD, 0); lv_obj_set_style_bg_opa(f_opick, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(f_opick, 1, 0); lv_obj_set_style_border_color(f_opick, C_ACC, 0); lv_obj_set_style_radius(f_opick, 4, 0);
    f_olist = vlist(f_opick, 4, 4, 342, 290);
    lv_obj_add_flag(f_opick, LV_OBJ_FLAG_HIDDEN);
    f_pick = hud_card(b, 20, 64, 600, 394, "PICK A PACKET", true);
    button(f_pick, 578 - 110, -6, 110, 44, "Close", [](lv_event_t *) { pick_close(); }, NULL, false);
    f_plist = vlist(f_pick, 0, 44, 578, 328);
    lv_obj_add_flag(f_pick, LV_OBJ_FLAG_HIDDEN);
}

// ================= 2. Test a node =================
// Scope's test(): this console sends one advert (after asking) and follows it; another node is listened for without
// sending: its newest advert hashes first, then each new poll until a new one shows, then that packet is followed.
enum { T_IDLE, T_LISTEN, T_DONE, T_FAIL };
static struct {
    uint8_t st; bool self, local_only, have_s, got, adv0_ok, heard_here, have_hash, has_prev;
    char key[RX_KEY_HEX + 1], name[RX_NAME_MAX];
    uint8_t key6[6], hash[8];
    uint32_t t0, t_first, t_end, t_next, sent_id0, heard0;
    rx_sent_t s; float here_snr; uint8_t here_hops;
    rx_test_rec_t prev;                           // the node's last test, read before this one is saved
    pt_t at;                                      // another node's place when picked (server search or contact)
} T;
static bool t_other;                              // left card shows "Another node"
static lv_obj_t *t_mode[2], *t_selfp, *t_othp, *t_send, *t_wait, *t_field, *t_olist, *t_ohead, *t_ohint;
// left card, under the node picker: compared with the last test of the same node, and the "what did you change" note
static lv_obj_t *t_cmp, *t_ch, *t_chd[3], *t_cr[4][4], *t_vbox, *t_vb1, *t_vb2, *t_nfield, *t_nsave;
// right card: verdict, four tiles, who-picked-it-up map, heard it directly, what to try
static lv_obj_t *t_bar, *t_vhead, *t_vtitle, *t_tile[4], *t_k[4], *t_kv[4], *t_kw[4], *t_map, *t_mlay, *t_mleg, *t_tiph, *t_tipbox;
static uint32_t t_tips_h;                         // what the tip box shows (a hash), so it is rebuilt only when it changes
static lv_obj_t *t_dh, *t_dlist, *t_stop, *t_foot, *t_sfleg, *t_sfl[3];
static uint32_t t_gen;                            // bumps with each test begun (the note field's record can then be told apart)
static struct { bool set; uint8_t k[6]; uint32_t t, gen; } t_nid;   // whose note the note field shows

// The verdict's input from what came back, as Scope's follow() counts it: the first repeaters, plus the observers
// that heard it with no repeater between (each once, and not when it is one of those first repeaters), plus the
// repeaters this console heard pick our own advert up. Hearers within ~250 m of the node are its own neighbours.
static void first_hops(const rx_follow_t *f, bool *first) {
    for (int k = 0; f && k < f->nr && k < RX_REPORTS_MAX; k++) if (f->r[k].np && f->r[k].p[0] < f->nh && f->r[k].p[0] < RX_HOPS_MAX) first[f->r[k].p[0]] = true;
}
static bool direct_obs(const rx_follow_t *f, const bool *first, int k) {
    const rx_report_t *r = &f->r[k];
    if (r->np || rep_seen(f, k, true)) return false;
    for (int h = 0; h < f->nh && h < RX_HOPS_MAX; h++) {
        if (!first[h]) continue;
        char cd[8]; hexs(cd, sizeof cd, f->hop[h].code, code_hs(&f->hop[h]));
        if (!strncmp(r->key, cd, strlen(cd))) return false;      // the observer is that repeater: one radio
    }
    return true;
}
static void beside_add(rx_test_in_t *in, pt_t at, pt_t q) { double d = km_pt(at, q); if (d >= 0 && d < 0.25) in->beside++; }
static pt_t test_at(void) {
    const rx_follow_t *f = T.got ? &P->tf : NULL;
    pt_t o = f && f->has_origin ? mk_pt(f->origin.placed, f->origin.lat, f->origin.lon) : mk_pt(false, 0, 0);
    if (T.self) return my_pos();
    if (o.ok) return o;
    return T.at.ok ? T.at : contact_pt(contact_by6(T.key6));
}
static rx_test_in_t test_in(void) {
    rx_test_in_t in; memset(&in, 0, sizeof in);
    const rx_follow_t *f = T.got ? &P->tf : NULL;
    pt_t at = test_at();
    bool first[RX_HOPS_MAX] = {false}; first_hops(f, first);
    int nh = f ? (f->nh < RX_HOPS_MAX ? f->nh : RX_HOPS_MAX) : 0, nr = f ? (f->nr < RX_REPORTS_MAX ? f->nr : RX_REPORTS_MAX) : 0;
    double far = -1;
    for (int k = 0; k < nr; k++) {
        const rx_report_t *r = &f->r[k];
        if (!rep_seen(f, k, false)) in.observers++;
        pt_t q = mk_pt(r->placed, r->lat, r->lon);
        far = fmax(far, km_pt(at, q));
        if (!direct_obs(f, first, k)) continue;
        in.direct++; beside_add(&in, at, q);
        if (r->has_snr && isfinite(r->snr) && (!in.has_best || r->snr > in.best)) { in.best = r->snr; in.has_best = true; }
    }
    for (int h = 0; h < nh; h++) {
        const rx_hop_t *hp = &f->hop[h];
        int c = choose(hp, at);
        pt_t q = c >= 0 ? mk_pt(hp->c[c].placed, hp->c[c].lat, hp->c[c].lon) : mk_pt(false, 0, 0);
        if (first[h]) { in.direct++; beside_add(&in, at, q); }
        if (!hop_guess(hp)) far = fmax(far, km_pt(at, q));
    }
    int nby = T.have_s ? (T.s.n_by < RX_BY_MAX ? T.s.n_by : RX_BY_MAX) : 0, extra = 0;
    for (int i = 0; i < nby; i++) {
        const rx_by_t *b = &T.s.by[i]; int hs = b->hs == 1 ? 1 : 2;
        bool dup = false;
        for (int h = 0; h < nh && !dup; h++) if (first[h] && f->hop[h].hs >= hs && !memcmp(f->hop[h].code, b->code, hs)) dup = true;
        pt_t q = mk_pt(false, 0, 0);
        if (hs == 2 && ui_prefix_users(b->code, 2) == 1) for (int c = 0; c < s_oc_n; c++)
            if (!memcmp(s_oc[c].pub, b->code, 2)) { q = contact_pt(&s_oc[c]); far = fmax(far, km_pt(at, q)); break; }
        if (!dup) { in.direct++; extra++; beside_add(&in, at, q); }
    }
    if (T.heard_here) far = fmax(far, km_pt(at, my_pos()));   // it reached this console too
    in.have = T.got || nby > 0;
    in.repeats = nh + extra;                      // the server's repeaters plus the ones only this console heard
    in.hs = nh ? f->hop[0].hs : nby ? (T.s.by[0].hs == 1 ? 1 : 2) : 0;
    in.has_km = far >= 0; in.km = far >= 0 ? far : 0;
    in.local = T.heard_here; in.local_hops = T.here_hops; in.local_has_snr = T.heard_here && isfinite(T.here_snr); in.local_snr = T.here_snr;
    in.server = !T.local_only; in.sf = sf_now();   // the server's observers were asked (not just: one is set now)
    return in;
}
static void cmp_draw(void);
static void test_left(void) {
    for (int i = 0; i < 2; i++) {
        bool on = i == (int)t_other;
        lv_obj_set_style_bg_color(t_mode[i], on ? C_ACC : C_BG, 0);
        lv_obj_set_style_text_color(t_mode[i], on ? C_ON_ACC : C_TEXT, 0);
    }
    show_if(t_selfp, !t_other); show_if(t_othp, t_other);
    cmp_draw();
}
static void verdict_draw(void);
static void load_sent(void);
static void test_end(void) {
    if (T.st != T_LISTEN) return;
    T.st = T_DONE;
    rx_test_in_t in = test_in(); rx_line_t l = rx_test_line(&in);
    hx_status_t st; hx_get_status(&st);
    rx_test_rec_t r; rx_test_rec_set(&r, T.key6, T.name, st.clock_set ? st.clock : 0, &l, !T.local_only);
    reach_test_save(&r);                           // T.prev was read when the test began
    verdict_draw();                               // (and the compare block, from the record just saved)
}
static void test_begin(bool self) {
    memset(&T, 0, sizeof T); g_adv_seq = 0; t_gen++;
    T.self = self; T.st = T_LISTEN; T.t0 = now_ms(); T.t_end = T.t0 + TEST_WAIT_MS; T.t_next = T.t0 + 8000;   // reports take a few s
}
static void advert_go(void) {                     // the owner said yes in the confirm pop-up
    if (!P) return;
    uint32_t w = hx_advert_wait_ms(true);
    if (w) { char m[64]; snprintf(m, sizeof m, "Adverts wait: try again in %lu s", (unsigned long)(w / 1000 + 1)); toast(m); return; }
    test_begin(true);
    uint8_t k[32]; my_key(k); memcpy(T.key6, k, 6);
    hx_status_t st; hx_get_status(&st); rg_text(T.name, sizeof T.name, st.name);
    T.has_prev = reach_test_last(T.key6, &T.prev);
    load_sent();                                  // the poll copies the sent log at most once a second: start from now
    T.sent_id0 = P->ns ? P->sent[0].id : 0;
    T.local_only = !srv_ok();                     // so "SO FAR" says only this console listens, not the server
    if (T.local_only) T.t_end = T.t0 + HX_HEARD_WINDOW_MS + 2000;   // alone: the 30 s our sends are watched for repeats
    hx_cmd_advert(true);
    verdict_draw();
}
static void send_cb(lv_event_t *) {
    uint32_t w = hx_advert_wait_ms(true);
    if (w) { char m[64]; snprintf(m, sizeof m, "Adverts wait: try again in %lu s", (unsigned long)(w / 1000 + 1)); toast(m); return; }
    confirm("Send one advert?", "This console sends one flood advert now, then listens for up to 2 minutes for who heard it "
            "and passed it on. Your position goes out only if you share it (Settings).", "Send", advert_go);
}
// Another node: listen without sending. Find gives its full key (server); a contact alone is listened for here.
static void other_start(const char *key64, const char *name, const uint8_t *pub6, pt_t at) {
    uint8_t k6[6] = {0};
    if (key64 && !rx_hex_key6(key64, k6)) return;
    if (pub6) memcpy(k6, pub6, 6);
    bool srv = key64 && srv_ok();
    test_begin(false);
    memcpy(T.key6, k6, 6); T.at = at;
    if (key64) snprintf(T.key, sizeof T.key, "%s", key64);
    rg_text(T.name, sizeof T.name, name);
    T.local_only = !srv;
    T.has_prev = reach_test_last(T.key6, &T.prev);
    const hx_contact_t *c = contact_by6(T.key6); T.heard0 = c ? c->last_heard : 0;
    if (srv) { snprintf(g_ask_key, sizeof g_ask_key, "%s", T.key); ask(1, RX_Q_ADVERTS); T.t_next = now_ms() + TEST_POLL_MS; }
    verdict_draw();
}
static void olist_contacts(void);
static void ohint(const char *m) { if (m) set_text_if(t_ohint, m); show_if(t_ohint, m != NULL); }
static void node_pick_cb(lv_event_t *e) {
    intptr_t i = (intptr_t)lv_event_get_user_data(e);
    if (!P) return;
    ohint(NULL);
    if (i < 100) { if (i >= 0 && i < P->nn) { const rx_node_t *nd = &P->nodes[i]; other_start(nd->key, nd->name, NULL, mk_pt(nd->placed, nd->lat, nd->lon)); } }
    else if (i - 100 < P->npoc) { hx_contact_t c = P->poc[i - 100]; other_start(NULL, c.name, c.pub, contact_pt(&c)); }
}
static void olist_draw(void);
static void find_cb(lv_event_t *) {
    kb_hide();
    char c[32]; rg_text(c, sizeof c, lv_textarea_get_text(t_field));
    // said right under the box, not in a toast over the tab row; it goes when the text changes
    if (strlen(c) < 2) { ohint("Type at least 2 letters, or the start of its key"); return; }
    if (!srv_ok()) { ohint("Finding by name needs a server: pick a contact"); return; }
    if (!P) return;
    ohint(NULL);
    snprintf(g_ask_q, sizeof g_ask_q, "%s", c); P->nn = 0; g_find_seq = 0; ask(1, RX_Q_FIND);
    olist_draw();
}
static void olist_draw(void) {
    if (!P) return;
    bool asked = g_ask_q[0] != 0;
    if (asked && P->nn) {
        lv_obj_clean(t_olist);
        set_text_if(t_ohead, "FOUND ON THE SERVER");
        for (int i = 0; i < P->nn; i++) {
            lv_obj_t *r = tap_row(t_olist, i * 50, 360, 48, node_pick_cb, i);
            ctext(r, &hx_f16, C_TEXT, 4, 4, 250, P->nodes[i].name);
            char m[48], role[12], k12[13]; rg_text(role, sizeof role, P->nodes[i].role); rg_text(k12, sizeof k12, P->nodes[i].key);
            snprintf(m, sizeof m, "%s \xC2\xB7 %s", k12, role);
            lv_obj_t *l = text(r, &hx_mono12, C_DIM, 4, 28, m); one_line(l, 340);
        }
        return;
    }
    // the find itself still out (a test's polls share the Test tab's asks)
    bool finding = g_owner == 1 && (g_want == RX_Q_FIND || (!g_want && P->res.state == RX_ST_BUSY && P->res.kind == RX_Q_FIND));
    if (asked && finding) { lv_obj_clean(t_olist); set_text_if(t_ohead, "FINDING..."); return; }
    if (asked && P->res.kind == RX_Q_FIND && (P->res.state == RX_ST_DONE || P->res.state == RX_ST_ERROR)) {
        lv_obj_clean(t_olist);
        set_text_if(t_ohead, P->res.state == RX_ST_ERROR ? "THAT DIDN'T WORK" : "NOTHING FOUND");
        char e[80]; rg_text(e, sizeof e, P->res.err);
        wrap(t_olist, &hx_f14, C_MUTE, 0, 0, 350, P->res.state == RX_ST_ERROR && e[0] ? e : "No node by that name. Check the spelling, or pick a contact.");
        button(t_olist, 0, 60, 220, 44, "Show my contacts", [](lv_event_t *) { if (P) { P->nn = 0; g_ask_q[0] = 0; olist_contacts(); } }, NULL, false);
        return;
    }
    olist_contacts();
}
static void olist_contacts(void) {
    if (!P) return;
    lv_obj_clean(t_olist);
    set_text_if(t_ohead, "OR PICK ONE OF YOUR CONTACTS");
    hx_status_t st; hx_get_status(&st);
    int n = 0; P->npoc = 0;
    for (int i = 0; i < s_oc_n && n < 30; i++, n++) {
        const hx_contact_t *c = &P->poc[n]; P->poc[n] = s_oc[i]; P->npoc = n + 1;
        lv_obj_t *r = tap_row(t_olist, n * 50, 360, 48, node_pick_cb, 100 + n);
        ctext(r, &hx_f16, C_TEXT, 4, 4, 250, c->name);
        char a[12], m[48]; ago(a, sizeof a, st.clock, c->last_heard);
        snprintf(m, sizeof m, "%s \xC2\xB7 heard %s ago", type_name(c->type), a);
        lv_obj_t *l = text(r, &hx_mono12, C_DIM, 4, 28, m); one_line(l, 340);
    }
    if (!n) text(t_olist, &hx_f14, C_MUTE, 0, 0, "No contacts yet.");
}
// ---- compared with the last test (left card) ----
#define CMP_HEAD_Y 146                            // under the "next advert allowed" line, with room to breathe
#define CMP_ROW_Y 182                             // self: rows under the column heads; another node: no rows (the list needs the room)
#define CMP_ROW_H 18
#define CMP_BOX_Y 258
// Which node the compare block is about, and whether T is a test of it (running or finished). false: none (another
// node, nothing picked yet).
static bool cmp_node(uint8_t k6[6], bool *cur) {
    *cur = false;
    if (!t_other) { uint8_t k[32]; my_key(k); memcpy(k6, k, 6); *cur = T.self && (T.st == T_LISTEN || T.st == T_DONE); return true; }
    if (T.self || T.st == T_IDLE) return false;
    memcpy(k6, T.key6, 6); *cur = T.st == T_LISTEN || T.st == T_DONE; return true;
}
// Down marks in red, unless the theme's accent is red too (Night red): then amber, so a drop never reads as a button.
static int col_dist(lv_color_t a, lv_color_t b) { return abs(a.red - b.red) + abs(a.green - b.green) + abs(a.blue - b.blue); }
static lv_color_t c_down(void) { return col_dist(C_BAD, C_ACC) < 96 ? C_WARN : C_BAD; }
// A change as text, from the real values: counts whole, miles to 0.1 under 10 and whole above, both rounded toward
// zero (8.9 -> 9.0 mi is "0.1", never "1"). Returns its sign; 0 = no change worth showing.
static int delta_txt(char *o, size_t n, double d, bool mi) {
    double a = fabs(d); bool dec = mi && a < 10;
    a = dec ? floor(a * 10 + 1e-6) / 10 : floor(a + 1e-6);
    if (!isfinite(a) || a <= 0) { if (n) o[0] = 0; return 0; }
    snprintf(o, n, dec ? "%.1f" : "%.0f", a);
    return d > 0 ? 1 : -1;
}
static void cmp_row(int r, const char *was, const char *now, double d, bool show_d, bool mi) {
    set_text_if(t_cr[r][1], was); set_text_if(t_cr[r][2], now);
    char c[48] = "", v[16]; lv_color_t col = C_MUTE;
    if (show_d) {                                 // U+2212 minus: never a line break or a hyphen look-alike
        int sg = delta_txt(v, sizeof v, d, mi);
        if (sg > 0) { snprintf(c, sizeof c, "\xE2\x96\xB2 +%s%s", v, mi ? (prefs()->km ? " km" : " mi") : ""); col = C_GOOD; }
        else if (sg < 0) { snprintf(c, sizeof c, "\xE2\x96\xBC \xE2\x88\x92%s%s", v, mi ? (prefs()->km ? " km" : " mi") : ""); col = c_down(); }
        else snprintf(c, sizeof c, "same");
    }
    set_text_if(t_cr[r][3], c); text_color_if(t_cr[r][3], col);
}
static void vbox_set(lv_color_t c, const char *t1, const char *t2) {
    lv_obj_set_style_border_color(t_vbox, c, 0); lv_obj_set_style_bg_color(t_vbox, c, 0);
    set_text_if(t_vb1, t1); text_color_if(t_vb1, c); set_text_if(t_vb2, t2);
}
static double km_mi(int32_t km_m) { return km_to_unit(km_m / 1000.0); }   // in the chosen unit
static bool was_asked(const rx_test_rec_t *r) { return (r->flags & RX_TREC_ASKED) != 0; }
static void cmp_draw(void) {
    uint8_t k6[6]; bool cur = false, on = cmp_node(k6, &cur);
    int lh = t_other && on ? 146 : 260;           // another node: the list keeps about three rows while a test of it is up
    if (lv_obj_get_height(t_olist) != lh) lv_obj_set_height(t_olist, lh);
    show_if(t_cmp, on);
    if (!on) return;
    rx_test_rec_t rec; memset(&rec, 0, sizeof rec); bool has_rec = reach_test_last(k6, &rec);
    bool run = cur && T.st == T_LISTEN;
    bool has_was = cur ? T.has_prev : has_rec;    // the test this one is compared with
    const rx_test_rec_t *was = cur ? &T.prev : &rec;
    bool fresh = !cur && !has_rec;                // never tested: only the "No test yet" box
    rx_line_t l; memset(&l, 0, sizeof l); bool now_ask = cur && !T.local_only, w_ask = has_was && was_asked(was);
    if (cur) { rx_test_in_t in = test_in(); l = rx_test_line(&in); }
    int c = cur && has_was && !run ? rx_test_cmp(was, &l, now_ask) : RX_CMP_SAME;
    // the table (this console only: another node's list needs the room; its tiles carry the changes)
    bool rows = !t_other && !fresh;
    show_if(t_ch, !fresh);
    lv_obj_set_y(t_ch, rows ? CMP_HEAD_Y : 238);
    set_text_if(t_ch, rows ? "COMPARED WITH YOUR LAST TEST" : "COMPARED WITH ITS LAST TEST");
    for (int i = 0; i < 3; i++) show_if(t_chd[i], rows);
    for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) show_if(t_cr[r][k], rows);
    char wt[24] = "LAST", a[24], b[24];
    if (has_was && was->t) clock_or_ago(wt, sizeof wt, was->t, 0);
    set_text_if(t_chd[0], wt);
    if (rows) {
        bool sd = cur && has_was && c != RX_CMP_NA;   // can't compare: the numbers, but no changes
        #define CMP_N(r, f) do { if (has_was) snprintf(a, sizeof a, "%u", (unsigned)was->f); else snprintf(a, sizeof a, "-"); \
                                 if (cur) snprintf(b, sizeof b, "%u", (unsigned)l.f); else snprintf(b, sizeof b, "-"); \
                                 cmp_row(r, a, b, (double)l.f - (double)was->f, sd, false); } while (0)
        CMP_N(0, direct); CMP_N(1, repeats);
        #undef CMP_N
        // observers only from a test that asked the server: a local-only test's 0 is "not asked", shown "-"
        if (has_was && w_ask) snprintf(a, sizeof a, "%u", (unsigned)was->observers); else snprintf(a, sizeof a, "-");
        if (cur && now_ask) snprintf(b, sizeof b, "%u", (unsigned)l.observers); else snprintf(b, sizeof b, "-");
        cmp_row(2, a, b, (double)l.observers - (double)was->observers, sd && w_ask && now_ask, false);
        rx_dist(a, sizeof a, has_was && was->km_m >= 0 ? was->km_m / 1000.0 : -1, !prefs()->km, true);   // "38+ mi", as the tile
        rx_dist(b, sizeof b, cur && l.has_km ? l.km : -1, !prefs()->km, true);
        cmp_row(3, a, b, (cur && l.has_km ? km_to_unit(l.km) : 0) - (was->km_m >= 0 ? km_mi(was->km_m) : 0), sd && l.has_km && was->km_m >= 0, true);
    }
    // the plain verdict, and the note that belongs to the test it is compared with
    lv_obj_set_y(t_vbox, fresh && !t_other ? CMP_HEAD_Y : CMP_BOX_Y);
    char n2[RX_NOTE_MAX + 32] = "";
    if (has_was && was->note[0] && rx_note_ok(was->note, sizeof was->note)) snprintf(n2, sizeof n2, "%s: %s", was->t ? wt : "Noted", was->note);
    if (fresh) vbox_set(C_SOFT, "No test of this node yet", "Test it, change one thing, then test again.");
    else if (!cur) vbox_set(C_TEXT, "Test again to compare", n2[0] ? n2 : "Note below what you change, then test again.");
    else if (run) vbox_set(C_ACC, "Listening...", has_was ? (n2[0] ? n2 : "Compared with the last test when it ends.") : "The first test of this node.");
    else if (!has_was) vbox_set(C_ACC, "The first test of this node", "Change one thing, note it below, test again.");
    else if (c == RX_CMP_NA) vbox_set(C_TEXT, "Can't compare: one test didn't ask the server", n2[0] ? n2 : "Test again the same way to compare.");
    else {
        const char *why = n2[0] ? n2 : c == RX_CMP_SAME ? "Tests vary by a radio or two. Test twice to be sure." : "No change was noted for the last test.";
        vbox_set(c == RX_CMP_BETTER ? C_GOOD : c == RX_CMP_WORSE ? c_down() : C_TEXT,
                 c == RX_CMP_BETTER ? "Better than last time" : c == RX_CMP_WORSE ? "Worse than last time" : "About the same", why);
    }
    // the note field shows the note of the node's newest saved test (what changed after it); refilled only when that
    // test changes, so typing is never overwritten by a redraw
    show_if(t_nfield, !fresh); show_if(t_nsave, !fresh);
    uint32_t gen = cur ? t_gen : 0;
    if (!t_nid.set || memcmp(t_nid.k, k6, 6) || t_nid.t != (has_rec ? rec.t : 0xFFFFFFFFu) || t_nid.gen != gen) {
        t_nid.set = true; memcpy(t_nid.k, k6, 6); t_nid.t = has_rec ? rec.t : 0xFFFFFFFFu; t_nid.gen = gen;
        lv_textarea_set_text(t_nfield, has_rec && !run && rx_note_ok(rec.note, sizeof rec.note) ? rec.note : "");
    }
    bool can = has_rec && !run;                   // while listening the newest saved test is the one before: wait
    enable(t_nsave, can);
    if (can == lv_obj_has_state(t_nfield, LV_STATE_DISABLED)) { if (can) lv_obj_remove_state(t_nfield, LV_STATE_DISABLED); else lv_obj_add_state(t_nfield, LV_STATE_DISABLED); }
    const char *ph = run ? "Note after the test ends" : has_rec ? "What did you change? (for next test)" : "Test first, then note changes";
    if (strcmp(lv_textarea_get_placeholder_text(t_nfield), ph)) lv_textarea_set_placeholder_text(t_nfield, ph);
}
static void note_save_cb(lv_event_t *) {
    uint8_t k6[6]; bool cur;
    kb_hide();
    if (!cmp_node(k6, &cur) || (cur && T.st == T_LISTEN)) return;
    char n[RX_NOTE_MAX]; rx_note_clean(n, sizeof n, lv_textarea_get_text(t_nfield));
    bool ok = reach_test_note(k6, n);
    toast(ok ? (n[0] ? "Note saved with this test" : "Note cleared") : "Couldn't save the note");
    t_nid.set = false; cmp_draw();
}

// ---- the result (right card) ----
static lv_color_t tone_col(int t) { return t == RX_TONE_GOOD ? C_GOOD : t == RX_TONE_WARN ? C_WARN : C_BAD; }
static lv_obj_t *rtext(lv_obj_t *p, const lv_font_t *f, lv_color_t c, int x, int y, int w, const char *s) {   // right-aligned, one line
    lv_obj_t *l = text(p, f, c, x, y, s); one_line(l, w); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0); return l;
}
static void tile_val(int i, const char *cap, const char *val, const char *d, lv_color_t dc) {
    set_text_if(t_k[i], cap); set_text_if(t_kv[i], val); set_text_if(t_kw[i], d); text_color_if(t_kw[i], dc);
    int dw = d[0] ? (int)lv_text_get_width(d, (uint32_t)strlen(d), &hx_mono12, 0) + 6 : 0, w = 116 - dw;
    if (lv_obj_get_width(t_kv[i]) != w) lv_obj_set_width(t_kv[i], w);
}
static void tile_delta(char *o, size_t n, lv_color_t *c, double d, bool mi) {
    char v[16]; int sg = delta_txt(v, sizeof v, d, mi);
    if (sg > 0) { snprintf(o, n, "\xE2\x96\xB2%s", v); *c = C_GOOD; }
    else if (sg < 0) { snprintf(o, n, "\xE2\x96\xBC%s", v); *c = c_down(); }
    else { snprintf(o, n, "same"); *c = C_MUTE; }
}
// "+5.5dB" / "\xE2\x88\x9211.0dB": U+2212 minus and no space, so a signal never splits across lines
static void snr_txt(char *o, size_t n, double v) { snprintf(o, n, "%s%.1fdB", v <= -0.05 ? "\xE2\x88\x92" : "+", fabs(v)); }
// Who heard it directly: first repeaters, observers that heard it with no repeater between, the repeaters this
// console heard pick our own advert up (kind 3: their SNR is how THIS console heard the repeat, not how they heard the
// node), this console. One list (PSRAM) for the rows, the map and the advice.
// name: the row's words (cleaned, with "(likely)" etc.); who: the plain name for the advice (cleaned, short)
static void dh_add(uint8_t kind, const char *code, bool guess, const char *name, const char *who, bool has_snr, float snr, pt_t at) {
    if (P->ndh >= DH_MAX) { P->dh_more++; return; }
    dh_t *d = &P->dh[P->ndh++]; memset(d, 0, sizeof *d);
    d->kind = kind; snprintf(d->code, sizeof d->code, "%s", code); snprintf(d->name, sizeof d->name, "%s", name);
    short_name(d->who, sizeof d->who, who, 18);
    d->guess = guess; d->has_snr = has_snr && isfinite(snr); d->snr = d->has_snr ? snr : 0; d->at = at;
}
static void dh_collect(pt_t at) {
    P->ndh = P->dh_more = 0;
    const rx_follow_t *f = T.got ? &P->tf : NULL;
    int nh = f ? (f->nh < RX_HOPS_MAX ? f->nh : RX_HOPS_MAX) : 0, nr = f ? (f->nr < RX_REPORTS_MAX ? f->nr : RX_REPORTS_MAX) : 0;
    bool first[RX_HOPS_MAX] = {false}; first_hops(f, first);
    for (int i = 0; i < nh; i++) {
        if (!first[i]) continue;
        const rx_hop_t *hp = &f->hop[i];
        char cd[12]; hexs(cd, sizeof cd, hp->code, code_hs(hp));
        bool g = hop_guess(hp); if (g) strcat(cd, "?");
        int c = choose(hp, at);                                                    // the place test_in() counted
        int ci = c >= 0 ? c : 0;
        char cn[RX_NAME_MAX + 8] = ""; if (hp->nc) short_name(cn, sizeof cn, hp->c[ci].name, g ? 14 : 22);
        char nm[RX_NAME_MAX + 20]; snprintf(nm, sizeof nm, "%s%s", cn[0] ? cn : "not known", g && cn[0] ? " (likely)" : "");
        dh_add(0, cd, g || !cn[0], nm, cn[0] ? cn : cd, false, 0, c >= 0 ? mk_pt(hp->c[c].placed, hp->c[c].lat, hp->c[c].lon) : mk_pt(false, 0, 0));
    }
    for (int k = 0; k < nr; k++) if (direct_obs(f, first, k)) {
        const rx_report_t *r = &f->r[k];
        char nm[RX_NAME_MAX + 8]; short_name(nm, sizeof nm, r->name, 22);
        dh_add(1, "OBS", false, nm, nm, r->has_snr, r->snr, mk_pt(r->placed, r->lat, r->lon));
    }
    int nby = T.have_s ? (T.s.n_by < RX_BY_MAX ? T.s.n_by : RX_BY_MAX) : 0;
    for (int i = 0; i < nby; i++) {
        const rx_by_t *b = &T.s.by[i]; int hs = b->hs == 1 ? 1 : 2; bool g, dup = false;
        for (int h = 0; h < nh && !dup; h++) if (first[h] && f->hop[h].hs >= hs && !memcmp(f->hop[h].code, b->code, hs)) dup = true;
        if (dup) continue;                                                         // the server named it already (as test_in)
        char cd[8], nm[64]; hexs(cd, sizeof cd, b->code, hs);
        code_name(nm, sizeof nm, b->code, hs, &g, 22); if (g) strcat(cd, "?");
        pt_t q = mk_pt(false, 0, 0);
        if (hs == 2 && ui_prefix_users(b->code, 2) == 1) for (int c = 0; c < s_oc_n; c++) if (!memcmp(s_oc[c].pub, b->code, 2)) { q = contact_pt(&s_oc[c]); break; }
        dh_add(3, cd, g, nm, nm, b->snr4 != -128, b->snr4 / 4.0f, q);
    }
    if (T.heard_here) dh_add(2, "YOU", false, !T.here_hops ? "This console" : T.here_hops == HERE_UNSURE ? "This console (heard it)" : "This console (through repeaters)",
                             "This console", !T.here_hops, T.here_snr, my_pos());
}
#define COL_X 272                                 // right column of the result: heard it directly, what to try
#define COL_W 302
#define COL_Y 150
#define COL_B 398
#define DROW 26
static int dh_rows(pt_t at, int sf) {             // rows drawn
    int y = 0;
    for (int i = 0; i < P->ndh && i < DH_MAX; i++, y += DROW) {
        const dh_t *d = &P->dh[i];
        lv_obj_t *r = row(t_dlist, y, COL_W - 6); lv_obj_set_height(r, DROW);
        lv_color_t cc = d->kind == 2 ? C_MINE : d->kind == 1 ? C_GOOD : d->guess ? C_SOFT : C_ACC;
        text(r, &hx_mono12, cc, 0, 6, d->code);
        ctext(r, &hx_f14, d->guess ? C_SOFT : C_TEXT, 42, 4, 164, d->name);
        char s[16]; double km = km_pt(at, d->at);
        if (d->kind != 2 || km >= 0) { rx_dist(s, sizeof s, km, !prefs()->km, false); rtext(r, &hx_mono12, C_DIM, 206, 6, 52, s); }
        if (d->has_snr) { snprintf(s, sizeof s, "%+.1f", d->snr); rtext(r, &hx_mono12, tone_col(rx_margin_tone(d->snr, sf)), 258, 6, 38, s); }
        else rtext(r, &hx_mono12, C_MUTE, 258, 6, 38, "\xE2\x80\x94");             // no signal reported
    }
    if (P->dh_more) { char m[32]; snprintf(m, sizeof m, "+%d more not shown", P->dh_more); text(t_dlist, &hx_f14, C_MUTE, 0, y + 4, m); y += DROW; }
    if (!y) text(t_dlist, &hx_f14, C_MUTE, 0, 4, T.st == T_LISTEN ? "Nobody yet." : "Nobody we can name heard it directly.");
    return y ? y / DROW : 1;
}
// Who picked it up: the node in the middle, each placed direct hearer on a line from it ending in a dot (amber dashed:
// a likely one), the repeaters and observers further on as small squares in the soft text colour (hollow: a guess),
// distance rings every third of the farthest (miles).
#define MAP_W 236
#define MAP_H 248
static lv_obj_t *t_mcred;
static void map_draw(pt_t at) {
    lv_obj_clean(t_mlay);
    const int CX = MAP_W / 2, CY = 132; double R = 92; under_t un; bool &mapped = un.on;
    struct cred_t { bool &m; ~cred_t() { show_if(t_mcred, m); } } cg{un.on};
    if (!at.ok) { wrap(t_mlay, &hx_f14, C_MUTE, 16, 104, MAP_W - 32, "This node has no position, so nobody can be placed around it."); return; }
    const rx_follow_t *f = T.got ? &P->tf : NULL;
    int nh = f ? (f->nh < RX_HOPS_MAX ? f->nh : RX_HOPS_MAX) : 0, nr = f ? (f->nr < RX_REPORTS_MAX ? f->nr : RX_REPORTS_MAX) : 0;
    bool first[RX_HOPS_MAX] = {false}; first_hops(f, first);
    // the farthest placed point sets the rings
    double far = 0; int unplaced = 0, placed = 0;
    for (int i = 0; i < P->ndh && i < DH_MAX; i++) {
        if (P->dh[i].kind == 2 && T.here_hops) continue;                       // this console, but not straight from it
        double k = km_pt(at, P->dh[i].at); if (k >= 0) { far = fmax(far, k); placed++; } else unplaced++;
    }
    for (int h = 0; h < nh; h++) if (!first[h]) { int c = choose(&f->hop[h], at); if (c >= 0) { double k = km_pt(at, mk_pt(f->hop[h].c[c].placed, f->hop[h].c[c].lat, f->hop[h].c[c].lon)); if (k >= 0) { far = fmax(far, k); placed++; } } }
    for (int k = 0; k < nr; k++) if (!direct_obs(f, first, k)) { double d = km_pt(at, mk_pt(f->r[k].placed, f->r[k].lat, f->r[k].lon)); if (d >= 0) { far = fmax(far, d); placed++; } }
    if (!placed) {                                // honest: nothing to place, so no rings either
        dot(t_mlay, CX, CY, 12, C_TEXT, false);
        wrap(t_mlay, &hx_f14, C_MUTE, 16, CY + 18, MAP_W - 32, P->ndh ? "Nobody who heard it has a position, so only the node is shown." :
             T.st == T_LISTEN ? "Nobody heard it yet." : "Nobody we can name heard it directly.");
        return;
    }
    double want = fmax(km_to_unit(far) / 3, 0.1), p10 = pow(10, floor(log10(want))), step = p10;
    static const double M[] = {1, 1.5, 2, 2.5, 3, 4, 5, 7.5, 10};    // rings close round the farthest (15/30/45, not 20/40/60)
    for (int i = 0; i < 9; i++) { step = M[i] * p10; if (step >= want - 1e-9) break; }
    if (map_on()) {                               // with a map the outer ring is what fits at a whole map zoom
        double out = prefs()->km ? 3 * step / 1.609344 : 3 * step; int z = hx_zoom_fit(at.la, out, 104, MAP_UNDER_ZMIN, map_under_zmax());
        if (z >= 0 && map_under_show(1, at.la, at.lo, z, CX, CY - 1)) { mapped = true; R = out / hx_mi_px(at.la, 256.0 * (1u << z)); }
    }
    if (mapped) set_text_if(t_mcred, map_credit());
    double px_mi = R / (3 * step);
    for (int k = 3; k >= 1; k--) {
        int r = (int)lround(R * k / 3);
        lv_obj_t *c = plain(t_mlay, CX - r, CY - r, 2 * r, 2 * r); no_click(c);
        lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_border_width(c, 1, 0); lv_obj_set_style_border_color(c, C_LINE, 0);
        char s[16]; snprintf(s, sizeof s, "%g%s%s", step * k, k == 3 ? " " : "", k == 3 ? dist_unit() : "");
        text(t_mlay, &hx_mono12, C_DIM, CX + 4, CY - r + 2, s);
    }
    double k0 = fmax(0.05, cos(at.la * M_PI / 180));
    auto where = [&](pt_t q, int *x, int *y) {     // bearing from the local flat view, distance from the great circle
        double dx = (unwrap(q.lo, at.lo) - at.lo) * k0, dy = q.la - at.la, len = sqrt(dx * dx + dy * dy);
        double px = km_to_unit(km_pt(at, q)) * px_mi; if (px > R + 6) px = R + 6;
        *x = CX + (len > 1e-9 ? (int)lround(px * dx / len) : 0); *y = CY - (len > 1e-9 ? (int)lround(px * dy / len) : 0);
    };
    int dots = 0;
    for (int h = 0; h < nh && dots < 40; h++) if (!first[h]) {                 // further on: dots only (their own route is on Follow)
        int c = choose(&f->hop[h], at); if (c < 0) continue;
        pt_t q = mk_pt(f->hop[h].c[c].placed, f->hop[h].c[c].lat, f->hop[h].c[c].lon); if (!q.ok) continue;
        int x, y; where(q, &x, &y); lv_obj_t *o = dot(t_mlay, x, y, 8, C_SOFT, hop_guess(&f->hop[h])); lv_obj_set_style_radius(o, 1, 0); dots++;
    }
    for (int k = 0; k < nr && dots < 40; k++) if (!direct_obs(f, first, k) && !rep_seen(f, k, false)) {
        pt_t q = mk_pt(f->r[k].placed, f->r[k].lat, f->r[k].lon); if (!q.ok) continue;
        int x, y; where(q, &x, &y); lv_obj_t *o = dot(t_mlay, x, y, 8, C_SOFT, false); lv_obj_set_style_radius(o, 1, 0); dots++;
    }
    int nl = 0;
    for (int i = 0; i < P->ndh && i < DH_MAX; i++) {
        const dh_t *d = &P->dh[i];
        if ((d->kind == 2 && T.here_hops) || !d->at.ok || km_pt(at, d->at) < 0) continue;
        int x, y; where(d->at, &x, &y);
        lv_color_t c = d->kind == 2 ? C_MINE : d->guess ? C_WARN : C_GOOD;
        P->tline[nl][0] = { (lv_value_precise_t)CX, (lv_value_precise_t)CY }; P->tline[nl][1] = { (lv_value_precise_t)x, (lv_value_precise_t)y };
        seg(t_mlay, P->tline[nl++], c, 2, d->guess);
        dot(t_mlay, x, y, 10, c, false);
    }
    dot(t_mlay, CX, CY, 12, C_TEXT, false);
    char m[48] = "";
    if (unplaced) snprintf(m, sizeof m, "%d more not placed", unplaced);
    if (m[0]) { lv_obj_t *t = text(t_mlay, &hx_mono12, C_MUTE, 8, 24, m); one_line(t, MAP_W - 16); }
}
// What to try, after the verdict's own tips: who hears it best and worst (each signal on its own line, number first,
// so it never splits), and that adverts stop after 8 hops. A repeat this console heard says how WE heard that
// repeater, not how it heard the node: never "hears it best", only "you heard X repeat it".
static size_t tips_more(char *o, size_t n, size_t k, int sf, const rx_line_t *l) {
    int b = -1, w = -1, pb = -1;
    for (int i = 0; i < P->ndh && i < DH_MAX; i++) if (P->dh[i].has_snr) {
        const dh_t *d = &P->dh[i];
        if (d->kind == 3) { if (pb < 0 || d->snr > P->dh[pb].snr) pb = i; continue; }
        if (b < 0 || d->snr > P->dh[b].snr) b = i;
        if (w < 0 || d->snr < P->dh[w].snr) w = i;
    }
    char s1[16];
    #define TIP(...) do { if (k < n) k += snprintf(o + k, n - k, __VA_ARGS__); } while (0)
    if (b >= 0) {
        snr_txt(s1, sizeof s1, P->dh[b].snr);
        TIP("%s\xE2\x80\xA2 %s: %s %s.", k ? "\n" : "", s1, P->dh[b].who, w != b ? "hears it best" : "heard it");
        if (w != b) {
            snr_txt(s1, sizeof s1, P->dh[w].snr);
            TIP("\n\xE2\x80\xA2 %s: %s hears it %s.", s1, P->dh[w].who, rx_margin_tone(P->dh[w].snr, sf) == RX_TONE_BAD ? "only just" : "the least");
        }
    } else if (pb >= 0) {
        snr_txt(s1, sizeof s1, P->dh[pb].snr);
        TIP("%s\xE2\x80\xA2 %s: you heard %s repeat it.", k ? "\n" : "", s1, P->dh[pb].who);
    }
    if (l->direct || l->repeats)                  // MeshCore 1.16 repeaters: flood_max_advert = 8 unless set otherwise
        TIP("%s\xE2\x80\xA2 For the full distance, send a channel message and follow it: repeaters pass adverts on for 8 hops by default (the owner can change it).", k ? "\n" : "");
    #undef TIP
    return k < n ? k : n - 1;
}
// The tip box: one label per line, a bullet's wrapped lines indented under its words. Rebuilt only when the text, font
// or width changes (it is drawn every half second while a test runs).
static void tips_show(const char *s, const lv_font_t *f, int w) {
    uint32_t h = rx_fnv((const uint8_t *)s, strlen(s)) ^ (uint32_t)(uintptr_t)f ^ (uint32_t)w * 2654435761u;
    if (h == t_tips_h && lv_obj_get_child_count(t_tipbox)) return;
    t_tips_h = h; lv_obj_clean(t_tipbox);
    static const char BUL[] = "\xE2\x80\xA2 ";
    int ind = (int)lv_text_get_width(BUL, 4, f, 0), y = 0, gap = f == &hx_f16 ? 6 : 4;
    static char ln[512];                                                       // one line (the longest tip is ~300)
    for (const char *p = s; *p; ) {
        const char *e = strchr(p, '\n'); size_t len = e ? (size_t)(e - p) : strlen(p);
        size_t m = len < sizeof ln - 1 ? len : sizeof ln - 1;
        while (m && m < len && ((unsigned char)p[m] & 0xC0) == 0x80) m--;     // cut on a whole character
        memcpy(ln, p, m); ln[m] = 0;
        p += len + (e ? 1 : 0);
        bool bul = !strncmp(ln, BUL, 4);
        if (bul) text(t_tipbox, f, C_TEXT, 0, y, "\xE2\x80\xA2");
        lv_obj_t *t = wrap(t_tipbox, f, C_TEXT, bul ? ind : 0, y, w - (bul ? ind : 0), bul ? ln + 4 : ln);
        lv_point_t sz; lv_text_get_size(&sz, bul ? ln + 4 : ln, f, 0, lv_obj_get_style_text_line_space(t, 0), w - (bul ? ind : 0), LV_TEXT_FLAG_NONE);
        y += sz.y + gap;
    }
    lv_obj_scroll_to_y(t_tipbox, 0, LV_ANIM_OFF);
}
static void verdict_draw(void) {
    if (!P) return;
    lv_obj_clean(t_dlist);
    char h[96], v[32];
    bool run = T.st == T_LISTEN, done = T.st == T_DONE;
    show_if(t_stop, run);
    if (lv_obj_get_width(t_vtitle) != (run ? 424 : 540)) lv_obj_set_width(t_vtitle, run ? 424 : 540);   // the Stop button's room
    bool kp = run || done;
    for (int i = 0; i < 4; i++) show_if(t_tile[i], kp);
    show_if(t_dh, kp); show_if(t_dlist, kp); show_if(t_map, kp); show_if(t_sfleg, kp); for (int i = 0; i < 3; i++) show_if(t_sfl[i], kp);
    if (!done && lv_obj_get_style_text_font(t_vtitle, 0) != &hx_ox32) lv_obj_set_style_text_font(t_vtitle, &hx_ox32, 0);   // only a verdict can step down
    char *tips = P->tips; size_t TN = sizeof P->tips; tips[0] = 0;
    if (!kp) {
        lv_obj_clean(t_mlay);
        bg_color_if(t_bar, T.st == T_FAIL ? C_WARN : C_LINE);
        set_text_if(t_vhead, "RESULT");
        // "Ready", not "No test yet": the last test is still listed beside it
        set_text_if(t_vtitle, T.st == T_FAIL ? "The advert didn't go out" : "Ready to test"); text_color_if(t_vtitle, T.st == T_FAIL ? C_WARN : C_TEXT);
        lv_obj_set_pos(t_tiph, 24, 92); lv_obj_set_pos(t_tipbox, 24, 116); lv_obj_set_size(t_tipbox, 548, 290);
        set_text_if(t_tiph, T.st == T_FAIL ? "WHAT TO TRY" : "WHAT YOU GET");
        tips_show(T.st == T_FAIL ? "The radio may have been busy. Wait a moment and try again." :
                  "\xE2\x80\xA2 A plain answer: working well, getting out, barely getting out, or nobody heard it, and what to try next.\n"
                  "\xE2\x80\xA2 Who heard it directly, with distance and signal, and a map of who picked it up.\n"
                  "\xE2\x80\xA2 Better or worse: note what you change, test again, and see the difference.", &hx_f16, 536);
        set_text_if(t_foot, srv_ok() ? "Every number is the least it did. ? = a shared code (a guess)." : no_server() ?
                    "No server set: only what this console hears counts. A server adds more." :
                    "No Wi-Fi: only what this console hears counts for now.");
        cmp_draw();
        return;
    }
    rx_test_in_t in = test_in(); rx_line_t l = rx_test_line(&in);
    rx_verdict_t vd; rx_test_verdict(&in, &vd);
    int vc = done && T.has_prev ? rx_test_cmp(&T.prev, &l, !T.local_only) : RX_CMP_NA;   // NA: nothing to compare with
    bool worse = vc == RX_CMP_WORSE;
    // a server is set but this test didn't ask it (a contact, or no Wi-Fi when it began): not "no server is set"
    for (int i = 0; i < vd.n && i < 4; i++) if (vd.tip[i] == RX_TIP_NOSERVER && !no_server()) vd.tip[i] = RX_TIP_LOCAL;
    lv_color_t tc = vd.tone == RX_TONE_GOOD ? C_GOOD : vd.tone == RX_TONE_WARN ? C_WARN : C_BAD;
    char who[RX_NAME_MAX + 4]; snprintf(who, sizeof who, "%s", T.self ? "THIS CONSOLE" : T.name[0] ? T.name : "NODE");
    pt_t at = test_at(); int sf = in.sf;
    dh_collect(at);
    if (run) {
        uint32_t now = now_ms(), left = (int32_t)(T.t_end - now) > 0 ? (T.t_end - now) / 1000 + 1 : 0;
        snprintf(h, sizeof h, "LISTENING \xC2\xB7 %lu S LEFT \xC2\xB7 %s", (unsigned long)left, who);
        bg_color_if(t_bar, C_ACC);
        const char *ti = (T.got || T.have_s) && (l.direct || l.repeats || l.observers) ? "Heard it. Collecting..." :
                         T.self ? (T.have_s ? "Advert sent. Listening..." : "Sending the advert...") :
                         T.have_hash || T.heard_here ? "Its advert is in. Collecting..." : "Listening for its advert";
        set_text_if(t_vtitle, ti); text_color_if(t_vtitle, C_ACC);
        set_text_if(t_tiph, "SO FAR");
        if (!T.self && !T.have_hash && !T.heard_here)
            snprintf(tips, TN, "Send a flood advert from %s now. Nothing is sent from this console.%s", T.name[0] ? T.name : "it",
                     !T.local_only ? "" : srv_ok() ? " Only this console listens for a contact: press Find to have the server's observers count too."
                                                   : " Without a server only this console listens for it.");
        else snprintf(tips, TN, "%s", !T.local_only ? "Reports from the server's observers come in over the next minute or two." :
                                      T.self ? "Without the server only this console listens, for 30 s." : "Only this console listens for it.");
    } else {
        hx_status_t st; hx_get_status(&st); char tm[12] = "";
        if (st.clock_set) { time_t tt = st.clock; struct tm t2; localtime_r(&tt, &t2); prefs_time(tm, sizeof tm, "%H:%M", &t2); }
        snprintf(h, sizeof h, "RESULT \xC2\xB7 %s \xC2\xB7 %s", tm[0] ? tm : "NOW", who);
        bg_color_if(t_bar, tc);
        // worse than last time is said in the head too, so "Working well" never stands alone over a drop
        char vt[112]; snprintf(vt, sizeof vt, "%s%s", vd.title, worse ? " \xC2\xB7 worse than last time" : "");
        if (worse && lv_text_get_width(vt, (uint32_t)strlen(vt), &hx_ox24, 0) > 540) snprintf(vt, sizeof vt, "%s \xC2\xB7 worse", vd.title);
        set_text_if(t_vtitle, vt); text_color_if(t_vtitle, tc);
        // a long head ("Heard, but not directly by anyone we can name") steps down a size rather than lose its end
        bool big = lv_text_get_width(vt, (uint32_t)strlen(vt), &hx_ox32, 0) <= 540;
        if (lv_obj_get_style_text_font(t_vtitle, 0) != (big ? &hx_ox32 : &hx_ox24)) lv_obj_set_style_text_font(t_vtitle, big ? &hx_ox32 : &hx_ox24, 0);
        set_text_if(t_tiph, "WHAT TO TRY");
        size_t k = 0;
        if (worse) {                              // the reason, first: what dropped (U+2192 arrows, no spaces to split at)
            k += snprintf(tips + k, TN - k, "\xE2\x80\xA2 Worse than last time:");
            const char *sep = " ";
            #define DROP(lbl, a, b) do { if ((b) < (a) && k < TN) { k += snprintf(tips + k, TN - k, "%s%s %u\xE2\x86\x92%u", sep, lbl, (unsigned)(a), (unsigned)(b)); sep = ", "; } } while (0)
            DROP("heard directly", T.prev.direct, l.direct); DROP("repeaters", T.prev.repeats, l.repeats);
            if (was_asked(&T.prev) && !T.local_only) DROP("observers", T.prev.observers, l.observers);
            #undef DROP
            char dv[16];
            if (l.has_km && T.prev.km_m >= 0 && delta_txt(dv, sizeof dv, km_to_unit(l.km) - km_mi(T.prev.km_m), true) < 0 && k < TN) {
                char a[16], b2[16]; rx_dist(a, sizeof a, T.prev.km_m / 1000.0, !prefs()->km, true); rx_dist(b2, sizeof b2, l.km, !prefs()->km, true);
                k += snprintf(tips + k, TN - k, "%sfarthest %s\xE2\x86\x92%s", sep, a, b2);
            }
            if (k < TN) k += snprintf(tips + k, TN - k, ". Undo what you changed, or test again to be sure.");
        }
        for (int i = 0; i < vd.n && i < 4 && k < TN; i++) k += snprintf(tips + k, TN - k, "%s\xE2\x80\xA2 %s", k ? "\n" : "", rx_tip(&vd, i));
        if (!vd.n && !worse && vd.tone == RX_TONE_GOOD && k < TN) k += snprintf(tips + k, TN - k, "\xE2\x80\xA2 Nothing to fix.");
        if (k < TN) k = tips_more(tips, TN, k, sf, &l);
        if (!k) snprintf(tips, TN, "\xE2\x80\xA2 Test again from a higher or clearer spot, or after any change, to compare.");
    }
    set_text_if(t_vhead, h);
    // tiles: the numbers, and (after a test, when there was a last one) how they moved
    bool pv = vc != RX_CMP_NA; char d[24]; lv_color_t dc = C_MUTE;   // a test that can't be compared shows no changes
    rx_atleast(v, sizeof v, l.direct, true);
    d[0] = 0; if (pv) tile_delta(d, sizeof d, &dc, (double)l.direct - T.prev.direct, false); else if (in.beside) { snprintf(d, sizeof d, "+%d beside", in.beside); dc = C_MUTE; }
    tile_val(0, "HEARD DIRECTLY", v, d, dc);
    rx_atleast(v, sizeof v, l.repeats, true);
    d[0] = 0; if (pv) tile_delta(d, sizeof d, &dc, (double)l.repeats - T.prev.repeats, false);
    tile_val(1, "REPEATERS", v, d, dc);
    bool obs = !T.local_only;                     // asked the server: its count (a 0 too); else "-"
    if (obs) rx_atleast(v, sizeof v, l.observers, true); else snprintf(v, sizeof v, "-");
    d[0] = 0; if (pv && obs) tile_delta(d, sizeof d, &dc, (double)l.observers - T.prev.observers, false);   // pv: both asked
    tile_val(2, "OBSERVERS", v, d, dc);
    rx_dist(v, sizeof v, l.has_km ? l.km : -1, !prefs()->km, true);
    d[0] = 0; if (pv && l.has_km && T.prev.km_m >= 0) tile_delta(d, sizeof d, &dc, km_to_unit(l.km) - km_mi(T.prev.km_m), true);   // miles, from the real values
    tile_val(3, "FARTHEST", v, d, dc);
    // heard it directly, the map, then what to try with the room that is left (it scrolls: never cut mid-sentence)
    int rows = dh_rows(at, sf);
    map_draw(at);
    if (rows > 4) rows = 4;                       // four rows always fit; more scroll, and so does What to try under them
    lv_obj_set_pos(t_dh, COL_X, COL_Y); lv_obj_set_pos(t_dlist, COL_X, COL_Y + 22); lv_obj_set_height(t_dlist, rows * DROW);
    int ty = COL_Y + 22 + rows * DROW + 6;
    lv_obj_set_pos(t_tiph, COL_X, ty); lv_obj_set_pos(t_tipbox, COL_X, ty + 24); lv_obj_set_size(t_tipbox, COL_W, COL_B - ty - 24);
    tips_show(tips, &hx_f14, COL_W - 12);
    // the signal key in the signal colours themselves (a theme may not use green, amber and red)
    if (sf >= 5 && sf <= 12) snprintf(h, sizeof h, "Signal, dB above the weakest SF%d can read:", sf);
    else snprintf(h, sizeof h, "Signal, dB above the weakest it can read:");   // SF not known: never "SF0"
    set_text_if(t_sfleg, h);
    int x = 24 + (int)lv_text_get_width(h, (uint32_t)strlen(h), &hx_mono12, 0) + 8;
    for (int i = 0; i < 3; i++) { lv_obj_set_x(t_sfl[i], x); x += (int)lv_text_get_width(lv_label_get_text(t_sfl[i]), (uint32_t)strlen(lv_label_get_text(t_sfl[i])), &hx_mono12, 0) + 12; }
    if (in.beside) snprintf(h, sizeof h, "Least it did. ? = a guess. +%d right next to it (250 m): not counted.", in.beside);
    else snprintf(h, sizeof h, "Least it did. ? = a guess (shared code). Boards within 250 m don't count.");
    set_text_if(t_foot, h);
    cmp_draw();
}
static void test_tick(void) {                     // 0.5 s: what the test is waiting for
    if (!P || T.st != T_LISTEN) return;
    uint32_t now = now_ms();
    if (T.self && !T.have_s) {                    // our advert in the sent log gives its hash and the local repeats
        for (int i = 0; i < P->ns; i++) if (P->sent[i].id > T.sent_id0 && P->sent[i].ptype == 4 && P->sent[i].route <= 1) {   // ours floods (a zero-hop one isn't it)
            T.s = P->sent[i]; T.have_s = true; memcpy(T.hash, T.s.hash, 8); T.have_hash = !zero8(T.hash); break; }
        if (!T.have_s && now - T.t0 > 10000) { T.st = T_FAIL; verdict_draw(); return; }
    } else if (T.self) {
        for (int i = 0; i < P->ns; i++) if (P->sent[i].id == T.s.id) { T.s = P->sent[i]; break; }
    }
    if (!T.self && !T.heard_here) {               // its advert heard here too (a contact's last-heard moves on an advert)
        const hx_contact_t *c = contact_by6(T.key6);
        if (c && T.heard0 && c->last_heard > T.heard0) {
            T.heard_here = true; T.here_snr = NAN; T.here_hops = HERE_UNSURE;
            // its copy in the packet log: the log doesn't say whose an advert is, so only its own hash, or the one
            // advert of the last 20 s when its hash isn't known yet (another node's advert there: unsure, not counted).
            // Its repeats share the hash: the copy with the fewest hops is the one heard straight from it, if any.
            P->npk = hx_get_packets(P->pk, HX_PKT_HIST);
            int b = -1; bool mixed = false;
            for (int i = 0; i < P->npk && i < HX_PKT_HIST && !mixed; i++) {
                const hx_pkt_t *p = &P->pk[i];
                if (p->tx || p->ptype != 4 || now - p->t_ms >= 20000 || (T.have_hash && memcmp(p->hash, T.hash, 8))) continue;
                if (b >= 0 && memcmp(p->hash, P->pk[b].hash, 8)) mixed = true;
                else if (b < 0 || p->hops < P->pk[b].hops) b = i;
            }
            if (b >= 0 && !mixed) { T.here_snr = P->pk[b].snr; T.here_hops = P->pk[b].hops; }
            if (T.local_only) T.t_end = now + 5000;
        }
    }
    // poll only when the server is free and no other tab's ask waits: a test poll must never replace that ask
    if (!T.local_only && srv_ok() && (int32_t)(now - T.t_next) >= 0 && !g_want && P->res.state != RX_ST_BUSY) {
        T.t_next = now + TEST_POLL_MS;
        if (T.have_hash) { memcpy(g_ask_hash, T.hash, 8); ask(1, RX_Q_PACKET); }
        else if (!T.self) { snprintf(g_ask_key, sizeof g_ask_key, "%s", T.key); ask(1, RX_Q_ADVERTS); }
    }
    if ((int32_t)(now - T.t_end) >= 0) test_end();   // wrap-safe: the ms clock is 32-bit (49.7 days)
}
static void test_result(void) {                   // a server answer for the Test tab arrived
    rx_result_t *r = &P->res;
    if (g_ask_q[0] && r->kind == RX_Q_FIND && r->state == RX_ST_DONE && g_find_seq && (int32_t)(r->seq - g_find_seq) > 0) {   // kept even if another tab is shown now
        P->nn = r->nn < RX_FIND_MAX ? r->nn : RX_FIND_MAX; memcpy(P->nodes, r->nodes, sizeof P->nodes);
    }
    if (r->state != RX_ST_DONE || T.st != T_LISTEN) return;
    if (r->kind == RX_Q_ADVERTS && !T.self && g_adv_seq && (int32_t)(r->seq - g_adv_seq) > 0) {
        int n = r->nadv < RX_ADV_MAX ? r->nadv : RX_ADV_MAX;
        if (!T.adv0_ok) { memcpy(P->adv0, r->adv, sizeof P->adv0); P->nadv0 = (uint8_t)n; T.adv0_ok = true; return; }
        for (int i = 0; i < n && !T.have_hash; i++) {   // newest first: the first hash not seen before is its new advert
            bool old = false; for (int k = 0; k < P->nadv0 && !old; k++) old = !memcmp(P->adv0[k], r->adv[i], 8);
            if (!old && !zero8(r->adv[i])) { memcpy(T.hash, r->adv[i], 8); T.have_hash = true; T.t_next = now_ms() + 3000; }
        }
    }
    if (r->kind == RX_Q_PACKET && T.have_hash && !memcmp(r->pk.hash, T.hash, 8)) {
        P->tf = r->pk; drop_me(&P->tf); T.got = true;
        if ((P->tf.nr || P->tf.nh) && !T.t_first) { T.t_first = now_ms(); T.t_end = T.t_first + TEST_AFTER_MS; }
    }
}
static void test_draw(void) { test_left(); if (t_other) olist_draw(); verdict_draw(); }
static void mode_cb(lv_event_t *e) { kb_hide(); ohint(NULL); t_other = (intptr_t)lv_event_get_user_data(e) != 0; test_draw(); }
static void test_close(void) { lv_obj_clean(t_mlay); lv_obj_clean(t_dlist); lv_obj_clean(t_tipbox); t_tips_h = 0; t_nid.set = false; }   // map lines point into the PSRAM block
static void build_test(lv_obj_t *b) {
    lv_obj_t *l = hud_card(b, 20, 0, 384, 458, "WHICH NODE", true);
    t_mode[0] = button(l, 0, 32, 176, 46, "This console", mode_cb, (void *)0, false);
    t_mode[1] = button(l, 188, 32, 176, 46, "Another node", mode_cb, (void *)1, false);
    t_selfp = plain(l, 0, 90, 364, 346);
    wrap(t_selfp, &hx_f14, C_SOFT, 0, 0, 364, "Sends one flood advert, then listens for who heard it and passed it on. You are asked first.");
    t_send = button(t_selfp, 0, 62, 364, 48, LV_SYMBOL_UPLOAD " Send one advert and listen", send_cb, NULL, true);
    t_wait = text(t_selfp, &hx_mono12, C_DIM, 0, 114, ""); one_line(t_wait, 364);
    t_othp = plain(l, 0, 90, 364, 346);
    t_field = field(t_othp, 0, 0, 250, "Name or key start", 31);
    lv_obj_add_event_cb(t_field, find_cb, LV_EVENT_READY, NULL);
    button(t_othp, 258, 0, 106, 48, "Find", find_cb, NULL, false);
    t_ohead = hud_label(t_othp, 0, 60, "");
    t_olist = vlist(t_othp, 0, 86, 364, 260);
    t_ohint = text(t_othp, &hx_f14, C_WARN, 0, 58, ""); lv_obj_set_size(t_ohint, 364, 24); lv_label_set_long_mode(t_ohint, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_bg_color(t_ohint, C_CARD, 0); lv_obj_set_style_bg_opa(t_ohint, LV_OPA_COVER, 0);   // covers the list's title
    lv_obj_add_flag(t_ohint, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(t_field, [](lv_event_t *) { ohint(NULL); }, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_flag(t_othp, LV_OBJ_FLAG_HIDDEN);
    // compared with the last test: over both panels, not clickable itself (taps reach the list and buttons under it)
    t_cmp = plain(l, 0, 90, 364, 346); no_click(t_cmp);
    t_ch = hud_label(t_cmp, 0, CMP_HEAD_Y, "COMPARED WITH YOUR LAST TEST");
    static const int CX[4] = {0, 136, 208, 280}, CW[4] = {136, 72, 72, 84};   // "12.3+ mi" and "\xE2\x96\xB2 +0.1 mi" fit
    t_chd[0] = rtext(t_cmp, &hx_mono12, C_DIM, CX[1], CMP_HEAD_Y + 20, CW[1], "LAST");
    t_chd[1] = rtext(t_cmp, &hx_mono12, C_DIM, CX[2], CMP_HEAD_Y + 20, CW[2], "NOW");
    t_chd[2] = rtext(t_cmp, &hx_mono12, C_DIM, CX[3], CMP_HEAD_Y + 20, CW[3], "CHANGE");
    static const char *const RN[4] = {"Heard directly", "Repeaters", "Observers", "Farthest"};
    for (int r = 0; r < 4; r++) {
        int y = CMP_ROW_Y + r * CMP_ROW_H;
        t_cr[r][0] = text(t_cmp, &hx_f14, C_TEXT, 0, y, RN[r]); one_line(t_cr[r][0], CW[0]);
        t_cr[r][1] = rtext(t_cmp, &hx_mono14, C_SOFT, CX[1], y + 1, CW[1], "-");
        t_cr[r][2] = rtext(t_cmp, &hx_mono14, C_TEXT, CX[2], y + 1, CW[2], "-");
        t_cr[r][3] = rtext(t_cmp, &hx_mono14, C_MUTE, CX[3], y + 1, CW[3], "");
    }
    t_vbox = plain(t_cmp, 0, CMP_BOX_Y, 364, 40); no_click(t_vbox);
    lv_obj_set_style_radius(t_vbox, 4, 0); lv_obj_set_style_border_width(t_vbox, 1, 0); lv_obj_set_style_bg_opa(t_vbox, LV_OPA_10, 0);
    t_vb1 = text(t_vbox, &hx_f14, C_TEXT, 10, 3, ""); one_line(t_vb1, 344);
    t_vb2 = text(t_vbox, &hx_mono12, C_SOFT, 10, 21, ""); one_line(t_vb2, 344);
    t_nfield = field(t_cmp, 0, CMP_BOX_Y + 44, 284, "What did you change? (for next test)", RX_NOTE_MAX - 1);   // ends at 346
    lv_obj_set_height(t_nfield, 44); lv_obj_set_style_text_font(t_nfield, &hx_f14, 0);
    lv_obj_add_event_cb(t_nfield, note_save_cb, LV_EVENT_READY, NULL);
    t_nsave = button(t_cmp, 290, CMP_BOX_Y + 44, 74, 44, "Save", note_save_cb, NULL, false);

    lv_obj_t *v = hud_card(b, 414, 0, 590, 458, NULL, true); lv_obj_set_style_pad_all(v, 0, 0);
    t_bar = box(v, 0, 0, 6, 456, C_LINE); lv_obj_set_style_radius(t_bar, 0, 0); lv_obj_set_style_border_width(t_bar, 0, 0);
    t_vhead = text(v, &hx_mono12, C_DIM, 24, 14, ""); one_line(t_vhead, 420);
    t_vtitle = text(v, &hx_ox32, C_TEXT, 24, 32, ""); one_line(t_vtitle, 424);
    t_stop = button(v, 454, 8, 120, 44, "Stop", [](lv_event_t *) { if (T.st == T_LISTEN) test_end(); }, NULL, false);
    for (int i = 0; i < 4; i++) {
        t_tile[i] = plain(v, 24 + i * 139, 80, 132, 62); no_click(t_tile[i]);
        lv_obj_set_style_radius(t_tile[i], 4, 0); lv_obj_set_style_border_width(t_tile[i], 1, 0); lv_obj_set_style_border_color(t_tile[i], C_LINE, 0);
        t_k[i] = text(t_tile[i], &hx_mono12, C_DIM, 8, 5, ""); one_line(t_k[i], 118);
        t_kv[i] = text(t_tile[i], &hx_ox24, C_TEXT, 8, 22, ""); one_line(t_kv[i], 116);
        t_kw[i] = rtext(t_tile[i], &hx_mono12, C_MUTE, 8, 40, 116, "");
    }
    t_map = plain(v, 24, COL_Y, MAP_W, MAP_H); no_click(t_map);
    lv_obj_set_style_radius(t_map, 4, 0); lv_obj_set_style_border_width(t_map, 1, 0); lv_obj_set_style_border_color(t_map, C_LINE, 0);
    lv_obj_set_style_bg_color(t_map, C_BG, 0); lv_obj_set_style_bg_opa(t_map, LV_OPA_50, 0);
    map_under_build(1, t_map, 1, 1, MAP_W - 4, MAP_H - 26);   // the map, above the key
    t_mlay = plain(t_map, 0, 0, MAP_W, MAP_H); no_click(t_mlay);
    t_mcred = text(t_map, &hx_mono12, C_MUTE, 2, MAP_H - 40, ""); one_line(t_mcred, MAP_W - 6);
    lv_obj_set_style_bg_color(t_mcred, C_BG, 0); lv_obj_set_style_bg_opa(t_mcred, LV_OPA_70, 0);
    text(t_map, &hx_mono12, C_DIM, 8, 6, "WHO PICKED IT UP");
    {   // the map's own key, each with its shape (colours alone can match in some themes): dot, dashed line, square
        static lv_point_precise_t kp[2] = {{0, 0}, {16, 0}};
        const int ky = MAP_H - 20, kc = ky + 8;
        dot(t_map, 12, kc, 8, C_GOOD, false); text(t_map, &hx_mono12, C_GOOD, 20, ky, "direct");
        lv_obj_t *kl = seg(t_map, kp, C_WARN, 2, true); lv_obj_set_pos(kl, 70, kc - 1); text(t_map, &hx_mono12, C_WARN, 90, ky, "likely");
        lv_obj_t *ks = dot(t_map, 144, kc, 8, C_SOFT, false); lv_obj_set_style_radius(ks, 1, 0);
        t_mleg = text(t_map, &hx_mono12, C_SOFT, 152, ky, "further on");
    }
    t_dh = hud_label(v, COL_X, COL_Y, "HEARD IT DIRECTLY");
    t_dlist = vlist(v, COL_X, COL_Y + 22, COL_W, 4 * DROW);         // whole rows only: one more scrolls, never shows half
    t_tiph = hud_label(v, 24, 92, "WHAT TO TRY");
    t_tipbox = vlist(v, 24, 116, 548, 290); t_tips_h = 0;
    t_sfleg = text(v, &hx_mono12, C_MUTE, 24, 406, ""); one_line(t_sfleg, 340);
    t_sfl[0] = text(v, &hx_mono12, C_GOOD, 370, 406, "10 or more");
    t_sfl[1] = text(v, &hx_mono12, C_WARN, 460, 406, "5-10");
    t_sfl[2] = text(v, &hx_mono12, C_BAD, 500, 406, "under 5");
    t_foot = text(v, &hx_mono12, C_MUTE, 24, 424, ""); one_line(t_foot, 548);
}

// ---- shared by Who hears you, Sent log and Trace ----
// An SNR coloured by how far it is above the weakest signal the mesh's spreading factor can read (rx_snr_limit, as
// Scope): green 10 dB or more to spare, amber 5 to 10, red under 5. Not finite: muted.
static lv_color_t margin_col(float snr, int sf) {
    if (!isfinite(snr)) return C_MUTE;
    double m = snr - rx_snr_limit(sf);
    return m >= 10 ? C_GOOD : m >= 5 ? C_WARN : C_BAD;
}
// The place of the first contact using this path code (hs 1..3 bytes); *guess when the code doesn't name one
// repeater for sure (1-byte, or shared by several contacts), as code_name() marks it.
static pt_t code_pt(const uint8_t *c, int hs, bool *guess) {
    if (hs < 1 || hs > 3) hs = 1;
    if (guess) *guess = hs < 2 || ui_prefix_users(c, hs) != 1;
    for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, c, hs)) return contact_pt(&s_oc[i]);
    return mk_pt(false, 0, 0);
}
// "8.1 mi" from here to q (rounded down: the least), "" when either end isn't placed.
static void km_txt(char *o, size_t n, pt_t a, pt_t b) { double d = km_pt(a, b); if (d < 0) { if (n) o[0] = 0; } else rx_dist(o, n, d, !prefs()->km, false); }

// ================= 3. Who hears you =================
static lv_obj_t *h_list[2], *h_note[2], *h_comp, *h_foot, *h_ask, *h_key;
static uint32_t h_disc_seq = (uint32_t)-1, h_asked_ms;
static bool h_asked_links, h_links_answered;     // answered: the server replied to our links ask (links or an error)
static char h_links_err[72];                     // its error, kept so another tab's ask never hides why there are no links
static void hrow(lv_obj_t *p, int y, const char *name, const char *sub, const char *val, lv_color_t vc) {
    lv_obj_t *r = row(p, y, 262); lv_obj_set_height(r, 52);
    ctext(r, &hx_f16, C_TEXT, 0, 4, 196, name);
    lv_obj_t *s = text(r, &hx_mono12, C_DIM, 0, 28, sub); one_line(s, 196);
    if (val[0]) { lv_obj_t *v = text(r, &hx_mono14, vc, 200, 14, val); one_line(v, 62); }
}
static int idx_cmp_side;
static int link_cmp(const void *a, const void *b) {
    const rx_link_t *x = &P->links.l[*(const uint8_t *)a], *y = &P->links.l[*(const uint8_t *)b];
    uint32_t vx = idx_cmp_side ? x->we : x->they, vy = idx_cmp_side ? y->we : y->they;
    return vx < vy ? 1 : vx > vy ? -1 : 0;
}
// Compass: the farthest place (in the chosen unit) heard in each of 8 directions from this console (both ends' positions known).
static double h_far[8]; static lv_obj_t *h_cred;
static void far_add(pt_t me, pt_t q) {
    double d = km_pt(me, q); if (d < 0) return;
    double r = M_PI / 180;
    double y = sin((q.lo - me.lo) * r) * cos(q.la * r), x = cos(me.la * r) * sin(q.la * r) - sin(me.la * r) * cos(q.la * r) * cos((q.lo - me.lo) * r);
    double brg = fmod(atan2(y, x) / r + 360 + 22.5, 360);
    int s = (int)(brg / 45) & 7; double u = km_to_unit(d); if (u > h_far[s]) h_far[s] = u;
}
static void compass_draw(pt_t me) {
    lv_obj_clean(h_comp);
    const int CX = 180, CY = 180; double R = 130; under_t un; bool &mapped = un.on;
    double mx = 0; int best = 0;
    for (int i = 0; i < 8; i++) if (h_far[i] > mx) { mx = h_far[i]; best = i; }
    // three rings at round distances: the step is 1, 1.5, 2, 3 or 5 x 10^n, the outer ring three steps out
    static const double ST[] = {1, 1.5, 2, 3, 5, 10};
    double p10 = mx > 0 ? pow(10, floor(log10(mx / 3))) : 1, top = 30 * p10;
    for (int i = 0; i < 6; i++) if (3 * ST[i] * p10 >= mx) { top = 3 * ST[i] * p10; break; }
    if (me.ok && map_on()) {                      // on the map: this console in the middle, rings at a whole map zoom
        double out = prefs()->km ? top / 1.609344 : top; if (mx <= 0) out = 9;
        int z = hx_zoom_fit(me.la, out, 142, MAP_UNDER_ZMIN, map_under_zmax());
        if (z >= 0 && map_under_show(2, me.la, me.lo, z, CX, CY - 24)) { mapped = true; R = out / hx_mi_px(me.la, 256.0 * (1u << z)); set_text_if(h_cred, map_credit()); }
    }
    for (int i = 0; i < 3 && (mx > 0 || !mapped); i++) { lv_obj_t *o = dot(h_comp, CX, CY, (int)lround((i + 1) * R * 2 / 3), mapped ? C_FAINT : C_LINE, true); lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); }
    show_if(h_cred, mapped);
    if (!mapped) text(h_comp, &hx_mono12, C_DIM, CX - 4, CY - (int)R - 20, "N");
    if (!me.ok || mx <= 0) {
        dot(h_comp, CX, CY, 12, mapped ? C_TEXT : C_MINE, false);
        wrap(h_comp, &hx_f14, C_MUTE, 0, 350, 358, !me.ok ? "Needs this console's GPS position." : "No positions known yet for who hears you.");
        return;
    }
    for (int i = 0; i < 8; i++) {
        if (h_far[i] <= 0) continue;
        double a = i * M_PI / 4, r = h_far[i] * R / top;
        P->spoke[i][0] = { (lv_value_precise_t)CX, (lv_value_precise_t)CY };
        P->spoke[i][1] = { (lv_value_precise_t)(CX + r * sin(a)), (lv_value_precise_t)(CY - r * cos(a)) };
        seg(h_comp, P->spoke[i], C_ACC, 6, false);
    }
    dot(h_comp, CX, CY, 12, mapped ? C_TEXT : C_MINE, false);
    char t[48]; rx_dist(t, sizeof t, prefs()->km ? h_far[best] : h_far[best] / 0.621371, !prefs()->km, true);
    double a = best * M_PI / 4, r = h_far[best] * R / top;
    int lx = (int)(CX + r * sin(a)) + (sin(a) < -0.1 ? -70 : 8), ly = (int)(CY - r * cos(a)) - 18;
    if (!mapped && ly < CY - R - 6 && lx < CX + 24 && lx > CX - 80) lx = sin(a) < -0.1 ? CX - 86 : CX + 24;   // clear of the N
    lv_obj_t *l = text(h_comp, &hx_mono12, C_SOFT, lx < 0 ? 0 : lx > 290 ? 290 : lx, ly < 0 ? 0 : ly, t); (void)l;
    if (top >= 30) snprintf(t, sizeof t, "rings %.0f / %.0f / %.0f %s", top / 3, top * 2 / 3, top, dist_unit());   // %g turns 2000 into 2e+03
    else snprintf(t, sizeof t, "rings %.3g / %.3g / %.3g %s", top / 3, top * 2 / 3, top, dist_unit());
    text(h_comp, &hx_mono12, C_MUTE, 0, 350, t);
}
static void hears_draw(void) {
    if (!P) return;
    for (int i = 0; i < 2; i++) lv_obj_clean(h_list[i]);
    hx_get_discover(&P->disc);
    pt_t me = my_pos(); memset(h_far, 0, sizeof h_far);
    int y[2] = {0, 0}, sf = sf_now(); bool any_listen = false;
    char sub[64], val[16], km[16];
    int nd = P->disc.n < HX_DISC_MAX ? P->disc.n : HX_DISC_MAX;
    bool links = srv_ok() && P->links_ok, seen[RX_LINKS_MAX] = {false};
    rx_links_t *L = &P->links;
    int n = links ? (L->n < RX_LINKS_MAX ? L->n : RX_LINKS_MAX) : 0;
    for (int i = 0; i < nd; i++) {                // nearby answers first: fresh, from this console's own question
        const hx_disc_t *d = &P->disc.r[i];
        const hx_contact_t *c = contact_by6(d->pre);
        char nm[RX_NAME_MAX], k8[9]; if (c && c->name[0]) snprintf(nm, sizeof nm, "%s", c->name); else hexs(nm, sizeof nm, d->pre, 4);
        hexs(k8, sizeof k8, d->pre, 4);
        int li = -1;                              // the same repeater in the server's links: one row, both counts
        for (int j = 0; j < n && li < 0; j++) if (L->l[j].key[0] ? !strncmp(L->l[j].key, k8, 8) : !strcmp(L->l[j].name, nm)) li = j;   // a name alone only when the server gave no key
        if (li >= 0) seen[li] = true;
        float th = d->their4 / 4.0f, us = d->our4 / 4.0f;
        pt_t at = contact_pt(c); km_txt(km, sizeof km, me, at);
        const char *dot = km[0] ? " \xC2\xB7 " : "";
        if (li >= 0) snprintf(sub, sizeof sub, "nearby \xC2\xB7 %lux%s%s", (unsigned long)L->l[li].they, dot, km); else snprintf(sub, sizeof sub, "nearby, not signed%s%s", dot, km);
        snprintf(val, sizeof val, "%+.1f", th); hrow(h_list[0], y[0], nm, sub, val, margin_col(th, sf)); y[0] += 54;
        if (li >= 0) snprintf(sub, sizeof sub, "just now \xC2\xB7 %lux%s%s", (unsigned long)L->l[li].we, dot, km); else snprintf(sub, sizeof sub, "answered just now%s%s", dot, km);
        snprintf(val, sizeof val, "%+.1f", us); hrow(h_list[1], y[1], nm, sub, val, margin_col(us, sf)); y[1] += 54;
        far_add(me, at);
    }
    if (links) {
        int nd2 = L->nd < 8 ? L->nd : 8;
        uint8_t ix[RX_LINKS_MAX];
        for (int side = 0; side < 2; side++) {
            int k = 0; for (int i = 0; i < n; i++) if (!seen[i] && (side ? L->l[i].we > 0 : L->l[i].they > 0)) ix[k++] = (uint8_t)i;
            idx_cmp_side = side; qsort(ix, k, 1, link_cmp);
            for (int j = 0; j < k; j++) {
                const rx_link_t *l = &L->l[ix[j]];
                uint32_t c = side ? l->we : l->they; lv_color_t vc = C_SOFT;
                bool listen = !side && l->obs && !l->we;   // an observer that repeats nothing: nothing to hear back
                if (listen) any_listen = true;
                km_txt(km, sizeof km, me, mk_pt(l->placed, l->lat, l->lon));
                const char *dot = km[0] ? " \xC2\xB7 " : "";
                if (listen) snprintf(sub, sizeof sub, "listening only%s%s", dot, km);
                else snprintf(sub, sizeof sub, side ? "you heard it %lux%s%s" : "heard you %lux%s%s", (unsigned long)c, dot, km);
                snprintf(val, sizeof val, "%lux", (unsigned long)c);
                if (!side) for (int d = 0; d < nd2; d++) if (!strncmp(L->d[d].name, l->name, RX_NAME_MAX) && L->d[d].has_snr && isfinite(L->d[d].snr)) {
                    snprintf(val, sizeof val, "%+.1f", L->d[d].snr); vc = margin_col(L->d[d].snr, sf); }
                hrow(h_list[side], y[side], l->name, sub, val, vc); y[side] += 54;
                if (!side) far_add(me, mk_pt(l->placed, l->lat, l->lon));   // how far it gets out: those that heard us
            }
        }
        if (L->more) {
            char m[48]; snprintf(m, sizeof m, "+%u more not shown", L->more);
            for (int s = 0; s < 2; s++) { lv_obj_t *t = text(h_list[s], &hx_f14, C_MUTE, 0, y[s] + 8, m); one_line(t, 260); y[s] += 30; }
        }
        if (any_listen) wrap(h_list[0], &hx_f14, C_MUTE, 0, y[0] + 8, 256, "Listening only: an observer that wasn't seen "
                             "repeating anything in this time, so there is nothing to hear back from it.");
    } else if (!srv_ok()) {                       // alone: repeaters and rooms this console reaches on a direct route
        hx_status_t st; hx_get_status(&st);
        for (int i = 0; i < s_oc_n && y[1] < 54 * 24; i++) {
            if (s_oc[i].path_len != 0 || !infra(s_oc[i].type)) continue;
            bool dup = false; for (int j = 0; j < nd && !dup; j++) dup = !memcmp(P->disc.r[j].pre, s_oc[i].pub, 6);   // its row is above
            if (dup) continue;
            char a[12]; ago(a, sizeof a, st.clock, s_oc[i].last_heard);
            km_txt(km, sizeof km, me, contact_pt(&s_oc[i]));
            snprintf(sub, sizeof sub, "direct \xC2\xB7 %s ago%s%s", a, km[0] ? " \xC2\xB7 " : "", km);
            hrow(h_list[1], y[1], s_oc[i].name, sub, "", C_TEXT); y[1] += 54;
            far_add(me, contact_pt(&s_oc[i]));
        }
    }
    bool busy = srv_ok() && mine_busy(2);
    if (!y[0]) wrap(h_list[0], &hx_f14, C_MUTE, 0, 4, 260, busy ? "Asking the server..." : srv_ok() ? "Nobody reported hearing you yet." : "No answers yet. Tap Ask nearby now.");
    if (!y[1]) wrap(h_list[1], &hx_f14, C_MUTE, 0, 4, 260, busy ? "Asking the server..." : "Nothing heard directly yet.");
    compass_draw(me);
    char kt[64]; snprintf(kt, sizeof kt, "SF%d: green 10+ dB to spare, amber 5-10, red <5", sf); set_text_if(h_key, kt);
    char f[260];                                  // the server's name is in the page header: a long one here would cut the limits off
    static const char ASKN[] = "Ask nearby asks the repeaters in direct range how well they hear you: once a minute at most, and their answers aren't signed.";
    if (no_server()) snprintf(f, sizeof f, "No server set: these lists come from this console only. %s", ASKN);
    else if (no_wifi()) snprintf(f, sizeof f, "No Wi-Fi: only this console's own answers for now. %s", ASKN);
    else if (mine_error(2)) { char e[120]; err_txt(e, sizeof e); snprintf(f, sizeof f, "Links: %s. %s", e, ASKN); }
    else if (P->links_ok && !P->links.known) {   // not a fault: a companion never repeats, so its code is in nobody's route; only the server's list is missing
        uint8_t k[32]; my_key(k); hx_status_t st; hx_get_status(&st); char cd[8]; hexs(cd, sizeof cd, k, st.path_hash >= 1 && st.path_hash <= 3 ? st.path_hash : 2);
        snprintf(f, sizeof f, "Nothing is wrong: the server can't tell path code %s apart, so it lists no links. This console never repeats, so messages aren't affected. Ask nearby still works.", cd);
    }
    else if (P->links_ok) snprintf(f, sizeof f, "Links from the last %u day%s, from the server%s. %s", P->links.days, P->links.days == 1 ? "" : "s", P->links.partial ? " (busy node: a partial count)" : "", ASKN);
    else if (h_links_answered && !mine_busy(2)) snprintf(f, sizeof f, "Links: %s. %s", h_links_err[0] ? h_links_err : "That didn't work", ASKN);   // failed, then another tab's ask
    else snprintf(f, sizeof f, "Asking %s for links... %s", P->res.host, ASKN);
    set_text_if(h_foot, f);
}
static void ask_nearby_cb(lv_event_t *) {
    hx_disc_res_t d; hx_get_discover(&d);
    uint32_t now = now_ms();
    if (d.sent && now - d.t_sent_ms < HX_DISC_GAP_MS) { char m[64]; snprintf(m, sizeof m, "Once a minute: ask again in %lu s", (unsigned long)((HX_DISC_GAP_MS - (now - d.t_sent_ms)) / 1000 + 1)); toast(m); return; }
    hx_cmd_discover(); h_asked_ms = now ? now : 1;
}
static void hears_show(bool opening);
// The links are asked once, or once a server is there when there was none. Again only when another tab's ask took
// over: at once if ours was replaced before it was answered, else (it failed) only when the tab is opened again, so a
// test's polls running meanwhile never make the tick ask again every few seconds (and replace those polls).
static bool links_due(bool opening) {
    if (!srv_ok() || P->links_ok) return false;
    if (!h_asked_links) return true;
    return g_owner != 2 && (opening || !h_links_answered);
}
static void hears_tick(void) {
    hx_disc_res_t d; hx_get_discover(&d);
    uint32_t now = now_ms(), left = 0; char b[48];
    if (d.sent && now - d.t_sent_ms < HX_DISC_GAP_MS) left = (HX_DISC_GAP_MS - (now - d.t_sent_ms)) / 1000 + 1;
    else if (h_asked_ms && now - h_asked_ms < 3000) left = HX_DISC_GAP_MS / 1000;
    if (left) snprintf(b, sizeof b, LV_SYMBOL_WIFI " Again in %lu s", (unsigned long)left); else snprintf(b, sizeof b, LV_SYMBOL_WIFI " Ask nearby now");
    btn_text(h_ask, b); enable(h_ask, !left);
    if (links_due(false)) { h_disc_seq = d.seq; hears_show(false); return; }   // e.g. the server came back after the page opened
    if (d.seq != h_disc_seq) { h_disc_seq = d.seq; hears_draw(); }
}
static void hears_show(bool opening) {
    if (links_due(opening)) {
        uint8_t k[32]; my_key(k); hexs(g_ask_key, sizeof g_ask_key, k, 32);
        h_asked_links = true; h_links_answered = false; h_links_err[0] = 0; ask(2, RX_Q_LINKS);
    }
    hears_draw();
}
static void build_hears(lv_obj_t *b) {
    for (int side = 0; side < 2; side++) {
        lv_obj_t *c = hud_card(b, 20 + side * 302, 0, 292, 394, side ? "YOU HEAR THEM" : "THEY HEAR YOU", true);
        h_list[side] = vlist(c, 0, 28, 272, 312);
        h_note[side] = text(c, &hx_mono12, C_MUTE, 0, 350, side ? "SNR here or times heard \xC2\xB7 distance" : "SNR there or times heard \xC2\xB7 distance"); one_line(h_note[side], 270);
    }
    lv_obj_t *k = hud_card(b, 624, 0, 380, 394, "HOW FAR, EACH WAY", true);
    map_under_build(2, k, 0, 24, 358, 302);           // the map, under the rings
    h_comp = plain(k, 0, 0, 358, 372); no_click(h_comp);
    h_cred = text(k, &hx_mono12, C_MUTE, 2, 310, ""); lv_obj_set_style_bg_color(h_cred, C_CARD, 0); lv_obj_set_style_bg_opa(h_cred, LV_OPA_80, 0);
    lv_obj_set_style_pad_hor(h_cred, 3, 0); lv_obj_add_flag(h_cred, LV_OBJ_FLAG_HIDDEN);
    h_key = text(k, &hx_mono12, C_MUTE, 0, 332, ""); one_line(h_key, 358);
    lv_obj_t *f = hud_card(b, 20, 402, 984, 56, NULL, true);
    h_foot = text(f, &hx_f14, C_SOFT, 4, -4, ""); lv_obj_set_size(h_foot, 760, 38); lv_label_set_long_mode(h_foot, LV_LABEL_LONG_MODE_DOTS);
    h_ask = button(f, 774, -6, 190, 44, LV_SYMBOL_WIFI " Ask nearby now", ask_nearby_cb, NULL, false);
}

// ================= 4. Sent log =================
// Each row: the repeaters heard picking it up straight from this console (SNR here, coloured by margin) and, when
// both places are known, how far each one is (a 1-byte or shared code: "likely"). Only echoes hides the rest.
static lv_obj_t *s_list, *s_stat, *s_seg[2];
static bool s_only;                                // Only echoes
static void sent_row_cb(lv_event_t *e);
static void sent_seg_style(void) {
    for (int i = 0; i < 2; i++) {
        bool on = (i == 1) == s_only;
        lv_obj_set_style_bg_color(s_seg[i], on ? C_ACC : C_BG, 0);
        lv_obj_set_style_border_color(s_seg[i], on ? C_ACC : C_LINE, 0);
        lv_obj_set_style_text_color(s_seg[i], on ? C_ON_ACC : C_TEXT, 0);
    }
}
static void sent_draw(void) {
    if (!P) return;
    lv_obj_clean(s_list); sent_seg_style();
    char t[64], km[24];
    pt_t me = my_pos(); int sf = sf_now(), y = 0, echoed = 0, ns = P->ns < RX_SENT_MAX ? P->ns : RX_SENT_MAX;
    double far = -1; bool far_g = false;
    for (int i = 0; i < ns; i++) {
        const rx_sent_t *s = &P->sent[i];
        int n = s->n_by < RX_BY_MAX ? s->n_by : RX_BY_MAX;
        if (n) echoed++;
        for (int j = 0; j < n; j++) {               // the farthest echo of the whole log (a sure one beats a likely one)
            bool g; double d = km_pt(me, code_pt(s->by[j].code, s->by[j].hs == 1 ? 1 : 2, &g));
            if (d >= 0 && (far < 0 || (far_g && !g) || (far_g == g && d > far))) { far = d; far_g = g; }
        }
        if (s_only && !n) continue;
        lv_obj_t *r = tap_row(s_list, y, 950, 54, sent_row_cb, i); y += 56;
        clock_or_ago(t, sizeof t, s->t, s->t_ms); lv_obj_t *a = text(r, &hx_mono14, C_TEXT, 0, 16, t); one_line(a, 90);
        ctext(r, &hx_f16, C_TEXT, 96, 14, 210, s->what);
        int x = 316;
        if (!n) text(r, &hx_f14, C_MUTE, x, 16, s->route >= 2 ? "no echo (normal for a direct message)" : "no echo heard");
        for (int j = 0; j < n; j++) {               // chips end before the arrow; room is kept for "+N more" while more follow
            int hs = s->by[j].hs == 1 ? 1 : 2;
            char nm[48]; bool g; code_name(nm, sizeof nm, s->by[j].code, hs, &g, 16);
            float sn = s->by[j].snr4 / 4.0f; bool has = s->by[j].snr4 != -128;
            if (has) snprintf(t, sizeof t, "%s  %+.1f", nm, sn); else snprintf(t, sizeof t, "%s", nm);
            lv_obj_t *ch = chip(r, x, 2, t, has ? margin_col(sn, sf) : C_MUTE, g);   // no SNR (grey): only heard further on
            int w = width_of(ch);
            if (x + w > (j + 1 < n ? 820 : 910)) { lv_obj_delete(ch); snprintf(t, sizeof t, "+%d more", n - j); chip(r, x, 2, t, C_LINE, false); break; }
            bool pg; km_txt(km, sizeof km, me, code_pt(s->by[j].code, hs, &pg));
            if (km[0]) {                            // under its chip, never wider than it
                char d[40]; snprintf(d, sizeof d, pg ? "likely %s" : "%s", km);
                lv_obj_t *l = text(r, &hx_mono12, pg ? C_MUTE : C_DIM, x + 4, 34, d); one_line(l, w - 4);
            }
            x += w + 8;
        }
        text(r, &hx_f20, C_MUTE, 922, 12, LV_SYMBOL_RIGHT);
    }
    if (!ns) text(s_list, &hx_f16, C_MUTE, 4, 10, "Nothing sent yet since the console started.");
    else if (!y) text(s_list, &hx_f16, C_MUTE, 4, 10, "No echoes heard yet. Tap All to see every packet.");
    char fd[32] = "-"; if (far >= 0) { char d[24]; rx_dist(d, sizeof d, far, !prefs()->km, true); snprintf(fd, sizeof fd, far_g ? "likely %s" : "%s", d); }
    snprintf(t, sizeof t, "%d", ns);
    char st[200];
    snprintf(st, sizeof st, "SENT %s%s  \xC2\xB7  ECHO HEARD ON %d (%d%%)  \xC2\xB7  FARTHEST ECHO %s%s", t, ns >= RX_SENT_MAX ? " (newest 24 kept)" : "",
             echoed, ns ? echoed * 100 / ns : 0, fd, me.ok ? "" : " (needs GPS)");
    set_text_if(s_stat, st);
}
static void sent_seg_cb(lv_event_t *e) { s_only = (intptr_t)lv_event_get_user_data(e) != 0; sent_draw(); }
static void build_sent(lv_obj_t *b) {
    lv_obj_t *c = hud_card(b, 20, 0, 984, 458, NULL, true);
    wrap(c, &hx_f14, C_SOFT, 4, 0, 690, "What this console sent, and the repeaters it heard pick each one up straight from it "
         "in the first 30 s. Only its own packets: it never repeats. Tap a row to follow it.");
    s_seg[0] = button(c, 724, -2, 90, 40, "All", sent_seg_cb, (void *)(intptr_t)0, false);
    s_seg[1] = button(c, 820, -2, 144, 40, "Only echoes", sent_seg_cb, (void *)(intptr_t)1, false);
    s_stat = text(c, &hx_mono12, C_SOFT, 4, 46, ""); one_line(s_stat, 956);
    static const char *const hd[] = { "TIME", "WHAT", "PICKED UP BY  (SNR HERE \xC2\xB7 DISTANCE)" };
    static const int hx[] = { 4, 100, 320 };
    for (int i = 0; i < 3; i++) text(c, &hx_mono12, C_DIM, hx[i], 68, hd[i]);
    s_list = vlist(c, 4, 86, 960, 318);
    wrap(c, &hx_f14, C_MUTE, 4, 408, 956, "No echo is normal: it means this console didn't hear a repeat, not that the packet "
         "was lost. ? and \"likely\" mark a guess (a shared path code). Every distance is the least it got.");
}

// ================= 5. Trace =================
// A trace goes along exactly the route picked and back; each repeater adds the SNR it heard it at. The trace slot is
// shared with the field test and the packet details, so the page follows only its own trace (send time and path).
static uint8_t tr_code[TRACE_ROUTE_MAX][2]; static int tr_n;
static struct { bool posted, have0; uint8_t path[HX_TRACE_MAX * 2]; int n; uint32_t seq0, t_post, start0, seen; } TQ;
static lv_obj_t *tr_chips, *tr_send, *tr_rows, *tr_sum, *tr_pick, *tr_plist, *tr_add, *tr_wbox, *tr_wt, *tr_wb, *tr_key;
static void trace_tick(void);
static void tr_weak(lv_color_t c, const char *title, const char *body);
static void tr_route_draw(void) {
    lv_obj_clean(tr_chips);
    int x = 0; char nm[48], t[64];
    int maxc = tr_n <= 3 ? 16 : tr_n == 4 ? 8 : 0;     // a long route shows shorter names (codes alone from 5) so it fits
    lv_obj_t *c = chip(tr_chips, x, 0, "YOU", C_MINE, false); x += width_of(c) + 8;
    for (int i = 0; i < tr_n; i++) {
        text(tr_chips, &hx_f16, C_DIM, x, 4, LV_SYMBOL_RIGHT); x += 22;
        char cd[8]; hexs(cd, sizeof cd, tr_code[i], 2);
        bool g; code_name(nm, sizeof nm, tr_code[i], 2, &g, maxc ? maxc : 1);
        if (maxc) snprintf(t, sizeof t, "%s %s", cd, nm); else snprintf(t, sizeof t, "%s%s", cd, g ? "?" : "");
        c = chip(tr_chips, x, 0, t, C_ACC, g); x += width_of(c) + 8;
    }
    if (tr_n) { text(tr_chips, &hx_f16, C_DIM, x, 4, LV_SYMBOL_RIGHT); x += 22; chip(tr_chips, x, 0, "back to YOU", C_MINE, false); }
    else text(tr_chips, &hx_f14, C_MUTE, x, 6, "Add the repeaters in order, nearest first.");
    lv_obj_update_layout(tr_chips); lv_obj_scroll_to_x(tr_chips, LV_COORD_MAX, LV_ANIM_OFF);   // the newest end in view
    enable(tr_add, tr_n < TRACE_ROUTE_MAX);
    snprintf(t, sizeof t, "SF%d: green 10+ dB to spare, amber 5-10, red <5", sf_now());
    char k[160]; snprintf(k, sizeof k, "%s \xC2\xB7 ? likely (shared code) \xC2\xB7 only the route's repeaters see a trace", t); set_text_if(tr_key, k);
    if (P) trace_tick();                           // Send's state follows the route at once, not on the next poll
}
static void tr_pick_close(void) { lv_obj_clean(tr_plist); lv_obj_add_flag(tr_pick, LV_OBJ_FLAG_HIDDEN); }
static void tr_pick_cb(lv_event_t *e) {
    intptr_t i = (intptr_t)lv_event_get_user_data(e);
    if (P && i >= 0 && i < P->nproc && tr_n < TRACE_ROUTE_MAX) memcpy(tr_code[tr_n++], P->proc[i].pub, 2);
    tr_pick_close(); tr_route_draw();
}
static void tr_add_cb(lv_event_t *) {
    if (!P) return;
    lv_obj_clean(tr_plist);
    int y = 0, n = 0; hx_status_t st; hx_get_status(&st);
    P->nproc = 0;
    for (int i = 0; i < s_oc_n && n < 40; i++) {
        if (s_oc[i].type != 2) continue;          // repeaters only: they answer a trace
        const hx_contact_t *c = &P->proc[n]; P->proc[n] = s_oc[i]; P->nproc = n + 1;
        lv_obj_t *r = tap_row(tr_plist, y, 950, 48, tr_pick_cb, n); y += 50; n++;
        char cd[8], a[12], m[64]; hexs(cd, sizeof cd, c->pub, 2); ago(a, sizeof a, st.clock, c->last_heard);
        text(r, &hx_mono14, C_ACC, 4, 14, cd);
        ctext(r, &hx_f16, C_TEXT, 70, 12, 420, c->name);
        bool sh = ui_prefix_users(c->pub, 2) >= 2;
        snprintf(m, sizeof m, "heard %s ago%s", a, sh ? " \xC2\xB7 code shared: could be either" : "");
        lv_obj_t *l = text(r, &hx_mono12, sh ? C_WARN : C_DIM, 510, 16, m); one_line(l, 430);
    }
    if (!n) text(tr_plist, &hx_f16, C_MUTE, 4, 8, "No repeaters in your contacts yet.");
    lv_obj_remove_flag(tr_pick, LV_OBJ_FLAG_HIDDEN); lv_obj_scroll_to_y(tr_plist, 0, LV_ANIM_OFF);
}
static void tr_send_cb(lv_event_t *) {
    if (!tr_n) { toast("Add at least one repeater first"); return; }
    hx_trace_t t; hx_get_trace(&t); uint32_t now = now_ms();
    if (t.state == HX_TR_WAIT) { toast("A trace is still on its way. Wait for it to come back."); return; }
    if (t.t_start_ms && now - t.t_start_ms < HX_TRACE_GAP_MS) { char m[64]; snprintf(m, sizeof m, "One trace per 15 s: try again in %lu s", (unsigned long)((HX_TRACE_GAP_MS - (now - t.t_start_ms)) / 1000 + 1)); toast(m); return; }
    TQ.n = 0;                                      // out along the route, then back the same way
    for (int i = 0; i < tr_n; i++) memcpy(TQ.path + 2 * TQ.n++, tr_code[i], 2);
    for (int i = tr_n - 2; i >= 0; i--) memcpy(TQ.path + 2 * TQ.n++, tr_code[i], 2);
    TQ.seq0 = t.seq; TQ.t_post = now; TQ.posted = true; TQ.have0 = false; TQ.seen = (uint32_t)-1;
    hx_cmd_trace(TQ.path, TQ.n, 2);
    lv_obj_clean(tr_rows);
    set_text_if(tr_sum, "Sending the trace..."); tr_weak(C_LINE, "Weakest step", "Shown when the trace comes back.");
}
static void step_names(const hx_trace_t *t, int k, char *ca, char *cb, size_t n, int maxc = 24) {
    if (k) code_name(ca, n, t->path + 2 * (k - 1), 2, NULL, maxc); else snprintf(ca, n, "You");
    code_name(cb, n, t->path + 2 * k, 2, NULL, maxc);
}
static void tr_weak(lv_color_t c, const char *title, const char *body) {   // the right-hand box: the weakest step
    lv_obj_set_style_border_color(tr_wbox, c, 0); lv_obj_set_style_bg_color(tr_wbox, c, 0);
    set_text_if(tr_wt, title); lv_obj_set_style_text_color(tr_wt, c, 0); set_text_if(tr_wb, body);
}
static void tr_res_draw(const hx_trace_t *t) {
    lv_obj_clean(tr_rows);
    int N = t->n, n = (N + 1) / 2; float wv = 1e9f; int wk = -1;
    if (t->hs != 2 || N < 1 || N > HX_TRACE_MAX) { tr_weak(C_LINE, "", ""); return; }
    float out[HX_TRACE_MAX], back[HX_TRACE_MAX]; bool ho[HX_TRACE_MAX], hb[HX_TRACE_MAX], wb = false;
    for (int k = 0; k < n; k++) {                  // step k: node k-1 (you at -1) to node k; back: index 2n-1-k
        int bi = 2 * n - 1 - k;
        ho[k] = t->state == HX_TR_DONE && k < t->snr_n && k <= N;
        hb[k] = t->state == HX_TR_DONE && bi < t->snr_n && bi <= N;
        out[k] = ho[k] ? t->snr4[k] / 4.0f : 0; back[k] = hb[k] ? t->snr4[bi] / 4.0f : 0;
        if (ho[k] && out[k] < wv) { wv = out[k]; wk = k; wb = false; }
        if (hb[k] && back[k] < wv) { wv = back[k]; wk = k; wb = true; }
    }
    int sf = sf_now(); double fl = rx_snr_limit(sf);
    char ca[48], cb[48], l[112], v[16], km[24];
    pt_t prev = my_pos(); double tot = 0; bool tot_ok = true, tot_g = false, prev_g = false;
    for (int k = 0; k < n; k++) {
        lv_obj_t *w = row(tr_rows, k * 42, 610); lv_obj_set_height(w, 40);
        if (k == wk) {                             // the weakest step: tinted in its margin colour
            lv_obj_set_style_bg_color(w, margin_col(wv, sf), 0); lv_obj_set_style_bg_opa(w, LV_OPA_10, 0);
        }
        step_names(t, k, ca, cb, sizeof ca, 16);
        snprintf(l, sizeof l, "%s \xE2\x86\x92 %s", ca, cb);
        lv_obj_t *s = text(w, &hx_f16, C_TEXT, 4, 10, l); one_line(s, 360);
        bool g; pt_t at = code_pt(t->path + 2 * k, 2, &g);
        double d = km_pt(prev, at);                // a hop's length: both ends placed (a shared code: likely)
        if (d >= 0) {
            rx_dist(km, sizeof km, d, !prefs()->km, false); tot += d; tot_g = tot_g || g || prev_g;
            lv_obj_t *kl = text(w, &hx_mono14, g ? C_MUTE : C_SOFT, 370, 12, km); one_line(kl, 72);
            if (g) text(w, &hx_mono12, C_MUTE, 370 + width_of(kl) + 2, 12, "?");
        } else { text(w, &hx_mono14, C_MUTE, 370, 12, "-"); tot_ok = false; }
        prev_g = g; prev = at;
        const char *none = t->state == HX_TR_WAIT ? "..." : "-";
        if (ho[k]) { snprintf(v, sizeof v, "%+.1f", out[k]); text(w, &hx_mono16, margin_col(out[k], sf), 455, 10, v); } else text(w, &hx_mono16, C_MUTE, 455, 10, none);
        if (hb[k]) { snprintf(v, sizeof v, "%+.1f", back[k]); text(w, &hx_mono16, margin_col(back[k], sf), 535, 10, v); } else text(w, &hx_mono16, C_MUTE, 535, 10, none);
        if (k == wk) dot(w, wb ? 528 : 448, 20, 6, margin_col(wv, sf), false);   // which way was weakest
    }
    char m[300], lim[12]; rx_num1(lim, sizeof lim, fl);
    char len[64] = "";
    if (tot_ok && tot > 0) { char d[24]; rx_dist(d, sizeof d, tot, !prefs()->km, true); snprintf(len, sizeof len, " \xC2\xB7 route %s%s one way", tot_g ? "likely " : "", d); }
    switch (t->state) {
    case HX_TR_WAIT:
        snprintf(m, sizeof m, "Trace sent: %d radio steps there and back. Waiting for it to come back...", N + 1);
        tr_weak(C_LINE, "Weakest step", "Shown when the trace comes back.");
        break;
    case HX_TR_DONE: {
        snprintf(m, sizeof m, "Answered in %.1f s \xC2\xB7 %d repeater%s, %d radio steps%s.", t->rtt_ms / 1000.0, n, n == 1 ? "" : "s", N + 1, len);
        if (wk < 0) { tr_weak(C_LINE, "Weakest step", "No signal numbers came back."); break; }
        step_names(t, wk, ca, cb, sizeof ca, 24);
        double spare = wv - fl; lv_color_t c = margin_col(wv, sf);
        char tt[48], bd[320];
        snprintf(tt, sizeof tt, "Weakest step (%s)", wb ? "on the way back" : "on the way out");
        const char *say = spare >= 10 ? "Plenty to spare: this route is solid."
                        : spare >= 5 ? "Some to spare, but rain, leaves or a moved antenna could take it."
                        : "Close to the edge: this is the step most likely to drop.";
        snprintf(bd, sizeof bd, "%s \xE2\x86\x92 %s\n%+.1f dB. SF%d reads down to %s dB, so %d dB to spare. %s", wb ? cb : ca, wb ? ca : cb,
                 wv, sf, lim, spare > 0 ? (int)floor(spare) : 0, say);
        tr_weak(c, tt, bd);
        break;
    }
    case HX_TR_TIMEOUT:
        snprintf(m, sizeof m, "It didn't come back within %lu s. One missed step ends a trace: try once more, then try the first repeater alone.", (unsigned long)(t->timeout_ms / 1000));
        tr_weak(C_BAD, "No answer", "A trace shows nothing about a step that missed it: any one of them could be the gap.");
        break;
    default:
        snprintf(m, sizeof m, "This route can't be traced (too long, or a code is not 1 or 2 bytes).");
        tr_weak(C_LINE, "", "");
        break;
    }
    set_text_if(tr_sum, m);
}
static void trace_tick(void) {
    hx_trace_t t; hx_get_trace(&t);
    uint32_t now = now_ms(), left = 0;
    bool queued = TQ.posted && t.seq == TQ.seq0 && now - TQ.t_post < 3000;
    if (t.state == HX_TR_WAIT || queued) { btn_text(tr_send, "Waiting..."); enable(tr_send, false); }
    else {
        if (t.t_start_ms && now - t.t_start_ms < HX_TRACE_GAP_MS) left = (HX_TRACE_GAP_MS - (now - t.t_start_ms)) / 1000 + 1;
        char b[40]; if (left) snprintf(b, sizeof b, "Again in %lu s", (unsigned long)left); else snprintf(b, sizeof b, LV_SYMBOL_SHUFFLE " Send one trace");
        btn_text(tr_send, b); enable(tr_send, !left && tr_n);
    }
    if (!TQ.posted) return;
    if (t.seq == TQ.seq0) { if (now - TQ.t_post > 3000) { set_text_if(tr_sum, "The trace didn't start. Try again in a few seconds."); TQ.posted = false; } return; }
    bool same = t.hs == 2 && t.n == TQ.n && !memcmp(t.path, TQ.path, (size_t)TQ.n * 2);
    if (!TQ.have0) {
        if (!same) { if (now - TQ.t_post > 3000) { set_text_if(tr_sum, "The trace didn't start. Try again in a few seconds."); TQ.posted = false; } return; }
        TQ.have0 = true; TQ.start0 = t.t_start_ms;
    } else if (t.t_start_ms != TQ.start0 || !same) { TQ.posted = false; return; }   // a newer trace (field test): keep ours
    if (t.seq != TQ.seen) { TQ.seen = t.seq; tr_res_draw(&t); }
    if (t.state != HX_TR_WAIT) TQ.posted = false;
}
// Opening again: the steps were freed on close. A trace still being followed is drawn again on the next poll; our
// last answered one (same route, same send) is shown again; anything else starts clean, so the summary never speaks
// of steps that aren't listed.
static const char TR_HINT[] = "Pick a route above, then Send one trace.";
static const char TR_WEAK0[] = "The step with the least signal decides whether a trace, or a message, gets through. Send one to see it.";
static void tr_reopen(void) {
    if (TQ.posted) { TQ.seen = (uint32_t)-1; return; }
    hx_trace_t t; hx_get_trace(&t);
    bool ours = TQ.have0 && TQ.n && t.hs == 2 && t.n == TQ.n && t.t_start_ms == TQ.start0 && !memcmp(t.path, TQ.path, (size_t)TQ.n * 2);
    if (!ours) { set_text_if(tr_sum, TR_HINT); tr_weak(C_LINE, "Weakest step", TR_WEAK0); return; }
    tr_res_draw(&t);
}
static void build_trace(lv_obj_t *b) {
    lv_obj_t *c = hud_card(b, 20, 0, 984, 150, "ROUTE", true);
    tr_chips = plain(c, 0, 32, 964, 34);
    lv_obj_add_flag(tr_chips, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(tr_chips, LV_DIR_HOR); lv_obj_set_scrollbar_mode(tr_chips, LV_SCROLLBAR_MODE_OFF);
    tr_add = button(c, 0, 78, 190, 48, LV_SYMBOL_PLUS " Add repeater", tr_add_cb, NULL, false);
    button(c, 200, 78, 110, 48, "Clear", [](lv_event_t *) { tr_n = 0; tr_route_draw(); }, NULL, false);
    tr_send = button(c, 776, 78, 188, 48, LV_SYMBOL_SHUFFLE " Send one trace", tr_send_cb, NULL, true);
    text(c, &hx_mono12, C_DIM, 330, 94, "one trace per 15 s \xC2\xB7 up to 6 repeaters, there and back");
    lv_obj_t *r = hud_card(b, 20, 158, 984, 300, "SIGNAL AT EVERY STEP", true);
    static const char *const hd[] = { "STEP", "HOP", "OUT", "BACK" };
    static const int hx[] = { 4, 370, 455, 535 };
    for (int i = 0; i < 4; i++) text(r, &hx_mono12, C_DIM, hx[i], 32, hd[i]);
    tr_rows = vlist(r, 0, 50, 620, 168);
    tr_wbox = plain(r, 636, 30, 328, 188); no_click(tr_wbox);
    lv_obj_set_style_radius(tr_wbox, 4, 0); lv_obj_set_style_border_width(tr_wbox, 1, 0); lv_obj_set_style_bg_opa(tr_wbox, LV_OPA_10, 0);
    lv_obj_set_style_pad_all(tr_wbox, 10, 0);
    tr_wt = text(tr_wbox, &hx_f16, C_TEXT, 0, 0, ""); one_line(tr_wt, 306);
    tr_wb = wrap(tr_wbox, &hx_f14, C_SOFT, 0, 28, 306, "");
    lv_obj_set_height(tr_wb, 138); lv_label_set_long_mode(tr_wb, LV_LABEL_LONG_MODE_DOTS);
    tr_weak(C_LINE, "Weakest step", TR_WEAK0);
    tr_sum = wrap(r, &hx_f14, C_SOFT, 0, 222, 960, TR_HINT);
    lv_obj_set_height(tr_sum, 40); lv_label_set_long_mode(tr_sum, LV_LABEL_LONG_MODE_DOTS);
    tr_key = text(r, &hx_mono12, C_MUTE, 0, 264, ""); one_line(tr_key, 960);
    tr_pick = hud_card(b, 20, 0, 984, 458, "ADD A REPEATER", true);
    button(tr_pick, 964 - 110, -6, 110, 44, "Close", [](lv_event_t *) { tr_pick_close(); }, NULL, false);
    tr_plist = vlist(tr_pick, 0, 44, 964, 392);
    lv_obj_add_flag(tr_pick, LV_OBJ_FLAG_HIDDEN);
}

// ================= shell =================
static void sub_line(void) {
    char s[160];
    if (no_server()) snprintf(s, sizeof s, "NO SERVER SET \xC2\xB7 only what this console hears. Set one on the Region page.");
    else if (no_wifi()) snprintf(s, sizeof s, "NO WI-FI \xC2\xB7 only what this console hears");
    else { char h[64]; rg_text(h, sizeof h, P->res.host); snprintf(s, sizeof s, "SERVER %s (from the Region page) \xC2\xB7 plus what this console hears", h); }
    set_text_if(g_sub, s);
}
static void tab_draw(int i) {
    g_dirty[i] = false;
    switch (i) { case 0: fol_draw(); break; case 1: test_draw(); break; case 2: hears_show(true); break; case 3: sent_draw(); break; case 4: tr_route_draw(); break; }
}
static void tab_style(void) {
    for (int i = 0; i < RX_TABS; i++) {
        bool on = i == g_cur;
        lv_obj_set_style_bg_color(g_tab[i], on ? C_ACC : C_CARD, 0);
        lv_obj_set_style_border_color(g_tab[i], on ? C_ACC : C_LINE, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(g_tab[i], 0), on ? C_ON_ACC : C_SOFT, 0);
        show_if(g_body[i], on);
    }
}
static bool g_follow_next;                         // reachpg_follow_pkt: a new packet is about to be set, don't ask about the old
static void tab_show(int i) {                    // the server is asked about the followed packet only once it is looked at
    g_cur = i; map_under_hide(); tab_style();
    if (i == 0 && !g_follow_next && F.on && !F.got && !mine_busy(0) && !mine_error(0)) fol_ask();
    tab_draw(i);
}
static void tab_cb(lv_event_t *e) { kb_hide(); tab_show((int)(intptr_t)lv_event_get_user_data(e)); }
static void sent_row_cb(lv_event_t *e) {
    intptr_t i = (intptr_t)lv_event_get_user_data(e);
    if (!P || i < 0 || i >= P->ns) return;
    fol_from_sent(&P->sent[i]);
    g_cur = 0; map_under_hide(); tab_style(); fol_start();
}
static void load_sent(void) {
    if (!P) return;
    int n = hx_get_sent(P->sent, RX_SENT_MAX);
    P->ns = n < 0 ? 0 : n > RX_SENT_MAX ? RX_SENT_MAX : n;
}
// The poll: cheap unless something changed (server seq, sent log version), plus the 1 Hz countdowns.
static void poll_cb(lv_timer_t *) {
    if (!P || lv_obj_has_flag(g_ov, LV_OBJ_FLAG_HIDDEN)) return;
    uint32_t now = now_ms();
    uint32_t s = reach_seq();
    if (s != g_seq) {
        g_seq = s; g_res_ms = now;
        int was = srv_ok() ? 0 : no_server() ? 1 : 2;
        if (!reach_get(&P->res)) { P->res.state = RX_ST_NOSERVER; P->res.host[0] = 0; }
        // the server or Wi-Fi came or went (the feed may learn them only after open): every tab's "no server" /
        // "no Wi-Fi" wording is redrawn, not just the asking tab's
        if (was != (srv_ok() ? 0 : no_server() ? 1 : 2)) for (int i = 0; i < RX_TABS; i++) g_dirty[i] = true;
        rx_result_t *r = &P->res;
        sub_line();
        if (r->state == RX_ST_DONE && r->kind == RX_Q_PACKET && F.on && !memcmp(r->pk.hash, F.hash, 8)) {
            P->fol = r->pk; drop_me(&P->fol); F.got = true; F.nf = !P->fol.nh && !P->fol.nr; g_dirty[0] = true;
        } else if (g_owner == 0) g_dirty[0] = true;
        if (g_owner == 2 && !g_want && r->kind == RX_Q_LINKS && (r->state == RX_ST_DONE || r->state == RX_ST_ERROR)) {
            h_links_answered = true;
            rg_text(h_links_err, sizeof h_links_err, r->err); size_t L = strlen(h_links_err); while (L && h_links_err[L - 1] == '.') h_links_err[--L] = 0;
        }
        if (r->state == RX_ST_DONE && r->kind == RX_Q_LINKS) { P->links = r->links; P->links_ok = true; g_dirty[2] = true; }
        else if (g_owner == 2) g_dirty[2] = true;
        if (g_owner == 1 || r->kind == RX_Q_FIND) g_dirty[1] = true;
        test_result();
    }
    if (g_want && now - g_try_ms >= 2000) {
        g_try_ms = now;
        if (no_server()) g_want = RX_Q_NONE; else if (ask_now(g_want)) g_want = RX_Q_NONE;
    }
    uint32_t v = hx_sent_version();
    if (v != g_sent_v && now - g_sent_ms >= 1000) { g_sent_v = v; g_sent_ms = now; load_sent(); g_dirty[3] = true; if (T.st == T_LISTEN) g_dirty[1] = true; }
    test_tick();
    static uint32_t last_s;
    bool sec = now - last_s >= 1000; if (sec) last_s = now;
    switch (g_cur) {
    case 0:
        // not asked yet because there was no server or Wi-Fi: ask once there is (the status says it will)
        if (F.on && !F.asked && !zero8(F.hash) && !g_want && P->res.state != RX_ST_BUSY && srv_ok()) { fol_ask(); g_dirty[0] = true; }
        if (g_dirty[0]) tab_draw(0); else if (sec) fol_status();
        break;
    case 1:
        if (g_dirty[1]) { g_dirty[1] = false; if (t_other) olist_draw(); verdict_draw(); }
        else if (sec && T.st == T_LISTEN) verdict_draw();
        if (sec) {
            uint32_t w = hx_advert_wait_ms(true); char b[64];
            if (w) snprintf(b, sizeof b, "next advert allowed in %lu s \xC2\xB7 adverts wait 60 s", (unsigned long)(w / 1000 + 1));
            else snprintf(b, sizeof b, "next advert allowed now \xC2\xB7 adverts wait 60 s");
            set_text_if(t_wait, b); enable(t_send, !w && T.st != T_LISTEN);
        }
        break;
    case 2: if (g_dirty[2]) { g_dirty[2] = false; hears_draw(); } hears_tick(); break;
    case 3: if (g_dirty[3]) tab_draw(3); break;
    case 4: trace_tick(); break;
    }
    if (g_cur != 4 && TQ.posted) trace_tick();
}
static void reachpg_close(void) {
    kb_hide(); play_stop(); map_under_hide();
    lv_obj_add_flag(g_ov, LV_OBJ_FLAG_HIDDEN);
    if (g_tm) lv_timer_pause(g_tm);
    reach_set_open(false);
    // lines point into the PSRAM block: delete them (and the lists) before it goes
    lv_obj_clean(f_layer); lv_obj_clean(f_list); lv_obj_clean(f_plist); lv_obj_clean(h_comp); test_close(); lv_obj_clean(t_olist);
    for (int i = 0; i < 2; i++) lv_obj_clean(h_list[i]);
    lv_obj_clean(s_list); lv_obj_clean(tr_rows); lv_obj_clean(tr_plist);
    lv_obj_add_flag(f_pick, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(tr_pick, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(t_ohint, LV_OBJ_FLAG_HIDDEN);
    memset(&T, 0, sizeof T); t_other = false; F.got = F.nf = F.asked = false; g_want = RX_Q_NONE; g_owner = -1; h_asked_links = h_links_answered = false; h_links_err[0] = 0; g_ask_q[0] = 0;   // TQ stays: a trace out is followed on when the page opens again
    heap_caps_free(P); P = NULL;
}

void reachpg_build(lv_obj_t *scr) {
    g_ov = lv_obj_create(scr);
    lv_obj_set_size(g_ov, 1024, 600); lv_obj_set_pos(g_ov, 0, 0);
    lv_obj_set_style_bg_color(g_ov, C_BG, 0); lv_obj_set_style_border_width(g_ov, 0, 0); lv_obj_set_style_radius(g_ov, 0, 0);
    lv_obj_remove_flag(g_ov, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_style_pad_all(g_ov, 0, 0);
    lv_obj_add_flag(g_ov, LV_OBJ_FLAG_HIDDEN);
    text(g_ov, &hx_ox24, C_ACC, 20, 14, "REACH");
    text(g_ov, &hx_f16, C_TEXT, 128, 18, "Where your packets go");
    g_sub = text(g_ov, &hx_mono12, C_DIM, 20, 50, ""); one_line(g_sub, 820);
    button(g_ov, 852, 14, 152, 48, "Close", [](lv_event_t *) { reachpg_close(); }, NULL, false);
    static const char *const TT[RX_TABS] = { "Follow a packet", "Test a node", "Who hears you", "Sent log", "Trace" };
    static const int TW[RX_TABS] = { 220, 196, 210, 170, 148 };
    int x = 20;
    for (int i = 0; i < RX_TABS; i++) {
        g_tab[i] = button(g_ov, x, 74, TW[i], 48, TT[i], tab_cb, (void *)(intptr_t)i, false);
        x += TW[i] + 10;
        g_body[i] = plain(g_ov, 0, TOP, 1024, CH);
    }
    build_follow(g_body[0]); build_test(g_body[1]); build_hears(g_body[2]); build_sent(g_body[3]); build_trace(g_body[4]);
}

void reachpg_open(int tab) {
    if (tab < 0 || tab >= RX_TABS) tab = 0;
    if (!P) {
        P = (pg_t *)heap_caps_calloc(1, sizeof *P, MALLOC_CAP_SPIRAM);
        if (!P) { toast("Not enough memory for Reach right now"); return; }
        reach_set_open(true);
        g_seq = reach_seq(); g_res_ms = now_ms();
        if (!reach_get(&P->res)) { P->res.state = RX_ST_NOSERVER; P->res.host[0] = 0; }
        load_sent(); g_sent_v = hx_sent_version(); g_sent_ms = now_ms();
        if (F.has_s) {                             // still in the sent log? take its newest repeats, else start over
            bool in = false;
            for (int i = 0; i < P->ns; i++) if (P->sent[i].id == F.s.id && !memcmp(P->sent[i].hash, F.hash, 8)) { F.s = P->sent[i]; in = true; }
            if (!in) memset(&F, 0, sizeof F);
        }
        if (!F.on && P->ns) fol_from_sent(&P->sent[0]);
        tr_reopen();
        for (int i = 0; i < RX_TABS; i++) g_dirty[i] = true;
        if (!g_tm) g_tm = lv_timer_create(poll_cb, 500, NULL); else lv_timer_resume(g_tm);
        sub_line();
    }
    kb_hide();
    tab_show(tab);
    lv_obj_remove_flag(g_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(g_ov, -1);
}
// From a packet's details: follow this packet. One we sent is matched to the sent log by its hash (fol_from_pkt).
void reachpg_follow_pkt(const hx_pkt_t *p) {
    if (!p) return;
    hx_pkt_t c = *p;                               // the caller's copy may be reused by the time we're open
    g_follow_next = true; reachpg_open(0); g_follow_next = false; if (!P) return;
    fol_from_pkt(&c); fol_start();
}
