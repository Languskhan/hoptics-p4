// Packet "reach" view: one full-screen pop-up (built on first use, then hidden/shown) that explains a packet or a
// chat message in plain language: route, signal and margin, size, airtime, and the path as a chain of repeaters
// with distances where positions are known. Data only from snapshots (hx_pkt_t / hx_msg_t / s_oc); path bytes came
// from the air, so every length is re-checked here before use.
#include "ui_int.h"
#include "reach_calc.h"
#include "esp_timer.h"

static lv_obj_t *r_ov, *r_card, *r_title, *r_sub, *r_val[8], *r_ptitle, *r_pnote, *r_chain, *r_foot;

// ---- contacts by path-hash prefix ----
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

// ---- building blocks ----
static void close_cb(lv_event_t *e) {
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;   // only taps on this object itself
    lv_obj_add_flag(r_ov, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clean(r_chain);                                                  // free the chips until next time
}
static void build(void) {
    r_ov = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(r_ov, 0, 0); lv_obj_set_size(r_ov, 1024, 600);
    lv_obj_set_style_bg_color(r_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(r_ov, LV_OPA_70, 0);
    lv_obj_set_style_border_width(r_ov, 0, 0); lv_obj_set_style_radius(r_ov, 0, 0); lv_obj_set_style_pad_all(r_ov, 0, 0);
    lv_obj_clear_flag(r_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(r_ov, close_cb, LV_EVENT_CLICKED, NULL);            // tap outside the card closes

    r_card = box(r_ov, 0, 0, 840, 500, C_CARD);
    lv_obj_center(r_card); lv_obj_set_style_radius(r_card, 10, 0); lv_obj_set_style_pad_all(r_card, 20, 0);
    lv_obj_set_style_border_color(r_card, C_ACC, 0); lv_obj_set_style_border_opa(r_card, LV_OPA_50, 0);
    hx_hud_corners(r_card);
    r_title = text(r_card, &hx_ox24, C_TEXT, 0, 0, "");
    r_sub = text(r_card, &hx_f14, C_DIM, 0, 34, "");
    lv_obj_set_width(r_sub, 720); lv_label_set_long_mode(r_sub, LV_LABEL_LONG_DOT);
    lv_obj_t *x = button(r_card, 0, 0, 48, 48, LV_SYMBOL_CLOSE, close_cb, NULL, false);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, 8, -8);

    static const char *cap[8] = {"TYPE", "ROUTE", "HOPS", "SIZE", "SIGNAL", "SNR", "AIRTIME", "TIME"};
    for (int i = 0; i < 8; i++) {
        int cx = (i % 4) * 200, cy = 70 + (i / 4) * 62;
        lv_obj_t *cl = text(r_card, &hx_ox14, C_DIM, cx, cy, cap[i]);
        lv_obj_set_style_text_letter_space(cl, 2, 0);
        r_val[i] = text(r_card, &hx_mono16, C_TEXT, cx, cy + 22, "");
        lv_obj_set_width(r_val[i], 190); lv_label_set_long_mode(r_val[i], LV_LABEL_LONG_DOT);
    }
    r_ptitle = text(r_card, &hx_ox14, C_ACC, 0, 208, "PATH");
    lv_obj_set_style_text_letter_space(r_ptitle, 2, 0);
    r_pnote = text(r_card, &hx_f14, C_DIM, 110, 208, "");
    lv_obj_set_width(r_pnote, 690); lv_label_set_long_mode(r_pnote, LV_LABEL_LONG_DOT);

    r_chain = lv_obj_create(r_card);                                         // chips, scrolls sideways when long
    lv_obj_set_pos(r_chain, 0, 236); lv_obj_set_size(r_chain, 800, 116);
    lv_obj_set_style_bg_opa(r_chain, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(r_chain, 0, 0);
    lv_obj_set_style_pad_all(r_chain, 4, 0); lv_obj_set_style_pad_column(r_chain, 0, 0);
    lv_obj_set_flex_flow(r_chain, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r_chain, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scroll_dir(r_chain, LV_DIR_HOR);

    r_foot = text(r_card, &hx_f16, C_TEXT, 0, 362, "");
    lv_obj_set_width(r_foot, 800); lv_label_set_long_mode(r_foot, LV_LABEL_LONG_WRAP);
    lv_obj_add_flag(r_ov, LV_OBJ_FLAG_HIDDEN);
}
// One chip: code on top (mono, accent), name below. 'end' chips (origin / this console) get an accent border.
static void chip(const char *code, const char *name, bool end) {
    lv_obj_t *c = lv_obj_create(r_chain);
    lv_obj_set_size(c, 118, 74);
    lv_obj_set_style_bg_color(c, C_BG, 0); lv_obj_set_style_radius(c, 6, 0); lv_obj_set_style_pad_all(c, 8, 0);
    lv_obj_set_style_border_width(c, 1, 0); lv_obj_set_style_border_color(c, end ? C_ACC : C_LINE, 0);
    no_click(c);
    lv_obj_t *a = text(c, &hx_mono14, end ? C_TEXT : C_ACC, 0, 0, code);
    lv_obj_set_width(a, 100); lv_label_set_long_mode(a, LV_LABEL_LONG_DOT);
    lv_obj_t *b = text(c, &hx_f14, name[0] == '?' ? C_MUTE : C_TEXT, 0, 26, name);
    lv_obj_set_width(b, 100); lv_label_set_long_mode(b, LV_LABEL_LONG_DOT);
}
static void arrow(const char *dist) {
    lv_obj_t *c = lv_obj_create(r_chain);
    lv_obj_set_size(c, 70, 74);
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(c, 0, 0); lv_obj_set_style_pad_all(c, 0, 0);
    no_click(c);
    lv_obj_t *a = text(c, &hx_f20, C_DIM, 0, 0, "\xE2\x86\x92");          // right arrow
    lv_obj_align(a, LV_ALIGN_TOP_MID, 0, 12);
    lv_obj_t *d = text(c, &hx_mono12, C_MUTE, 0, 0, dist);
    lv_obj_align(d, LV_ALIGN_TOP_MID, 0, 44);
}

// Path chain + distances. Ends: origin (if known) and this console. Returns the footer text.
typedef struct { bool have; double la, lo; } pt_t;
static void link(pt_t *prev, pt_t cur, double *tot, int *known, int *links) {
    char d[16] = "";
    if (prev->have && cur.have) { double m = miles(prev->la, prev->lo, cur.la, cur.lo); *tot += m; (*known)++; snprintf(d, sizeof d, "%.1f mi", m); }
    (*links)++;
    arrow(d);
    *prev = cur;
}
static void path_chain(const hx_pkt_t *p, const char *origin, const hx_contact_t *oc, const hx_status_t *st, char *foot, size_t fn) {
    int hs = p->hash_size, nb = p->path_len;
    if (hs < 1 || hs > 3 || nb > (int)sizeof p->path) nb = 0;               // never trust stored lengths either
    int shown = hs >= 1 && hs <= 3 ? nb / hs : 0;
    double tot = 0; int known = 0, links = 0;
    pt_t prev = {false, 0, 0};
    char code[16], name[HX_NAME_MAX];
    // origin
    if (origin) {
        pt_t o = {false, 0, 0}; o.have = pos_of(oc, &o.la, &o.lo);
        chip("FROM", origin, true); prev = o;
    } else { chip("FROM", "? not in packet", true); }
    for (int i = 0; i < shown; i++) {
        const uint8_t *h = p->path + i * hs;
        code[0] = 0; for (int k = 0; k < hs; k++) snprintf(code + 2 * k, 3, "%02X", h[k]);
        const hx_contact_t *c = uniq(h, hs);
        snprintf(name, sizeof name, "%s", c && c->name[0] ? c->name : "?");
        pt_t cur = {false, 0, 0}; cur.have = pos_of(c, &cur.la, &cur.lo);
        link(&prev, cur, &tot, &known, &links);
        chip(code, name, false);
    }
    if (p->hops > shown) {                                                   // more hops than we keep bytes for
        char more[24]; snprintf(more, sizeof more, "+%d more", p->hops - shown);
        pt_t none = {false, 0, 0}; link(&prev, none, &tot, &known, &links); chip(more, "?", false);
    }
    pt_t me = {st->gps_fix, st->lat, st->lon};
    link(&prev, me, &tot, &known, &links);
    chip("YOU", "This console", true);
    if (known) snprintf(foot, fn, "Known distance %.1f mi over %d of %d link%s. Names show when exactly one contact matches the code.",
                        tot, known, links, links == 1 ? "" : "s");
    else snprintf(foot, fn, "Distances show when both ends of a link have shared a position%s. Names show when exactly one contact matches the code.",
                  st->gps_fix ? "" : " (this console has no GPS fix)");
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
    else if (p->route == 1 || p->route == 0) snprintf(v, sizeof v, "%u", p->hops);
    else snprintf(v, sizeof v, "%u ahead", p->hops);
    set_text_if(r_val[2], v);
    if (p->len) snprintf(v, sizeof v, "%u bytes", p->len); else snprintf(v, sizeof v, "-");
    set_text_if(r_val[3], v);
    if (p->tx || isnan(p->rssi)) snprintf(v, sizeof v, "-"); else snprintf(v, sizeof v, "%.0f dBm", p->rssi);
    set_text_if(r_val[4], v);
    lv_color_t sc = C_TEXT;
    if (p->tx || isnan(p->snr)) snprintf(v, sizeof v, "-");
    else {
        const char *w = hx_snr_word(p->snr, st->sf);
        snprintf(v, sizeof v, "%.1f dB %s", p->snr, w);
        sc = w[0] == 'g' ? C_GOOD : w[0] == 'o' ? C_ACC : w[0] == 'w' ? C_WARN : C_BAD;
    }
    set_text_if(r_val[5], v); lv_obj_set_style_text_color(r_val[5], sc, 0);
    double toa = p->len ? hx_lora_toa_ms(p->len, st->sf, st->bw, st->cr, st->sf <= 8 ? 32 : 16) : 0;   // MeshCore preamble
    if (toa > 0) snprintf(v, sizeof v, "%.0f ms", toa); else snprintf(v, sizeof v, "-");
    set_text_if(r_val[6], v);
    if (when_txt) set_text_if(r_val[7], when_txt);
    else if (st->clock_set && when_unix > 1700000000u) { time_t t = when_unix; struct tm tm; localtime_r(&t, &tm); strftime(v, sizeof v, "%H:%M:%S", &tm); set_text_if(r_val[7], v); }
    else set_text_if(r_val[7], "-");
}
static void show(void) {
    kb_hide();
    lv_obj_clear_flag(r_ov, LV_OBJ_FLAG_HIDDEN);
    lv_obj_scroll_to_x(r_chain, 0, LV_ANIM_OFF);
}

void ui_reach_open_pkt(const hx_pkt_t *pin) {
    if (!pin) return;
    if (!r_ov) build();
    hx_pkt_t p = *pin;
    hx_status_t st; hx_get_status(&st);
    lv_obj_clean(r_chain);
    uint64_t now_ms = esp_timer_get_time() / 1000;
    uint32_t age = (uint32_t)((uint32_t)now_ms - p.t_ms) / 1000;
    char when[24];
    if (st.clock_set) { time_t t = st.clock - age; struct tm tm; localtime_r(&t, &tm); strftime(when, sizeof when, "%H:%M:%S", &tm); }
    else snprintf(when, sizeof when, "%lus ago", (unsigned long)age);
    set_text_if(r_title, p.tx ? "SENT PACKET" : "PACKET REACH");
    char sub[96];
    if (p.tx) snprintf(sub, sizeof sub, "Sent by this console. Repeaters add their codes to the path as it travels.");
    else snprintf(sub, sizeof sub, "Heard by this console%s%s.", p.via[0] ? ", last passed on by " : "", p.via);
    set_text_if(r_sub, sub);
    fill_common(&p, &st, 0, when);
    char foot[200] = "";
    set_text_if(r_ptitle, "PATH");
    if (p.tx) { set_text_if(r_pnote, "Our own transmission carries no path yet."); }
    else if (p.ptype == 9) { set_text_if(r_pnote, "Trace packets carry signal readings, not repeater codes."); }
    else if (p.route >= 2) {
        set_text_if(r_pnote, "Direct route: the repeaters it still has to pass (we overheard it).");
        int hs = p.hash_size, nb = (hs >= 1 && hs <= 3 && p.path_len <= sizeof p.path) ? p.path_len / hs : 0;
        for (int i = 0; i < nb; i++) {
            char code[8] = ""; for (int k = 0; k < hs; k++) snprintf(code + 2 * k, 3, "%02X", p.path[i * hs + k]);
            const char *nm = reach_hash_name(p.path + i * hs, hs);
            if (i) arrow("");
            chip(code, nm ? nm : "?", false);
        }
        if (!nb) set_text_if(r_pnote, "Direct, and this console is the last stop (no repeaters left in the route).");
    } else {
        set_text_if(r_pnote, "How it reached this console, first repeater first.");
        path_chain(&p, NULL, NULL, &st, foot, sizeof foot);
    }
    set_text_if(r_foot, foot);
    show();
}

void ui_reach_open_msg(const hx_msg_t *m) {
    if (!m) return;
    if (!r_ov) build();
    hx_status_t st; hx_get_status(&st);
    lv_obj_clean(r_chain);
    const hx_pkt_t *p = &m->pk;
    char sub[120], foot[200] = "";
    if (m->outgoing) {
        set_text_if(r_title, "YOUR MESSAGE");
        snprintf(sub, sizeof sub, "%s%s", m->kind == HX_MSG_CHAN ? "Channel post" : "Direct message",
                 m->tries ? " (sent again by you)" : "");
    } else {
        set_text_if(r_title, "MESSAGE REACH");
        snprintf(sub, sizeof sub, "%s from %s", m->kind == HX_MSG_CHAN ? "Channel post" : "Direct message", m->from[0] ? m->from : "?");
    }
    set_text_if(r_sub, sub);
    fill_common(p, &st, m->t, NULL);
    if (m->outgoing) {
        set_text_if(r_ptitle, "HEARD BY");
        if (p->route >= 2) set_text_if(r_pnote, "Sent on the stored direct route: repeaters don't echo it back to us.");
        else if (!m->heard) set_text_if(r_pnote, "No repeater was heard passing it on in the first 30 s (yet).");
        else {
            char n[96]; snprintf(n, sizeof n, "Repeaters heard passing it on in the first 30 s: %u time%s, %u repeater%s.",
                                 m->heard, m->heard == 1 ? "" : "s", m->heard_n, m->heard_n == 1 ? "" : "s");
            set_text_if(r_pnote, n);
        }
        int nb = m->heard_n < 4 ? m->heard_n : 4;
        for (int i = 0; i < nb; i++) {
            char code[8]; snprintf(code, sizeof code, "%02X%02X", m->heard_by[i][0], m->heard_by[i][1]);
            const char *nm = reach_hash_name(m->heard_by[i], 2);
            chip(code, nm ? nm : "?", false);
        }
        if (m->heard_n > 4) { char more[16]; snprintf(more, sizeof more, "+%u more", m->heard_n - 4); chip(more, "", false); }
        snprintf(foot, sizeof foot, "%s", m->state == HX_ST_ACKED ? "Delivered: the other side confirmed it." :
                 m->state == HX_ST_FAILED ? (m->resent ? "No confirmation; you sent it again." : "No confirmation came back in time.") :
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
    show();
}
