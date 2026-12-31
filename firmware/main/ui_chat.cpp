#include "ui_int.h"
#include "chq_fmt.h"
#include "chasqui.h"
#include "hw.h"
#include "reach.h"
#include "esp_timer.h"

// ================= CHAT =================
// Left: channels and recent direct messages (icon, last line, unread count). Right: the conversation as bubbles,
// a live byte counter and SEND. Long-press a bubble for Resend / Copy / Packet details / Block sender. Everything is rebuilt only
// when the message list version changes (or the page opens); the reader's scroll position is kept.
// conversation key: chan >= 0, or chan == -1 with peer prefix
static void chat_open_chan(int idx);
static void mark_conv_read(void);
static void counter_update(void);
static bool send_text(const char *t);
static int c_chan = 0; static uint8_t c_peer[6]; static char c_title[48] = "Public";
static lv_obj_t *c_list, *c_view, *c_input, *c_head, *c_stats, *c_count, *c_send;
static size_t s_name_len;                     // our node name length (channel posts carry "Name: ")
static bool s_pressing; static uint32_t s_press_ms;   // a finger is on a bubble: don't rebuild under it

// one snapshot of the message history, refreshed when its version changes (shared by list, view and unread)
EXT_RAM_BSS_ATTR static hx_msg_t s_buf[HX_MSG_HIST];
static int s_n;
static void snap(void) { s_n = hx_get_messages(s_buf, HX_MSG_HIST, 0); }
static hx_msg_t *msg_by_id(uint32_t id) { for (int i = s_n - 1; i >= 0; i--) if (s_buf[i].id == id) return &s_buf[i]; return NULL; }
// heard-by counts arrive in bursts: patch them into the snapshot in place (a few bytes) instead of a full snap()
static bool msg_in_conv(const hx_msg_t *m);
static bool heard_patch(void) {
    hx_heard_t h[HX_HEARD_TRACK];
    int n = hx_get_heard(h, HX_HEARD_TRACK);
    bool vis = false;
    for (int i = 0; i < n; i++) {
        hx_msg_t *m = msg_by_id(h[i].id);
        if (!m || (m->heard == h[i].heard && m->heard_n == h[i].heard_n && !memcmp(m->heard_by, h[i].heard_by, sizeof m->heard_by))) continue;
        m->heard = h[i].heard; m->heard_n = h[i].heard_n; memcpy(m->heard_by, h[i].heard_by, sizeof m->heard_by);
        vis |= msg_in_conv(m);
    }
    return vis;                                                     // something in the open conversation changed
}

// Verified mark: messages sent in the last 15 minutes are given to the server check; the count comes back later.
static bool vfy_hash(const hx_msg_t *m) { if (!m->outgoing || !m->pk.tx || m->state == HX_ST_FAILED) return false; for (int i = 0; i < 8; i++) if (m->pk.hash[i]) return true; return false; }
static void verify_scan(void) {
    if (!prefs()->verify) return;
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    reach_verify_mine(s_mine, s_mine_n);
    for (int i = 0; i < s_n; i++) if (vfy_hash(&s_buf[i])) reach_verify_track(s_buf[i].pk.hash, now - s_buf[i].pk.t_ms, prefs()->verify_n);
}
static int verified(const hx_msg_t *m) {                    // observers, once enough of them heard it; else 0
    if (!prefs()->verify || !vfy_hash(m)) return 0;
    int n = reach_verify_count(m->pk.hash); return n >= prefs()->verify_n ? n : 0;
}
static bool msg_in_conv(const hx_msg_t *m) {
    if (c_chan >= 0) return m->kind == HX_MSG_CHAN && m->chan == c_chan;
    return m->kind == HX_MSG_DM && !memcmp(m->peer, c_peer, 6);
}
// MeshCore sends at most 160 bytes, and a channel post also carries "YourName: ". The command queue keeps
// HX_TEXT_MAX - 1 bytes plus the terminator, so a DM stops at 159 rather than being cut by one byte.
static size_t conv_limit(void) {
    if (c_chan < 0) return HX_TEXT_MAX - 1;
    size_t lim = 160;
    if (c_chan >= 0) { size_t pre = s_name_len + 2; lim = pre < lim ? lim - pre : 0; }
    return lim;
}
static void hm(char *o, size_t n, uint32_t t, bool clock_set) {
    o[0] = 0;
    if (clock_set && t > 1700000000u) { time_t tt = t; struct tm tm; localtime_r(&tt, &tm); prefs_time(o, n, "%H:%M", &tm); }
}
static void contact_for(const uint8_t pub6[6], const hx_contact_t **out) {
    *out = NULL;
    for (int i = 0; i < s_oc_n; i++) if (!memcmp(s_oc[i].pub, pub6, 6)) { *out = &s_oc[i]; return; }
}

// ---- long-press menu (built once, on the top layer) ----
static lv_obj_t *mn_ov, *mn_card, *mn_resend, *mn_info;
// Channel messages carry the sender's name as plain text (no signature), so a name is a claim. Flag only the cases
// worth a second look: our own name on someone else's message, a name no contact uses, or one two contacts share.
// 0 = nothing to flag. why: the long-press explanation.
static const char *chan_name_tag(const hx_msg_t *m, const char **why) {
    static hx_status_t st; hx_get_status(&st);
    if (!m->from[0]) { *why = "This message has no sender name. Channel names are typed text, not checked."; return "no name"; }
    if (st.named && !strcmp(m->from, st.name)) { *why = "Someone else used this console's name. Channel names are typed text: anyone with the channel key can type any name."; return "uses your name"; }
    int n = 0;
    for (int i = 0; i < s_oc_n; i++) if (!strcmp(s_oc[i].name, m->from)) n++;
    if (n == 1) { *why = "The name matches one of your contacts. Channel names are typed text, so this is likely, not proven."; return NULL; }
    if (n > 1) { *why = "More than one of your contacts uses this name, so it can't tell which one sent it."; return "name shared"; }
    *why = "No contact you've heard uses this name. Channel names are typed text: anyone with the channel key can type any name.";
    return "unknown name";
}
static uint32_t s_menu_id, s_pending_id;
static void menu_hide(void) { if (mn_ov) lv_obj_add_flag(mn_ov, LV_OBJ_FLAG_HIDDEN); }
// The mesh task allows chat sends 1 s apart and 10 a minute (it refuses the rest). Ask it first and say so here,
// so a send over the limit is never posted at all.
static bool chat_slow(void) {
    uint32_t w = hx_chat_wait_ms();
    if (!w) return false;
    char m[48]; snprintf(m, sizeof m, "Slow down: %lu s", (unsigned long)((w + 999) / 1000));
    toast(m); return true;
}
// An outgoing message that never went on the air: refused by the send limit (no packet record), or the radio
// refused it. Nobody saw it, so sending it again needs no warning about duplicates.
static bool never_sent(const hx_msg_t *m) { return m->outgoing && m->state == HX_ST_FAILED && (!m->pk.tx || m->kind == HX_MSG_CHAN); }
static bool resend_ok(const hx_msg_t *m) {                 // UI side of the rate limit (the mesh task checks again)
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    if (m->resend_ms && now - m->resend_ms < HX_RESEND_GAP_MS) { toast("Just sent. Wait a few seconds before sending it again."); return false; }
    if (m->kind == HX_MSG_DM && m->state == HX_ST_SENT) { toast("Still waiting for it to be confirmed. Resend if it fails."); return false; }
    return true;
}
static void chan_resend_yes(void) {
    const hx_msg_t *m = msg_by_id(s_pending_id);
    if (m && resend_ok(m) && !chat_slow()) toast(hx_cmd_resend(m->id, false) ? "Posted again" : "Busy, try again");
}
static void do_resend_ui(const hx_msg_t *m, bool reset) {
    if (!m || !m->outgoing || !resend_ok(m) || chat_slow()) return;
    if (m->kind == HX_MSG_CHAN && !never_sent(m)) {
        s_pending_id = m->id;
        confirm("Post again?", "Everyone in this channel will see the message twice.", "Post again", chan_resend_yes);
        return;
    }
    if (!hx_cmd_resend(m->id, reset)) { toast("Busy, try again"); return; }
    toast(reset ? "Finding a new route and sending again" : m->kind == HX_MSG_CHAN ? "Posting it now" : "Sending again");
}
// The sender of a channel message, as a contact we can DM: only when exactly one chat contact uses that name
// (channel names are typed text, so a name shared by two contacts can't say which one it was).
static const hx_contact_t *chan_sender_contact(const hx_msg_t *m) {
    const hx_contact_t *hit = NULL;
    if (!m->from[0]) return NULL;
    for (int i = 0; i < s_oc_n; i++) if (s_oc[i].type == 1 && !strcmp(s_oc[i].name, m->from)) { if (hit) return NULL; hit = &s_oc[i]; }
    return hit;
}
// "@[Name] ": the mention the MeshCore apps use for a reply in a channel. Empty for a DM (the chat is already theirs).
static void mention_of(char *o, size_t n, const hx_msg_t *m) {
    o[0] = 0;
    if (m->kind == HX_MSG_CHAN && !m->outgoing && m->from[0]) snprintf(o, n, "@[%s] ", m->from);
}
static void open_input(void) {                                         // put the cursor at the end and bring the keyboard up
    lv_textarea_set_cursor_pos(c_input, LV_TEXTAREA_CURSOR_LAST);
    lv_obj_add_state(c_input, LV_STATE_FOCUSED);
    lv_obj_send_event(c_input, LV_EVENT_CLICKED, NULL);
    counter_update();
}
enum { A_RESEND, A_COPY, A_INFO, A_REPLY, A_DM, A_BLOCK, A_REACT };
static const char *const REACT[] = {"\xF0\x9F\x91\x8D", "\xE2\x9D\xA4", "\xF0\x9F\x98\x82", "\xF0\x9F\x99\x8F", "\xE2\x9C\x85"};   // thumbs up, heart, laugh, thanks, done
#define N_REACT 5
// Block sender: offered on someone else's message, but not in the Chasqui team channel (a teammate's call for help
// must always get through) and not for an unsigned channel post (no name to block by).
static bool team_chan(int chan) { chq_state_t q; chq_get(&q); return q.on && q.chan >= 0 && q.chan == chan; }
static bool can_block(const hx_msg_t *m) {
    if (!m || m->outgoing) return false;
    if (m->kind == HX_MSG_DM) return true;
    return m->kind == HX_MSG_CHAN && m->from[0] && !team_chan(m->chan);
}
static void block_yes(void) {
    const hx_msg_t *m = msg_by_id(s_menu_id);
    if (!can_block(m)) { toast("That message is no longer in the history"); return; }
    if (!hx_block_sender(m->from, m->kind == HX_MSG_DM ? m->peer : NULL)) { toast("Couldn't block: no name or key to block by"); return; }
    char t[HX_NAME_MAX + 64]; snprintf(t, sizeof t, "Blocked %s. Unblock in Settings > Blocked", m->from[0] ? m->from : "that contact");
    toast(t);
}
static void block_ask(const hx_msg_t *m) {
    static char title[HX_NAME_MAX + 16];
    snprintf(title, sizeof title, "Block %s?", m->from[0] ? m->from : "this contact");
    confirm(title, m->kind == HX_MSG_DM
                ? "Their new messages won't show on this console: no line, chime or notice. Their channel posts under this name go too. Unblock in Settings > Blocked."
                : "New posts signed with this name won't show on this console: no line, chime or notice. Channel names aren't checked, so anyone can use it. Unblock in Settings > Blocked.",
            "Block", block_yes);
}
static void menu_cb(lv_event_t *e) {
    int act = (int)(intptr_t)lv_event_get_user_data(e);
    menu_hide();
    const hx_msg_t *m = msg_by_id(s_menu_id);
    if (!m) { toast("That message is no longer in the history"); return; }
    if (act == A_RESEND) do_resend_ui(m, false);
    else if (act == A_COPY) { lv_textarea_set_text(c_input, m->text); counter_update(); }
    else if (act == A_INFO) ui_reach_open_msg(m);
    else if (act == A_BLOCK) { if (can_block(m)) block_ask(m); }
    else if (act == A_REPLY) {
        char at[HX_NAME_MAX + 6]; mention_of(at, sizeof at, m);
        const char *cur = lv_textarea_get_text(c_input);
        if (at[0] && !(cur && strstr(cur, at))) {                      // keep what was already typed after the mention
            char buf[HX_TEXT_MAX + 1]; snprintf(buf, sizeof buf, "%s%s", at, cur ? cur : "");
            lv_textarea_set_text(c_input, buf);
        }
        open_input();
    } else if (act == A_DM) {
        const hx_contact_t *c = chan_sender_contact(m);
        if (!c) { toast("No single contact uses that name"); return; }
        char at[HX_NAME_MAX + 6]; mention_of(at, sizeof at, m);
        const char *cur = lv_textarea_get_text(c_input);
        if (cur && at[0] && !strncmp(cur, at, strlen(at))) {          // a private chat needs no @mention
            char rest[HX_TEXT_MAX + 1]; snprintf(rest, sizeof rest, "%s", cur + strlen(at));   // copy first: cur is the box's own buffer
            lv_textarea_set_text(c_input, rest); counter_update();
        }
        ui_open_dm(c->pub, c->name);
        toast("Private chat with the contact who uses this name (channel names aren't checked)");
    } else if (act >= A_REACT && act < A_REACT + N_REACT) {
        char at[HX_NAME_MAX + 6], t[HX_NAME_MAX + 16];
        mention_of(at, sizeof at, m);
        snprintf(t, sizeof t, "%s%s", at, REACT[act - A_REACT]);
        if (send_text(t)) toast("Reaction sent");
    }
}
static lv_obj_t *mn_react, *mn_reply, *mn_dm, *mn_block;
static void menu_bg_cb(lv_event_t *e) { if (lv_event_get_target(e) == mn_ov) menu_hide(); }
static void menu_build(void) {
    mn_ov = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(mn_ov, 0, 0); lv_obj_set_size(mn_ov, 1024, 600);
    lv_obj_set_style_bg_opa(mn_ov, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(mn_ov, 0, 0); lv_obj_set_style_pad_all(mn_ov, 0, 0);
    lv_obj_remove_flag(mn_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(mn_ov, menu_bg_cb, LV_EVENT_CLICKED, NULL);   // tap anywhere else closes
    mn_card = lv_obj_create(mn_ov);
    lv_obj_set_size(mn_card, 280, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(mn_card, C_CARD, 0); lv_obj_set_style_border_color(mn_card, C_ACC, 0); lv_obj_set_style_border_width(mn_card, 1, 0);
    lv_obj_set_style_radius(mn_card, 8, 0); lv_obj_set_style_pad_all(mn_card, 8, 0); lv_obj_set_style_pad_row(mn_card, 6, 0);
    lv_obj_set_flex_flow(mn_card, LV_FLEX_FLOW_COLUMN); lv_obj_remove_flag(mn_card, LV_OBJ_FLAG_SCROLLABLE);
    mn_info = text(mn_card, &hx_f14, C_DIM, 0, 0, "Channel names aren't checked: anyone with the channel key can type any name.");
    lv_obj_set_width(mn_info, 264); lv_label_set_long_mode(mn_info, LV_LABEL_LONG_MODE_WRAP);
    mn_react = lv_obj_create(mn_card);                                  // quick reactions: sent as a reply right away
    lv_obj_set_size(mn_react, 264, 48);
    lv_obj_set_style_bg_opa(mn_react, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(mn_react, 0, 0); lv_obj_set_style_pad_all(mn_react, 0, 0);
    lv_obj_set_flex_flow(mn_react, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(mn_react, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(mn_react, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < N_REACT; i++) {
        lv_obj_t *b = button(mn_react, 0, 0, 48, 48, REACT[i], menu_cb, (void *)(intptr_t)(A_REACT + i), false);
        lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &hx_f20, 0);
        lv_obj_center(lv_obj_get_child(b, 0));
    }
    static const struct { int act; const char *lab; } row[] = {
        {A_REPLY, LV_SYMBOL_NEW_LINE "  Reply"}, {A_DM, LV_SYMBOL_ENVELOPE "  Message privately"},
        {A_RESEND, LV_SYMBOL_REFRESH "  Resend"}, {A_COPY, LV_SYMBOL_EDIT "  Copy to input box"}, {A_INFO, LV_SYMBOL_LIST "  Packet details"},
        {A_BLOCK, LV_SYMBOL_CLOSE "  Block sender"}};
    for (unsigned i = 0; i < sizeof row / sizeof row[0]; i++) {
        lv_obj_t *b = button(mn_card, 0, 0, 264, 48, row[i].lab, menu_cb, (void *)(intptr_t)row[i].act, false);
        lv_obj_t *l = lv_obj_get_child(b, 0); lv_obj_align(l, LV_ALIGN_LEFT_MID, 6, 0);
        if (row[i].act == A_RESEND) mn_resend = b;
        if (row[i].act == A_REPLY) mn_reply = b;
        if (row[i].act == A_DM) mn_dm = b;
        if (row[i].act == A_BLOCK) { mn_block = b; lv_obj_set_style_text_color(l, C_WARN, 0); }
    }
    lv_obj_add_flag(mn_ov, LV_OBJ_FLAG_HIDDEN);
}
static void bubble_cb(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) { s_pressing = true; s_press_ms = (uint32_t)(esp_timer_get_time() / 1000); return; }
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) { s_pressing = false; return; }
    if (code != LV_EVENT_LONG_PRESSED) return;
    const hx_msg_t *m = msg_by_id((uint32_t)(uintptr_t)lv_event_get_user_data(e));
    if (!m) return;
    if (!mn_ov) menu_build();
    s_menu_id = m->id;
    show_if(mn_resend, m->outgoing);
    show_if(mn_react, !m->outgoing);
    show_if(mn_reply, !m->outgoing);
    show_if(mn_dm, !m->outgoing && m->kind == HX_MSG_CHAN && chan_sender_contact(m));
    show_if(mn_block, can_block(m));
    bool unv = !m->outgoing && m->kind == HX_MSG_CHAN;                      // explain the sender name
    if (unv) { const char *why = ""; chan_name_tag(m, &why); lv_label_set_text(mn_info, why); }
    show_if(mn_info, unv);
    lv_point_t pt = {512, 300};
    lv_indev_t *in = lv_indev_active(); if (in) lv_indev_get_point(in, &pt);
    lv_obj_update_layout(mn_card);                                          // real height with the rows now shown
    int h = (int)lv_obj_get_height(mn_card);
    int x = pt.x - 140, y = pt.y - h / 2;
    if (x < 8) x = 8;
    if (x > 1024 - 288) x = 1024 - 288;
    if (y < 8) y = 8;
    if (y > 600 - h - 8) y = 600 - h - 8;
    lv_obj_set_pos(mn_card, x, y);
    lv_obj_remove_flag(mn_ov, LV_OBJ_FLAG_HIDDEN);
}
static void resend_btn_cb(lv_event_t *e) {
    uintptr_t v = (uintptr_t)lv_event_get_user_data(e);
    do_resend_ui(msg_by_id((uint32_t)(v >> 1)), v & 1);
}

// ---- bubbles ----
static lv_obj_t *meta_row(lv_obj_t *b) {
    lv_obj_t *r = lv_obj_create(b);
    lv_obj_set_size(r, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(r, 0, 0); lv_obj_set_style_pad_all(r, 0, 0);
    lv_obj_set_style_pad_column(r, 10, 0); lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    no_click(r);
    return r;
}
static lv_obj_t *mono(lv_obj_t *p, lv_color_t c, const char *t) { return text(p, &hx_mono12, c, 0, 0, t); }
#define BUBBLE_MAX 470
// a small word on your own bubble: its colour moved towards the text, or the text itself on a light theme, so it reads
static lv_color_t on_mine(lv_color_t c) { return lv_color_mix(C_TEXT, c, hx_th()->light ? LV_OPA_COVER : 110); }
static void bubble(const hx_msg_t *m, const hx_status_t *st, uint32_t now_ms) {
    lv_obj_t *parent = c_view;
    if (m->outgoing) {                                          // full-width row, bubble pushed to the right
        parent = lv_obj_create(c_view);
        lv_obj_set_size(parent, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(parent, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(parent, 0, 0); lv_obj_set_style_pad_all(parent, 0, 0);
        lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(parent, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        no_click(parent);
    }
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT); lv_obj_set_style_max_width(b, BUBBLE_MAX, 0);
    lv_obj_set_style_bg_color(b, m->outgoing ? C_MINE : C_BG, 0); lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_border_color(b, m->outgoing ? C_ACC : C_LINE, 0);
    lv_obj_set_style_border_opa(b, m->outgoing ? LV_OPA_60 : LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(b, 12, 0); lv_obj_set_style_pad_ver(b, 8, 0); lv_obj_set_style_pad_row(b, 3, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    if (m->outgoing) lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(b, bubble_cb, LV_EVENT_ALL, (void *)(uintptr_t)m->id);
    lv_obj_set_style_border_color(b, C_ACC, LV_STATE_PRESSED); lv_obj_set_style_border_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);   // held: menu coming
    if (!m->outgoing && st->named) {                                    // someone mentioned this console: "@[Name]"
        char at[HX_NAME_MAX + 4]; snprintf(at, sizeof at, "@[%s]", st->name);
        if (strstr(m->text, at)) { lv_obj_set_style_border_color(b, C_WARN, 0); lv_obj_set_style_border_width(b, 2, 0); }
    }

    if (!m->outgoing) {
        lv_obj_t *nr = meta_row(b);
        lv_obj_t *fl = text(nr, &hx_ox14, C_ACC, 0, 0, m->from[0] ? m->from : "?");
        lv_obj_set_style_pad_top(fl, 3, 0);                     // room for accents on capitals (Ñ, Ü) from the fallback font
        // channel names aren't authenticated (anyone with the key can type any name): a tag only when the name
        // looks off, explained in the long-press menu. DMs are tied to the sender's key.
        if (m->kind == HX_MSG_CHAN) {
            const char *why; const char *tag = chan_name_tag(m, &why);
            if (tag) { lv_obj_t *u = mono(nr, strcmp(tag, "unknown name") ? C_WARN : C_FAINT, tag); lv_obj_set_style_pad_top(u, 2, 0); }
        }
    }
    lv_obj_t *l = lv_label_create(b);
    chq_msg_t cq; char ct[160];                                  // a Chasqui team line reads as words, not code
    if (m->kind == HX_MSG_CHAN && chq_parse(m->text, &cq)) { chq_describe(&cq, ct, sizeof ct); lv_label_set_text(l, ct); }
    else lv_label_set_text(l, m->text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_max_width(l, BUBBLE_MAX - 26, 0);
    lv_obj_set_style_text_font(l, &hx_f18, 0); lv_obj_set_style_text_color(l, C_TEXT, 0);

    char t[96], when[12]; hm(when, sizeof when, m->t, st->clock_set);
    lv_obj_t *r = meta_row(b);
    if (!m->outgoing) {
        bool flood = m->pk.len ? m->pk.route <= 1 : true;         // older records: hops 0 = direct
        if (flood) snprintf(t, sizeof t, "%u hop%s", m->hops, m->hops == 1 ? "" : "s"); else snprintf(t, sizeof t, "direct");
        mono(r, m->hops <= 2 ? C_GOOD : m->hops <= 4 ? C_ACC : C_WARN, t);
        snprintf(t, sizeof t, "SNR %.1f", m->snr); mono(r, C_MUTE, t);
        if (when[0]) mono(r, C_MUTE, when);
        return;
    }
    if (when[0]) mono(r, on_mine(C_MUTE), when);
    if (m->resent) mono(r, on_mine(C_MUTE), "resent");
    else if (m->state == HX_ST_ACKED) mono(r, on_mine(C_GOOD), LV_SYMBOL_OK " delivered");
    else if (m->state == HX_ST_FAILED) mono(r, on_mine(C_BAD), !m->pk.tx ? "not sent: too fast" : m->kind == HX_MSG_DM ? "not confirmed" : "not sent");
    else mono(r, on_mine(C_DIM), m->kind == HX_MSG_DM ? "sent, waiting" : "sent");
    if (m->heard) {                                             // repeaters we heard passing it on
        int o = snprintf(t, sizeof t, LV_SYMBOL_OK " heard by %u", m->heard_n ? m->heard_n : 1);
        int nb = m->heard_n < 3 ? m->heard_n : 3;
        for (int i = 0; i < nb && o > 0 && o < (int)sizeof t; i++) {
            const char *nm = reach_hash_name(m->heard_by[i], 2);
            char cut[12] = "";
            if (nm) { size_t k = strnlen(nm, 10); while (k && ((unsigned char)nm[k] & 0xC0) == 0x80) k--; memcpy(cut, nm, k); cut[k] = 0; }   // whole letters only
            if (nm) o += snprintf(t + o, sizeof t - o, "%s%s", i ? ", " : " (", cut);
            else o += snprintf(t + o, sizeof t - o, "%s%02X%02X", i ? ", " : " (", m->heard_by[i][0], m->heard_by[i][1]);
        }
        if (nb && o > 0 && o < (int)sizeof t) snprintf(t + o, sizeof t - o, "%s)", m->heard_n > nb ? ", \xE2\x80\xA6" : "");
        mono(nb ? meta_row(b) : r, on_mine(C_GOOD), t);                  // with names it's up to ~380 px: own line, or the bubble clips it
    }
    if (int vn = verified(m)) { snprintf(t, sizeof t, LV_SYMBOL_OK " Verified: %d%s observers heard it", vn, vn >= RX_REPORTS_MAX ? "+" : ""); if (vn == 1) snprintf(t, sizeof t, LV_SYMBOL_OK " Verified: 1 observer heard it"); mono(meta_row(b), on_mine(C_ACC), t); }
    if (m->state == HX_ST_FAILED && !m->resent) {                // offer to send it again (DM not confirmed, or never sent)
        lv_obj_t *br = meta_row(b);
        lv_obj_t *rb = button(br, 0, 0, 120, 44, LV_SYMBOL_REFRESH " Resend", resend_btn_cb, (void *)(uintptr_t)((uintptr_t)m->id << 1), true);
        lv_obj_set_style_text_font(lv_obj_get_child(rb, 0), &hx_f16, 0);
        const hx_contact_t *c = NULL; if (m->kind == HX_MSG_DM) contact_for(m->peer, &c);
        if (m->kind == HX_MSG_DM && m->pk.tx && m->tries >= 1 && c && c->path_len != 0xFF) {   // failed again on the stored route: offer a fresh one
            lv_obj_t *nb2 = button(br, 0, 0, 210, 44, "New route + resend", resend_btn_cb, (void *)(uintptr_t)(((uintptr_t)m->id << 1) | 1), false);
            lv_obj_set_style_text_font(lv_obj_get_child(nb2, 0), &hx_f16, 0);
        }
    }
    (void)now_ms;
}

static void chat_render(void) {
    // keep the reader's place: only jump to the newest message if they were already at the bottom
    bool at_bottom = lv_obj_get_scroll_bottom(c_view) < 24;
    int32_t keep_y = lv_obj_get_scroll_y(c_view);
    hx_status_t cst; hx_get_status(&cst);
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    lv_obj_clean(c_view);
    int total = 0; for (int i = 0; i < s_n; i++) if (msg_in_conv(&s_buf[i])) total++;
    int skip = total > 50 ? total - 50 : 0;                      // show the newest 50
    // header stats, from the real history: how many heard (today once the clock is set) and their average hops
    int heard = 0, hops = 0; time_t now = cst.clock; struct tm tn; localtime_r(&now, &tn);
    for (int i = 0; i < s_n; i++) {
        const hx_msg_t *m = &s_buf[i];
        if (!msg_in_conv(m)) continue;
        if (!m->outgoing) {
            bool today = true;
            if (cst.clock_set) { time_t tt = m->t; struct tm tm; localtime_r(&tt, &tm); today = m->t > 1700000000u && tm.tm_yday == tn.tm_yday && tm.tm_year == tn.tm_year; }
            if (today) { heard++; hops += m->hops; }
        }
        if (skip) { skip--; continue; }
        bubble(m, &cst, now_ms);
    }
    if (!total) {                                                    // empty conversation: say what to do here
        lv_obj_t *e = text(c_view, &hx_f16, C_MUTE, 0, 0, c_chan >= 0
            ? "No messages here yet. Type below to post to everyone on this channel.\n\nLong-press any message to reply, react, copy or see packet details."
            : "No messages yet. Type below to send a direct message.\n\nLong-press any message to reply, react, copy or see packet details.");
        lv_obj_set_width(e, LV_PCT(100)); lv_label_set_long_mode(e, LV_LABEL_LONG_MODE_WRAP);
    }
    char st[64] = "";
    if (heard) snprintf(st, sizeof st, "%d heard %s \xC2\xB7 avg %.1f hops", heard, cst.clock_set ? "today" : "since start", (double)hops / heard);
    set_text_if(c_stats, st);
    lv_obj_update_layout(c_view);
    lv_obj_scroll_to_y(c_view, at_bottom ? LV_COORD_MAX : keep_y, LV_ANIM_OFF);
    if (s_page == P_CHAT) { mark_conv_read(); badges_update(); }    // what's on screen counts as read
}
// ---- unread tracking: channels by index, DMs by peer (newest 8 conversations) ----
#define DM_PEERS 8
typedef struct { uint8_t pub[6]; char name[HX_NAME_MAX]; uint32_t recent, last_in, read; } dmpeer_t;
static dmpeer_t s_dm[DM_PEERS]; static int s_dm_n;
static uint32_t s_chan_last[HX_UI_CHANNELS], s_chan_read[HX_UI_CHANNELS];
int chat_unread_total(void) {
    int n = 0;
    for (int i = 0; i < HX_UI_CHANNELS; i++) if (s_chan_last[i] > s_chan_read[i]) n++;
    for (int i = 0; i < s_dm_n; i++) if (s_dm[i].last_in > s_dm[i].read) n++;
    return n;
}
static void unread_scan(void) {
    for (int i = 0; i < s_n; i++) {
        const hx_msg_t *m = &s_buf[i];
        if (m->kind == HX_MSG_CHAN) {
            if (!m->outgoing && m->chan >= 0 && m->chan < HX_UI_CHANNELS && m->id > s_chan_last[m->chan]) s_chan_last[m->chan] = m->id;
            continue;
        }
        int k = 0; while (k < s_dm_n && memcmp(s_dm[k].pub, m->peer, 6)) k++;
        if (k == s_dm_n) {
            if (s_dm_n < DM_PEERS) s_dm_n++;
            else {                                                    // replace the oldest, but only for a newer message:
                k = 0; for (int j = 1; j < DM_PEERS; j++) if (s_dm[j].recent < s_dm[k].recent) k = j;
                if (m->id < s_dm[k].recent) continue;                // every rescan would otherwise evict and re-add each
            }                                                         // peer in turn, wiping what was read (9+ peers)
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
static void dm_cb(lv_event_t *e) {
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (k >= 0 && k < s_dm_n) ui_open_dm(s_dm[k].pub, s_dm[k].name[0] ? s_dm[k].name : "Direct message");
}
static void conv_cb(lv_event_t *e) {
    intptr_t v = (intptr_t)lv_event_get_user_data(e);
    if (v >= 0) chat_open_chan((int)v);
}
// ---- conversation list ----
static void section(const char *t) {
    lv_obj_t *h = lv_obj_create(c_list);
    lv_obj_set_size(h, LV_PCT(100), 28);
    lv_obj_set_style_bg_opa(h, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(h, 0, 0); lv_obj_set_style_pad_all(h, 0, 0);
    no_click(h);
    lv_obj_t *d = box(h, 4, 10, 7, 7, C_ACC); lv_obj_set_style_border_width(d, 0, 0); lv_obj_set_style_radius(d, 1, 0); lv_obj_set_style_pad_all(d, 0, 0);
    no_click(d);
    lv_obj_t *l = text(h, &hx_ox14, C_DIM, 20, 6, t); lv_obj_set_style_text_letter_space(l, 2, 0);
}
static void row(const char *icon, const char *name, const char *preview, int unread, bool cur, lv_event_cb_t cb, intptr_t ud) {
    lv_obj_t *b = lv_obj_create(c_list);
    lv_obj_set_size(b, LV_PCT(100), 58);
    lv_obj_set_style_bg_color(b, C_FILL, 0); lv_obj_set_style_bg_opa(b, cur ? LV_OPA_60 : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(b, 0, 0); lv_obj_set_style_radius(b, 6, 0); lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    if (cur) { lv_obj_t *bar = box(b, 0, 9, 3, 40, C_ACC); lv_obj_set_style_border_width(bar, 0, 0); lv_obj_set_style_radius(bar, 0, 0); no_click(bar); }
    lv_obj_t *ic = box(b, 10, 13, 32, 32, C_BG); lv_obj_set_style_radius(ic, 4, 0); lv_obj_set_style_pad_all(ic, 0, 0); no_click(ic);
    lv_obj_t *il = text(ic, &hx_ox18, C_ACC, 0, 0, icon); lv_obj_center(il);
    lv_obj_t *n = text(b, &hx_f16, C_TEXT, 52, 8, name); one_line(n, unread ? 136 : 170);
    lv_obj_t *p = text(b, &hx_mono12, C_MUTE, 52, 32, preview); one_line(p, unread ? 136 : 170);   // up to the count bubble (x 198) or the row edge
    if (unread) {
        char u[12]; snprintf(u, sizeof u, "%d", unread > 99 ? 99 : unread);
        lv_obj_t *c = box(b, 0, 0, 26, 22, C_ACC); lv_obj_set_style_radius(c, 11, 0); lv_obj_set_style_border_width(c, 0, 0); lv_obj_set_style_pad_all(c, 0, 0);
        no_click(c); lv_obj_align(c, LV_ALIGN_RIGHT_MID, -8, 0);
        lv_obj_t *cl = text(c, &hx_ox14, C_ON_ACC, 0, 0, u); lv_obj_center(cl);
    }
}
static void preview_of(char *o, size_t n, const hx_msg_t *m) {
    if (!m) { snprintf(o, n, "no messages yet"); return; }
    // sender cut to 20 bytes on a whole letter (a cut mid UTF-8 sequence would draw a stray glyph)
    const char *f = m->outgoing ? "you" : (m->from[0] ? m->from : "?");
    size_t k = strnlen(f, 20); if (k == 20) while (k && ((unsigned char)f[k] & 0xC0) == 0x80) k--;
    chq_msg_t cq; char ct[160];
    if (m->kind == HX_MSG_CHAN && chq_parse(m->text, &cq)) { chq_describe(&cq, ct, sizeof ct); snprintf(o, n, "%.*s: %s", (int)k, f, ct); }
    else snprintf(o, n, "%.*s: %s", (int)k, f, m->text);
}
static void initial(char *o, const char *name) {              // first letter (whole UTF-8 sequence), upper-cased
    const unsigned char *s = (const unsigned char *)name;
    int n = !s[0] ? 0 : s[0] < 0x80 ? 1 : (s[0] & 0xE0) == 0xC0 ? 2 : (s[0] & 0xF0) == 0xE0 ? 3 : (s[0] & 0xF8) == 0xF0 ? 4 : 0;
    int k = 0; while (k < n && s[k] && (k == 0 || (s[k] & 0xC0) == 0x80)) k++;   // a stray or cut sequence shows '?'

    if (k != n || !n) { o[0] = '?'; o[1] = 0; return; }
    memcpy(o, s, n); o[n] = 0;
    if (n == 1 && o[0] >= 'a' && o[0] <= 'z') o[0] -= 32;
}
static void chat_list_render(void) {
    char names[HX_UI_CHANNELS][HX_NAME_MAX];
    int n = hx_get_channels(names, HX_UI_CHANNELS);
    // last message and unread count per conversation, one pass over the snapshot
    const hx_msg_t *last_c[HX_UI_CHANNELS] = {0}, *last_d[DM_PEERS] = {0}; int un_c[HX_UI_CHANNELS] = {0}, un_d[DM_PEERS] = {0};
    for (int i = 0; i < s_n; i++) {
        const hx_msg_t *m = &s_buf[i];
        if (m->kind == HX_MSG_CHAN) {
            if (m->chan < 0 || m->chan >= HX_UI_CHANNELS) continue;
            last_c[m->chan] = m; if (!m->outgoing && m->id > s_chan_read[m->chan]) un_c[m->chan]++;
        } else for (int k = 0; k < s_dm_n; k++) if (!memcmp(s_dm[k].pub, m->peer, 6)) {
            last_d[k] = m; if (!m->outgoing && m->id > s_dm[k].read) un_d[k]++;
            break;
        }
    }
    lv_obj_clean(c_list);
    char pv[HX_TEXT_MAX + 32];
    section("CHANNELS");
    for (int i = 0; i < n; i++) {
        preview_of(pv, sizeof pv, last_c[i]);
        row("#", names[i], pv, un_c[i], c_chan == i, conv_cb, i);
    }
    if (s_dm_n) {                                                     // recent direct-message conversations, newest first
        section("DIRECT");
        int ord[DM_PEERS]; for (int i = 0; i < s_dm_n; i++) ord[i] = i;
        for (int i = 1; i < s_dm_n; i++) { int v = ord[i], j = i; while (j > 0 && s_dm[ord[j - 1]].recent < s_dm[v].recent) { ord[j] = ord[j - 1]; j--; } ord[j] = v; }
        for (int q = 0; q < s_dm_n; q++) {
            int k = ord[q]; const dmpeer_t *d = &s_dm[k];
            char nm[HX_NAME_MAX], ic[8];
            if (d->name[0]) snprintf(nm, sizeof nm, "%s", d->name); else snprintf(nm, sizeof nm, "%02X%02X", d->pub[0], d->pub[1]);
            initial(ic, nm);
            preview_of(pv, sizeof pv, last_d[k]);
            row(ic, nm, pv, un_d[k], c_chan < 0 && !memcmp(d->pub, c_peer, 6), dm_cb, k);
        }
    }
}
static void set_placeholder(void) {
    char ph[64]; snprintf(ph, sizeof ph, "Message %.40s...", c_title);
    lv_textarea_set_placeholder_text(c_input, ph);
    counter_update();
}
static void chat_open_chan(int idx) {
    char names[HX_UI_CHANNELS][HX_NAME_MAX];
    int n = hx_get_channels(names, HX_UI_CHANNELS);
    if (idx < 0 || idx >= n) return;
    c_chan = idx; snprintf(c_title, sizeof c_title, "%s", names[idx]);
    lv_label_set_text(c_head, c_title); set_placeholder();
    chat_render(); chat_list_render();                               // render first: it marks the conversation read
}
void ui_open_dm(const uint8_t pub6[6], const char *name) {
    c_chan = -1; memcpy(c_peer, pub6, 6);
    snprintf(c_title, sizeof c_title, "%s", name);
    lv_label_set_text(c_head, c_title); set_placeholder();
    show_page(P_CHAT); chat_render(); chat_list_render();
}
// ---- input ----
static void counter_update(void) {
    const char *t = lv_textarea_get_text(c_input);
    size_t len = t ? strlen(t) : 0, lim = conv_limit();               // UTF-8 bytes: most emoji are 4
    char s[24]; snprintf(s, sizeof s, "%u / %u", (unsigned)len, (unsigned)lim);
    set_text_if(c_count, s);
    lv_obj_set_style_text_color(c_count, len > lim ? C_BAD : len + 10 > lim ? C_WARN : C_MUTE, 0);
}
static void input_cb(lv_event_t *) { counter_update(); }
// Send text into the open conversation. All sends from this screen go through here: the name check, the size
// check, the mesh send limit and a 1.5 s guard against double taps.
static bool send_text(const char *t) {
    if (!t || !t[0]) { toast("Type a message first"); return false; }
    hx_status_t st; hx_get_status(&st);
    if (!st.named) { toast("Name this node first (Settings)"); return false; }
    s_name_len = strnlen(st.name, HX_NAME_MAX);
    // Refuse instead of letting the radio cut the message (possibly mid-letter) while the screen shows it whole.
    size_t lim = conv_limit(), len = strlen(t);
    if (len > lim) {
        char m[72]; snprintf(m, sizeof m, "Too long for one mesh message (%u of %u; emoji count as 4)", (unsigned)len, (unsigned)lim);
        toast(m); return false;
    }
    if (chat_slow()) return false;
    // a double tap (or SEND plus the keyboard's Enter) must not post twice: one send per 1.5 s from this screen
    static uint32_t last_ms; uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    if (last_ms && now - last_ms < 1500) { toast("Sent a moment ago. Wait a second before the next one."); return false; }
    last_ms = now ? now : 1;
    if (!(c_chan >= 0 ? hx_cmd_send_chan(c_chan, t) : hx_cmd_send_dm(c_peer, t))) { last_ms = 0; toast("Busy, try again"); return false; }
    return true;
}
static void send_cb(lv_event_t *) {
    if (!send_text(lv_textarea_get_text(c_input))) return;           // on a refusal the text stays in the box
    lv_textarea_set_text(c_input, "");
    counter_update();
}
void build_chat(lv_obj_t *pg) {
    lv_obj_t *left = box(pg, 10, 10, 250, CONTENT_H - 20, C_CARD);
    lv_obj_set_style_radius(left, 8, 0); lv_obj_set_style_pad_all(left, 0, 0);
    c_list = lv_obj_create(left);
    lv_obj_set_pos(c_list, 0, 0); lv_obj_set_size(c_list, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(c_list, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(c_list, 0, 0);
    lv_obj_set_flex_flow(c_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(c_list, 4, 0); lv_obj_set_style_pad_all(c_list, 8, 0);
    lv_obj_set_scroll_dir(c_list, LV_DIR_VER);
    hx_hud_corners(left);

    const int RX = 270, RW = CONTENT_W - RX - 10, RH = CONTENT_H - 20, IW = RW - 28;   // IW: inner width
    lv_obj_t *right = box(pg, RX, 10, RW, RH, C_CARD);
    lv_obj_set_style_radius(right, 8, 0); lv_obj_set_style_pad_all(right, 14, 0);
    hx_hud_corners(right);
    c_head = text(right, &hx_ox24, C_TEXT, 0, 0, c_title);
    one_line(c_head, IW - 300);
    c_stats = text(right, &hx_mono12, C_MUTE, 0, 10, "");
    lv_obj_align(c_stats, LV_ALIGN_TOP_RIGHT, 0, 10);
    lv_obj_t *sep = box(right, 0, 40, IW, 1, C_LINE); lv_obj_set_style_border_width(sep, 0, 0); lv_obj_set_style_radius(sep, 0, 0); no_click(sep);

    const int IY = RH - 28 - 56;                                      // input bar row
    c_view = lv_obj_create(right);
    lv_obj_set_pos(c_view, 0, 50); lv_obj_set_size(c_view, IW, IY - 50 - 10);
    lv_obj_set_style_bg_opa(c_view, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(c_view, 0, 0); lv_obj_set_style_pad_all(c_view, 0, 0);
    lv_obj_set_flex_flow(c_view, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(c_view, 10, 0);
    lv_obj_set_scroll_dir(c_view, LV_DIR_VER);

    c_input = field(right, 0, IY, IW - 152, "Message", HX_TEXT_MAX);
    lv_obj_set_height(c_input, 56); lv_obj_set_style_pad_right(c_input, 96, 0);
    lv_obj_add_event_cb(c_input, send_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(c_input, input_cb, LV_EVENT_VALUE_CHANGED, NULL);
    c_count = text(right, &hx_mono12, C_MUTE, 0, 0, "0 / 0");
    lv_obj_align(c_count, LV_ALIGN_TOP_LEFT, IW - 152 - 88, IY + 20);
    no_click(c_count);
    c_send = button(right, IW - 140, IY, 140, 56, "SEND " LV_SYMBOL_RIGHT, send_cb, NULL, true);   // label inherits: muted when disabled
    lv_obj_set_style_text_font(lv_obj_get_child(c_send, 0), &hx_ox18, 0);
    set_placeholder();
}
void chat_tick(const ui_ctx_t *c) {
    static uint32_t v_scan = (uint32_t)-1, v_msgs = (uint32_t)-1, v_heard = (uint32_t)-1;
    static bool heard_dirty;
    uint32_t hv = hx_heard_version();
    if (c->msgs_v != v_scan) { v_scan = c->msgs_v; v_heard = hv; snap(); unread_scan(); badges_update(); verify_scan(); }   // snap has the counts too
    else if (hv != v_heard) { v_heard = hv; if (heard_patch()) heard_dirty = true; }
    { static uint32_t vv; static uint8_t vp; uint32_t v = reach_verify_version(); uint8_t p = (uint8_t)(prefs()->verify ? prefs()->verify_n : 0); if (v != vv || p != vp) { if (p != vp) verify_scan(); vv = v; vp = p; heard_dirty = true; } }
    if (s_page != P_CHAT) return;
    if (c->second || c->page_new) {                                  // name length feeds the channel byte limit
        size_t nl = strnlen(c->st.name, HX_NAME_MAX);
        if (nl != s_name_len) { s_name_len = nl; counter_update(); }
    }
    if (s_pressing && (uint32_t)c->now_ms - s_press_ms > 5000) s_pressing = false;   // never stay stuck
    {                                                                // SEND greys out with the wait while the limit runs
        uint32_t w = hx_chat_wait_ms(); char b[24];
        if (w) snprintf(b, sizeof b, "WAIT %lu s", (unsigned long)((w + 999) / 1000));
        set_text_if(lv_obj_get_child(c_send, 0), w ? b : "SEND " LV_SYMBOL_RIGHT);
        if ((w != 0) != lv_obj_has_state(c_send, LV_STATE_DISABLED)) { if (w) lv_obj_add_state(c_send, LV_STATE_DISABLED); else lv_obj_remove_state(c_send, LV_STATE_DISABLED); }
    }
    // rebuild at most once a second (heard-by updates can arrive in bursts), at once when the page opens, and only
    // the parts whose data changed: the open conversation (its messages' ids, states, heard-by) and the list (newest id)
    static uint64_t t_last; static uint32_t sig_view, sig_list;
    if ((c->page_new || ((c->msgs_v != v_msgs || heard_dirty) && c->now_ms - t_last >= 1000)) && !s_pressing) {
        v_msgs = c->msgs_v; heard_dirty = false; t_last = c->now_ms;
        uint32_t sv = 2166136261u;
        for (int i = 0; i < s_n; i++) if (msg_in_conv(&s_buf[i])) {
            const hx_msg_t *m = &s_buf[i];
            uint32_t w[4] = { m->id, (uint32_t)m->state | (uint32_t)m->heard << 8 | (uint32_t)m->heard_n << 16 | (uint32_t)m->resent << 24, (uint32_t)c->st.clock_set | (uint32_t)prefs()->h12 << 1, (uint32_t)verified(m) };
            for (int k = 0; k < 4; k++) sv = (sv ^ w[k]) * 16777619u;
        }
        uint32_t sl = s_n ? s_buf[s_n - 1].id : 0;
        if (c->page_new || sv != sig_view) { sig_view = sv; chat_render(); }
        if (c->page_new || sl != sig_list) { sig_list = sl; chat_list_render(); }
    }
}
