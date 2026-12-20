// Repeater stats pop-up: log in to one repeater as a guest, ask for its status, and explain the numbers.
// Built on first use on the screen (not the top layer) so the shared keyboard can come up above it for the password.
// Data only from repstat.h snapshots; the mesh task does the radio work and enforces the rate limits.
#include "ui_int.h"
#include "repstat.h"
#include "esp_timer.h"

static lv_obj_t *q_ov, *q_card, *q_name, *q_sub, *q_pw, *q_rem, *q_forget, *q_btn, *q_btnl, *q_state, *q_empty, *q_grid, *q_hint;
static lv_obj_t *q_val[12], *q_sub2[12], *q_dlt[12];
static lv_timer_t *q_tm;
static uint8_t q_pub[6];
static bool q_saved;                 // a password is remembered for this repeater (checked on open / after a login)
static uint32_t q_seen_seq = (uint32_t)-1, q_drawn_ms = 1, q_last_sec;
static bool q_clock;                 // our clock is set (a repeater ignores a login stamped older than its last one)
static uint32_t now32(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
// A stored route of 0 hops means a direct neighbour: say so instead of "0 hops".
static void route_txt(char *o, size_t n, uint8_t path_len) {
    uint8_t h = path_len & 63;
    if (path_len == 0xFF) snprintf(o, n, "flood");
    else if (!h) snprintf(o, n, "direct neighbour");
    else snprintf(o, n, "%u hop%s", h, h == 1 ? "" : "s");
}
// Empty the password field. LVGL keeps the typed text in its own heap buffer: overwrite it before it is freed.
static void pw_clear(void) {
    char *t = (char *)lv_textarea_get_text(q_pw);
    if (t && t[0]) { volatile char *v = t; while (*v) *v++ = 0; }
    lv_textarea_set_text(q_pw, "");
}

enum { G_BATT, G_UP, G_AIRTX, G_AIRRX, G_RECV, G_SENT, G_DUPS, G_ERR, G_NOISE, G_SIG, G_QUEUE, G_READ };
static const char *G_CAP[12] = {"BATTERY", "UPTIME", "AIRTIME TX", "AIRTIME RX", "RECEIVED", "SENT", "DUPLICATES", "ERRORS",
                                "NOISE FLOOR", "LAST SIGNAL", "TX QUEUE", "READING"};

static void close_cb(lv_event_t *e) {
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;   // only taps on this object itself
    kb_hide();
    pw_clear();
    lv_obj_add_flag(q_ov, LV_OBJ_FLAG_HIDDEN);
    lv_timer_pause(q_tm);
}
static lv_obj_t *plain(lv_obj_t *p, int x, int y, int w, int h) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0); lv_obj_set_style_radius(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static void fmt_dur(char *o, size_t n, uint32_t s) {
    if (s < 120) snprintf(o, n, "%lu s", (unsigned long)s);
    else if (s < 7200) snprintf(o, n, "%lu min", (unsigned long)(s / 60));
    else if (s < 172800) snprintf(o, n, "%lu h %lu min", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
    else snprintf(o, n, "%lu d %lu h", (unsigned long)(s / 86400), (unsigned long)(s % 86400 / 3600));
}
static void fmt_age(char *o, size_t n, uint32_t ms) { char d[24]; fmt_dur(d, sizeof d, ms / 1000); snprintf(o, n, "%s ago", d); }

// ---- actions ----
static void get_cb(lv_event_t *) {
    const char *pw = lv_textarea_get_text(q_pw);
    if (!rs_pw_ok(pw)) { toast("Password: up to 15 plain characters (no accents or emoji)"); return; }
    uint32_t w = repstat_wait_ms(q_pub);
    if (w) { char m[64]; snprintf(m, sizeof m, "Too soon: try again in %lu s", (unsigned long)(w / 1000 + 1)); toast(m); return; }
    bool rem = lv_obj_has_state(q_rem, LV_STATE_CHECKED);
    if (!repstat_request(q_pub, pw, rem, q_saved && !pw[0])) { toast("Still busy with the last request. Wait for it to finish."); return; }
    if (rem && !pw[0] && !q_saved) toast("A blank password needs no saving: Remember only keeps a typed one");
    pw_clear();                                                      // the typed password leaves the screen now
    kb_hide();
    q_seen_seq = (uint32_t)-1;
}
static void forget_yes(void) {
    repstat_pw_forget(q_pub);
    q_saved = repstat_pw_saved(q_pub);
    toast(q_saved ? "Couldn't forget it: try again" : "Password forgotten for this repeater");
    q_seen_seq = (uint32_t)-1;
}
static void forget_cb(lv_event_t *) { confirm_danger("Forget password?", "The saved password for this repeater is removed from this console.", "Forget", forget_yes); }

// ---- build ----
static void q_tick(void);
static void poll_cb(lv_timer_t *) {
    if (!q_ov || lv_obj_has_flag(q_ov, LV_OBJ_FLAG_HIDDEN)) { if (q_tm) lv_timer_pause(q_tm); return; }
    q_tick();
}
static void build(void) {
    q_ov = lv_obj_create(lv_screen_active());
    lv_obj_set_pos(q_ov, 0, 0); lv_obj_set_size(q_ov, 1024, 600);
    lv_obj_set_style_bg_color(q_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(q_ov, LV_OPA_70, 0);
    lv_obj_set_style_border_width(q_ov, 0, 0); lv_obj_set_style_radius(q_ov, 0, 0); lv_obj_set_style_pad_all(q_ov, 0, 0);
    lv_obj_remove_flag(q_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(q_ov, close_cb, LV_EVENT_CLICKED, NULL);    // tap outside the card closes

    q_card = box(q_ov, 0, 0, 840, 560, C_CARD);
    lv_obj_center(q_card); lv_obj_set_style_radius(q_card, 10, 0); lv_obj_set_style_pad_all(q_card, 20, 0);
    lv_obj_set_style_bg_opa(q_card, LV_OPA_COVER, 0);               // its numbers change: no re-blending behind them
    lv_obj_set_style_border_color(q_card, C_ACC, 0); lv_obj_set_style_border_opa(q_card, LV_OPA_50, 0);
    lv_obj_remove_flag(q_card, LV_OBJ_FLAG_SCROLLABLE);
    hx_hud_corners(q_card);
    hud_label(q_card, 0, 0, "REPEATER STATS \xC2\xB7 GUEST LOGIN, READ-ONLY");
    q_name = text(q_card, &hx_ox24, C_TEXT, 0, 20, "");
    one_line(q_name, 720); lv_obj_remove_flag(q_name, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_top(q_name, 2, 0); lv_obj_set_height(q_name, lv_font_get_line_height(&hx_ox24) + 2);   // accents on capitals
    q_sub = text(q_card, &hx_mono12, C_DIM, 0, 54, "");
    one_line(q_sub, 720);
    lv_obj_t *x = button(q_card, 0, 0, 48, 48, LV_SYMBOL_CLOSE, close_cb, NULL, false);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, 8, -8);

    // password + remember + forget + the action button (all above the keyboard: no slide needed)
    q_pw = field(q_card, 0, 80, 270, "Guest password (blank)", RS_PW_MAX);
    lv_textarea_set_password_mode(q_pw, true);
    static char acc[96]; for (int c = 0x20; c <= 0x7E; c++) acc[c - 0x20] = (char)c; acc[0x7E - 0x20 + 1] = 0;
    lv_textarea_set_accepted_chars(q_pw, acc);                       // printable ASCII: what a repeater compares
    lv_obj_add_event_cb(q_pw, get_cb, LV_EVENT_READY, NULL);
    q_rem = lv_checkbox_create(q_card);
    lv_checkbox_set_text(q_rem, "Remember");
    lv_obj_set_pos(q_rem, 284, 80); lv_obj_set_height(q_rem, 48);
    lv_obj_set_style_text_font(q_rem, &hx_f16, 0); lv_obj_set_style_text_color(q_rem, C_TEXT, 0);
    lv_obj_set_style_pad_top(q_rem, 12, 0);
    lv_obj_set_ext_click_area(q_rem, 6);
    q_forget = button(q_card, 420, 80, 120, 48, "Forget", forget_cb, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(q_forget, 0), &hx_f16, 0);
    q_btn = button(q_card, 580, 78, 220, 52, "", get_cb, NULL, true);
    q_btnl = lv_obj_get_child(q_btn, 0);
    lv_obj_set_style_bg_color(q_btn, C_LINE, LV_STATE_DISABLED); lv_obj_set_style_bg_opa(q_btn, LV_OPA_COVER, LV_STATE_DISABLED);

    q_state = text(q_card, &hx_f16, C_TEXT, 0, 140, "");
    lv_obj_set_width(q_state, 800); lv_label_set_long_mode(q_state, LV_LABEL_LONG_MODE_WRAP);

    q_empty = text(q_card, &hx_f16, C_DIM, 0, 198, "");
    lv_obj_set_width(q_empty, 800); lv_label_set_long_mode(q_empty, LV_LABEL_LONG_MODE_WRAP);

    // 3 rows of 4: caption, value, detail, change since the last reading; 88 px a row leaves a clear gap under
    // the change line before the next row's caption
    q_grid = plain(q_card, 0, 188, 800, 3 * 88);
    for (int i = 0; i < 12; i++) {
        int cx = (i % 4) * 200, cy = (i / 4) * 88;
        lv_obj_t *cl = text(q_grid, &hx_ox14, C_DIM, cx, cy, G_CAP[i]);
        lv_obj_set_style_text_letter_space(cl, 2, 0);
        q_val[i] = text(q_grid, &hx_ox24, C_TEXT, cx, cy + 16, "");
        q_sub2[i] = text(q_grid, &hx_mono12, C_MUTE, cx, cy + 47, "");
        q_dlt[i] = text(q_grid, &hx_mono12, C_ACC, cx, cy + 62, "");
        lv_obj_t *ls[3] = {q_val[i], q_sub2[i], q_dlt[i]};
        for (int k = 0; k < 3; k++) one_line(ls[k], 194);
    }
    q_hint = text(q_card, &hx_f14, C_DIM, 0, 188 + 3 * 88 + 2, "");
    lv_obj_set_width(q_hint, 800); lv_label_set_long_mode(q_hint, LV_LABEL_LONG_MODE_WRAP);

    q_tm = lv_timer_create(poll_cb, 250, NULL);
    lv_timer_pause(q_tm);
    lv_obj_add_flag(q_ov, LV_OBJ_FLAG_HIDDEN);
}

// ---- results ----
static void put(int i, const char *v, const char *s, const char *d, lv_color_t c) {
    set_text_if(q_val[i], v); set_text_if(q_sub2[i], s); set_text_if(q_dlt[i], d); text_color_if(q_val[i], c);
}
static void draw_result(const rs_entry_t *e, uint32_t now) {
    const rs_stats_t *s = &e->cur, *p = &e->prev;
    bool hp = e->have_prev, rst = hp && rs_restarted(s, p);
    char v[48], sb[48], d[48], since[24] = "";
    if (hp) fmt_dur(since, sizeof since, (e->t_ms - e->prev_t_ms) / 1000);
    // battery
    int pct = rs_batt_pct(s->batt_mv);
    if (!s->batt_mv) put(G_BATT, "-", "not reported", "", C_MUTE);
    else {
        snprintf(v, sizeof v, "%.2f V", s->batt_mv / 1000.0);
        if (pct >= 0) snprintf(sb, sizeof sb, "about %d %% (Li-ion)", pct); else snprintf(sb, sizeof sb, "not one Li-ion cell");
        put(G_BATT, v, sb, "", pct >= 0 && pct < 20 ? C_WARN : C_TEXT);
    }
    // uptime
    fmt_dur(v, sizeof v, s->up_s);
    put(G_UP, v, "since its last restart", rst ? "restarted since last check" : "", rst ? C_WARN : C_TEXT);
    // airtime
    uint32_t tx_pm = rs_permille(s->air_tx_s, s->up_s), rx_pm = rs_permille(s->air_rx_s, s->up_s);
    snprintf(v, sizeof v, "%lu.%lu %%", (unsigned long)(tx_pm / 10), (unsigned long)(tx_pm % 10));
    fmt_dur(sb, sizeof sb, s->air_tx_s); char sb2[64]; snprintf(sb2, sizeof sb2, "%s sending", sb);
    put(G_AIRTX, v, sb2, "", tx_pm >= 100 ? C_WARN : C_TEXT);
    if (s->has_rx) {
        snprintf(v, sizeof v, "%lu.%lu %%", (unsigned long)(rx_pm / 10), (unsigned long)(rx_pm % 10));
        fmt_dur(sb, sizeof sb, s->air_rx_s); snprintf(sb2, sizeof sb2, "%s receiving", sb);
        put(G_AIRRX, v, sb2, "", C_TEXT);
    } else put(G_AIRRX, "-", "older firmware", "", C_MUTE);
    // packets
    uint32_t dd;
    snprintf(v, sizeof v, "%lu", (unsigned long)s->recv);
    snprintf(sb, sizeof sb, "flood %lu \xC2\xB7 dir %lu", (unsigned long)s->recv_flood, (unsigned long)s->recv_direct);
    if (hp && rs_delta(s->recv, p->recv, rst, &dd)) snprintf(d, sizeof d, "+%lu in %s", (unsigned long)dd, since); else d[0] = 0;
    put(G_RECV, v, sb, d, C_TEXT);
    snprintf(v, sizeof v, "%lu", (unsigned long)s->sent);
    snprintf(sb, sizeof sb, "flood %lu \xC2\xB7 dir %lu", (unsigned long)s->sent_flood, (unsigned long)s->sent_direct);
    if (hp && rs_delta(s->sent, p->sent, rst, &dd)) snprintf(d, sizeof d, "+%lu in %s", (unsigned long)dd, since); else d[0] = 0;
    put(G_SENT, v, sb, d, C_TEXT);
    uint32_t dups = (uint32_t)s->dup_flood + s->dup_direct, pdups = (uint32_t)p->dup_flood + p->dup_direct;
    uint32_t dup_pm = rs_permille(dups, s->recv);
    snprintf(v, sizeof v, "%lu", (unsigned long)dups);
    snprintf(sb, sizeof sb, "flood %u \xC2\xB7 dir %u", s->dup_flood, s->dup_direct);
    if (hp && rs_delta(dups, pdups, rst, &dd)) snprintf(d, sizeof d, "+%lu in %s", (unsigned long)dd, since); else d[0] = 0;
    put(G_DUPS, v, sb, d, dup_pm >= 300 ? C_WARN : C_TEXT);
    // errors
    if (s->has_rx) snprintf(v, sizeof v, "%lu", (unsigned long)s->recv_errors); else snprintf(v, sizeof v, "-");
    snprintf(sb, sizeof sb, "bad packets \xC2\xB7 flags %02X", s->err_flags);
    if (hp && s->has_rx && p->has_rx && rs_delta(s->recv_errors, p->recv_errors, rst, &dd)) snprintf(d, sizeof d, "+%lu in %s", (unsigned long)dd, since); else d[0] = 0;
    put(G_ERR, v, sb, d, s->err_flags ? C_WARN : C_TEXT);
    // radio
    if (s->noise_ok) {
        snprintf(v, sizeof v, "%d dBm", s->noise);
        put(G_NOISE, v, s->noise > -100 ? "high: interference?" : "quiet", "", s->noise > -100 ? C_WARN : C_GOOD);
    } else put(G_NOISE, "-", "not measured yet", "", C_MUTE);
    if (s->rssi_ok) snprintf(v, sizeof v, "%d dBm", s->rssi); else snprintf(v, sizeof v, "-");
    if (s->snr_ok && s->rssi_ok) snprintf(sb, sizeof sb, "SNR %+.1f dB", s->snr4 / 4.0); else snprintf(sb, sizeof sb, "nothing heard yet");
    put(G_SIG, v, sb, "", s->snr_ok && s->rssi_ok ? snr_color(s->snr4 / 4.0f) : C_MUTE);
    snprintf(v, sizeof v, "%u packet%s", s->queue, s->queue == 1 ? "" : "s");
    put(G_QUEUE, v, "waiting to send", "", s->queue >= 8 ? C_WARN : C_TEXT);
    fmt_age(v, sizeof v, now - e->t_ms);
    put(G_READ, v, hp ? "+ = since the last one" : "first reading", "", C_TEXT);

    // what this means (short, only what applies)
    char h[384]; int o = 0;
    if (s->noise_ok) o += snprintf(h + o, sizeof h - o, s->noise > -100 ?
        "Noise floor above about -100 dBm suggests local interference (nearby electronics, another transmitter, no filter). " :
        "Noise floor is low: the band is quiet there. ");
    if (o < (int)sizeof h) o += snprintf(h + o, sizeof h - o, tx_pm >= 100 ?
        "It spends over 10 %% of its time sending: a busy channel, so packets collide more. " :
        "Airtime is the share of time spent sending since its restart; under 10 %% is comfortable. ");
    if (o < (int)sizeof h) snprintf(h + o, sizeof h - o, dup_pm >= 300 ?
        "Lots of duplicates: many repeaters overlap here (normal in a dense mesh, but it costs airtime)." :
        "Duplicates are copies it heard from other repeaters and skipped: normal.");
    set_text_if(q_hint, h);
}

// ---- state line + button ----
static void draw_state(const rs_job_t *j, uint32_t now, uint32_t wait) {
    bool mine = !memcmp(j->pub, q_pub, 6);
    bool busy = j->state == RS_SENDING || j->state == RS_LOGIN || j->state == RS_STATUS;
    char m[220]; m[0] = 0;
    lv_color_t c = C_TEXT;
    uint32_t el = now - j->t_start_ms, left = j->timeout_ms > el ? (j->timeout_ms - el) / 1000 + 1 : 0;
    char route[40];
    if (j->flood) snprintf(route, sizeof route, "flood: no stored route");
    else if (!j->hops) snprintf(route, sizeof route, "direct to a neighbour");
    else snprintf(route, sizeof route, "direct, %u hop%s", j->hops, j->hops == 1 ? "" : "s");
    if (!mine && busy) { snprintf(m, sizeof m, "Busy with another repeater's stats. Wait for it to finish."); c = C_DIM; }
    else if (mine) switch (j->state) {
    case RS_SENDING: snprintf(m, sizeof m, "Sending the login..."); break;
    case RS_LOGIN: snprintf(m, sizeof m, "Login sent (%s). Waiting for the repeater, up to %lu s more...", route, (unsigned long)left); break;
    case RS_STATUS: snprintf(m, sizeof m, "Logged in as %s. Asking for its stats, up to %lu s more...",
                             RS_ROLE(j->perms) == 0 ? "guest" : RS_ROLE(j->perms) == 1 ? "read-only" : "a user with more rights (only stats are read)", (unsigned long)left); break;
    case RS_DONE:
        snprintf(m, sizeof m, "Got it.%s", j->saved ? " Password saved for this repeater." :
                 j->not_saved_admin ? " Nothing saved: this repeater gives this console admin rights (set on the repeater). Only stats were read." :
                 j->not_saved_full ? " Password not saved: 32 repeaters already have one saved." :
                 j->not_saved_unsure ? " Password not saved: the earlier login may have answered late. Ask again with Remember ticked to save it." : "");
        c = j->not_saved_admin || j->not_saved_unsure ? C_WARN : C_GOOD; break;
    case RS_F_NOANSWER:
        snprintf(m, sizeof m, j->clock_unset ? "No answer to the login. This console's clock isn't set: a repeater that has seen it before ignores "
                 "an older timestamp. Get a GPS fix, then retry." : "No answer to the login: wrong password (repeaters stay silent then), or it's out of range or busy.");
        c = C_BAD; break;
    case RS_F_DENIED: snprintf(m, sizeof m, "The repeater refused the login: wrong password."); c = C_BAD; break;
    case RS_F_TIMEOUT:
        snprintf(m, sizeof m, j->clock_unset ? "Logged in, but the stats didn't come back. This console's clock isn't set: the repeater may "
                 "ignore the request as too old. Get a GPS fix, then retry." : "Logged in, but the stats didn't come back in time. Retry in a moment.");
        c = C_BAD; break;
    case RS_F_BADREPLY: snprintf(m, sizeof m, "A reply came back but didn't look like repeater stats (unusual firmware?)."); c = C_BAD; break;
    case RS_F_SEND: snprintf(m, sizeof m, "Couldn't send right now (radio busy). Retry in a moment."); c = C_BAD; break;
    case RS_F_NOTREPEATER: snprintf(m, sizeof m, "This contact isn't a repeater any more, or it was removed."); c = C_BAD; break;
    case RS_F_WAIT: snprintf(m, sizeof m, "Too soon: one stats check per 30 s, the same repeater once a minute, 20 an hour."); c = C_WARN; break;
    case RS_F_BADPW: snprintf(m, sizeof m, "Password: up to 15 plain characters (no accents or emoji)."); c = C_BAD; break;
    default: break;
    }
    if (!m[0] && !busy && !q_clock) {                                // nothing else to say: warn before a login that may be ignored
        snprintf(m, sizeof m, LV_SYMBOL_WARNING " Clock not set (no GPS fix yet). A repeater this console has logged in to before may ignore the login.");
        c = C_WARN;
    }
    set_text_if(q_state, m); text_color_if(q_state, c);
    bool failed = mine && j->state >= RS_F_NOANSWER;
    char b[40];
    if (busy) snprintf(b, sizeof b, mine ? "Working..." : "Busy...");
    else if (wait) snprintf(b, sizeof b, "Wait %lu s", (unsigned long)(wait / 1000 + 1));
    else if (failed) snprintf(b, sizeof b, LV_SYMBOL_REFRESH "  Retry");
    else snprintf(b, sizeof b, LV_SYMBOL_DOWNLOAD "  Get stats");
    set_text_if(q_btnl, b);
    bool dis = busy || wait;
    text_color_if(q_btnl, dis ? C_DIM : C_ON_ACC);                    // the label doesn't share the button's state
    if (dis != lv_obj_has_state(q_btn, LV_STATE_DISABLED)) { if (dis) lv_obj_add_state(q_btn, LV_STATE_DISABLED); else lv_obj_remove_state(q_btn, LV_STATE_DISABLED); }
    show_if(q_forget, q_saved);
    static int ph = -1;                                              // placeholder: only on a real change
    if (ph != (int)q_saved) { ph = q_saved; lv_textarea_set_placeholder_text(q_pw, q_saved ? "Saved (or type new)" : "Guest password (blank)"); }
}

static void q_tick(void) {
    static rs_job_t j; static rs_entry_t e;                         // off the LVGL task stack
    uint32_t now = now32();
    repstat_get_job(&j);
    bool news = j.seq != q_seen_seq, sec = now - q_last_sec >= 1000;
    if (!news && !sec) return;
    if (sec) { q_last_sec = now; static hx_status_t st; hx_get_status(&st); q_clock = st.clock_set; }
    if (news) {
        bool done_mine = j.state == RS_DONE && !memcmp(j.pub, q_pub, 6);
        if (done_mine || q_seen_seq == (uint32_t)-1) q_saved = repstat_pw_saved(q_pub);   // NVS only on a real change
        q_seen_seq = j.seq;
    }
    draw_state(&j, now, repstat_wait_ms(q_pub));
    bool have = repstat_get(q_pub, &e);
    show_if(q_empty, !have); show_if(q_grid, have); show_if(q_hint, have);
    if (!have) {                                                     // what to do (or what is happening) right now
        bool busy = j.state == RS_SENDING || j.state == RS_LOGIN || j.state == RS_STATUS, mine = !memcmp(j.pub, q_pub, 6);
        set_text_if(q_empty, busy && mine ? "No reading yet: asking the repeater now. Its counters appear here when the answer comes back." :
            busy ? "No reading yet. Another repeater's stats are being fetched: tap Get stats when that finishes." :
            "No reading yet. Tap Get stats: this console logs in as a guest (a blank password works on most repeaters) and "
            "asks for its counters. Read-only: nothing on the repeater changes.\n\n"
            "A typed password goes only to this repeater, encrypted. It is never shown, logged or put on the web dashboard, "
            "and it is kept on this console only if you tick Remember (and only if it gives guest or read-only access).");
    }
    if (have && (news || e.t_ms != q_drawn_ms || sec)) { q_drawn_ms = e.t_ms; draw_result(&e, now); }
}

void ui_repstat_open(const uint8_t pub6[6], const char *name) {
    if (!pub6) return;
    if (!q_ov) build();
    memcpy(q_pub, pub6, 6);
    const hx_contact_t *c = NULL;
    for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, pub6, 6)) { c = &s_oc[i]; break; }
    char sub[96], route[20];
    route_txt(route, sizeof route, c ? c->path_len : 0xFF);
    snprintf(sub, sizeof sub, "%02X%02X%02X%02X%02X%02X \xC2\xB7 %s", pub6[0], pub6[1], pub6[2], pub6[3], pub6[4], pub6[5], route);
    set_text_if(q_name, name && name[0] ? name : "Repeater");
    set_text_if(q_sub, sub);
    pw_clear();
    lv_obj_remove_state(q_rem, LV_STATE_CHECKED);
    q_seen_seq = (uint32_t)-1; q_drawn_ms = 1; q_last_sec = 0;
    kb_hide();
    lv_obj_remove_flag(q_ov, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_to_index(q_ov, -1);
    lv_timer_resume(q_tm);
    q_tick();
}
