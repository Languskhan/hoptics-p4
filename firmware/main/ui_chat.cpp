#include "ui_int.h"
#include "hw.h"

// ================= CHAT =================
// conversation key: chan >= 0, or chan == -1 with peer prefix
static void chat_open_chan(int idx);
static void mark_conv_read(void);
static int c_chan = 0; static uint8_t c_peer[6]; static char c_title[48] = "Public";
static lv_obj_t *c_list, *c_view, *c_input, *c_head;

static bool msg_in_conv(const hx_msg_t *m) {
    if (c_chan >= 0) return m->kind == HX_MSG_CHAN && m->chan == c_chan;
    return m->kind == HX_MSG_DM && !memcmp(m->peer, c_peer, 6);
}
static void chat_render(void) {
    EXT_RAM_BSS_ATTR static hx_msg_t buf[HX_MSG_HIST];
    int n = hx_get_messages(buf, HX_MSG_HIST, 0);
    // keep the reader's place: only jump to the newest message if they were already at the bottom
    bool at_bottom = lv_obj_get_scroll_bottom(c_view) < 24;
    int32_t keep_y = lv_obj_get_scroll_y(c_view);
    hx_status_t cst; hx_get_status(&cst);
    lv_obj_clean(c_view);
    int shown = 0;
    for (int i = n - 1; i >= 0 && shown < 60; i--) if (msg_in_conv(&buf[i])) shown++;   // count the last 60
    int skip = 0; for (int i = 0; i < n; i++) if (msg_in_conv(&buf[i])) skip++;
    skip -= shown;
    for (int i = 0; i < n; i++) {
        const hx_msg_t *m = &buf[i];
        if (!msg_in_conv(m)) continue;
        if (skip-- > 0) continue;
        lv_obj_t *b = lv_obj_create(c_view);
        lv_obj_set_width(b, LV_PCT(78)); lv_obj_set_height(b, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(b, m->outgoing ? C_MINE : C_CARD, 0); lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_border_width(b, 0, 0); lv_obj_set_style_pad_all(b, 10, 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        if (m->outgoing) lv_obj_set_align(b, LV_ALIGN_TOP_RIGHT);
        char meta[96];
        const char *st = m->outgoing ? (m->state == HX_ST_ACKED ? "  " LV_SYMBOL_OK " delivered" : m->state == HX_ST_FAILED ? "  failed" : "  sent") : "";
        char hm[8] = "";                                                  // time sent/received, once the clock is set
        if (cst.clock_set && m->t > 1700000000u) { time_t tt = m->t; struct tm tm; localtime_r(&tt, &tm); strftime(hm, sizeof hm, "%H:%M", &tm); }
        if (m->outgoing) snprintf(meta, sizeof meta, "%s%sYou%s", hm, hm[0] ? "  " : "", st);
        else snprintf(meta, sizeof meta, "%s%s%s  -  %u hop%s  SNR %.1f", hm, hm[0] ? "  " : "", m->from[0] ? m->from : "?", m->hops, m->hops == 1 ? "" : "s", m->snr);
        lv_obj_t *l1 = text(b, &hx_f14, m->outgoing ? C_ACC : C_DIM, 0, 0, meta);
        lv_obj_t *l2 = lv_label_create(b);
        lv_label_set_text(l2, m->text); lv_obj_set_width(l2, LV_PCT(100)); lv_label_set_long_mode(l2, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(l2, &hx_f18, 0); lv_obj_set_style_text_color(l2, C_TEXT, 0);
        lv_obj_align_to(l2, l1, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 4);
    }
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
    EXT_RAM_BSS_ATTR static hx_msg_t all[HX_MSG_HIST];
    int n = hx_get_messages(all, HX_MSG_HIST, 0);
    for (int i = 0; i < n; i++) {
        const hx_msg_t *m = &all[i];
        if (m->kind == HX_MSG_CHAN) {
            if (!m->outgoing && m->chan >= 0 && m->chan < HX_UI_CHANNELS && m->id > s_chan_last[m->chan]) s_chan_last[m->chan] = m->id;
            continue;
        }
        int k = 0; while (k < s_dm_n && memcmp(s_dm[k].pub, m->peer, 6)) k++;
        if (k == s_dm_n) {
            if (s_dm_n < DM_PEERS) s_dm_n++;
            else { k = 0; for (int j = 1; j < DM_PEERS; j++) if (s_dm[j].recent < s_dm[k].recent) k = j; }   // replace the oldest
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
static void chat_list_render(void) {
    char names[HX_UI_CHANNELS][HX_NAME_MAX];
    int n = hx_get_channels(names, HX_UI_CHANNELS);
    lv_obj_clean(c_list);
    for (int i = 0; i < n; i++) {
        lv_obj_t *b = lv_button_create(c_list);
        lv_obj_set_size(b, LV_PCT(100), 52);
        lv_obj_set_style_bg_color(b, (c_chan == i) ? C_LINE : C_CARD, 0); lv_obj_set_style_shadow_width(b, 0, 0);
        bool un = i < HX_UI_CHANNELS && s_chan_last[i] > s_chan_read[i];
        char t[HX_NAME_MAX + 8]; snprintf(t, sizeof t, "%.*s%s", HX_NAME_MAX - 1, names[i], un ? "  \xE2\x80\xA2" : "");   // dot = unread
        lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_set_width(l, 180);
        lv_obj_set_style_text_font(l, &hx_f18, 0); lv_obj_set_style_text_color(l, un ? C_ACC : C_TEXT, 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 4, 0);
        lv_obj_add_event_cb(b, conv_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    if (s_dm_n) {                                                     // recent direct-message conversations, newest first
        lv_obj_t *h = lv_label_create(c_list); lv_label_set_text(h, "DIRECT");
        lv_obj_set_style_text_font(h, &hx_f14, 0); lv_obj_set_style_text_color(h, C_DIM, 0);
        int ord[DM_PEERS]; for (int i = 0; i < s_dm_n; i++) ord[i] = i;
        for (int i = 1; i < s_dm_n; i++) { int v = ord[i], j = i; while (j > 0 && s_dm[ord[j - 1]].recent < s_dm[v].recent) { ord[j] = ord[j - 1]; j--; } ord[j] = v; }
        for (int q = 0; q < s_dm_n; q++) {
            int k = ord[q]; const dmpeer_t *d = &s_dm[k];
            bool cur = c_chan < 0 && !memcmp(d->pub, c_peer, 6), un = d->last_in > d->read;
            lv_obj_t *b = lv_button_create(c_list);
            lv_obj_set_size(b, LV_PCT(100), 52);
            lv_obj_set_style_bg_color(b, cur ? C_LINE : C_CARD, 0); lv_obj_set_style_shadow_width(b, 0, 0);
            char t[HX_NAME_MAX + 16];
            if (d->name[0]) snprintf(t, sizeof t, LV_SYMBOL_ENVELOPE " %s%s", d->name, un ? "  \xE2\x80\xA2" : "");
            else snprintf(t, sizeof t, LV_SYMBOL_ENVELOPE " %02X%02X%s", d->pub[0], d->pub[1], un ? "  \xE2\x80\xA2" : "");
            lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_set_width(l, 180);
            lv_obj_set_style_text_font(l, &hx_f16, 0); lv_obj_set_style_text_color(l, un ? C_ACC : C_TEXT, 0);
            lv_obj_align(l, LV_ALIGN_LEFT_MID, 4, 0);
            lv_obj_add_event_cb(b, dm_cb, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        }
    }
}
static void chat_open_chan(int idx) {
    char names[HX_UI_CHANNELS][HX_NAME_MAX];
    int n = hx_get_channels(names, HX_UI_CHANNELS);
    if (idx < 0 || idx >= n) return;
    c_chan = idx; snprintf(c_title, sizeof c_title, "%s", names[idx]);
    lv_label_set_text(c_head, c_title);
    chat_list_render(); chat_render();
}
void ui_open_dm(const uint8_t pub6[6], const char *name) {
    c_chan = -1; memcpy(c_peer, pub6, 6);
    snprintf(c_title, sizeof c_title, LV_SYMBOL_ENVELOPE " %s", name);
    lv_label_set_text(c_head, c_title);
    chat_list_render(); chat_render(); show_page(P_CHAT);
}
static void send_cb(lv_event_t *e) {
    const char *t = lv_textarea_get_text(c_input);
    if (!t || !t[0]) return;
    hx_status_t st; hx_get_status(&st);
    if (!st.named) { toast("Name this node first (Settings)"); return; }
    // MeshCore sends at most 160 bytes, and a channel post also carries "YourName: ". Refuse instead of letting
    // the radio cut the message (possibly mid-letter) while the screen shows it whole.
    size_t lim = 160, len = strlen(t);
    if (c_chan >= 0) { size_t pre = strnlen(st.name, HX_NAME_MAX) + 2; lim = pre < lim ? lim - pre : 0; }
    if (len > lim) {
        char m[72]; snprintf(m, sizeof m, "Too long for one mesh message (%u of %u; emoji count as 4)", (unsigned)len, (unsigned)lim);
        toast(m); return;
    }
    if (c_chan >= 0) hx_cmd_send_chan(c_chan, t); else hx_cmd_send_dm(c_peer, t);
    lv_textarea_set_text(c_input, "");
}
void build_chat(lv_obj_t *pg) {
    c_list = lv_obj_create(pg);
    lv_obj_set_pos(c_list, 12, 12); lv_obj_set_size(c_list, 220, CONTENT_H - 24);
    lv_obj_set_style_bg_color(c_list, C_CARD, 0); lv_obj_set_style_border_color(c_list, C_LINE, 0); lv_obj_set_style_radius(c_list, 12, 0);
    lv_obj_set_flex_flow(c_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(c_list, 6, 0); lv_obj_set_style_pad_all(c_list, 8, 0);

    lv_obj_t *right = box(pg, 244, 12, CONTENT_W - 256, CONTENT_H - 24, C_CARD);
    c_head = text(right, &hx_f20, C_ACC, 0, 0, c_title);
    c_view = lv_obj_create(right);
    lv_obj_set_pos(c_view, 0, 34); lv_obj_set_size(c_view, LV_PCT(100), CONTENT_H - 24 - 24 - 34 - 64);
    lv_obj_set_style_bg_opa(c_view, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(c_view, 0, 0); lv_obj_set_style_pad_all(c_view, 0, 0);
    lv_obj_set_flex_flow(c_view, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(c_view, 8, 0);
    lv_obj_set_scroll_dir(c_view, LV_DIR_VER);
    c_input = field(right, 0, CONTENT_H - 24 - 24 - 52, CONTENT_W - 256 - 24 - 132, "Message", 150);
    lv_obj_add_event_cb(c_input, send_cb, LV_EVENT_READY, NULL);
    button(right, CONTENT_W - 256 - 24 - 120, CONTENT_H - 24 - 24 - 52, 120, 48, LV_SYMBOL_RIGHT " Send", send_cb, NULL, true);
}
void chat_tick(const ui_ctx_t *c) {
    static uint32_t v_scan = (uint32_t)-1, v_msgs = (uint32_t)-1;
    if (c->msgs_v != v_scan) { v_scan = c->msgs_v; unread_scan(); badges_update(); }
    if (s_page == P_CHAT && (c->msgs_v != v_msgs || c->page_new)) { v_msgs = c->msgs_v; chat_render(); chat_list_render(); }
}
