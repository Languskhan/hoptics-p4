#include "ui_int.h"

// ================= CONTACTS =================
static lv_obj_t *k_list, *k_count;
EXT_RAM_BSS_ATTR static hx_contact_t k_buf[HX_UI_CONTACTS]; static int k_n;
static void contact_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= k_n) return;
    if (k_buf[i].type != 1) { toast("Messages go to chat nodes. Repeater login comes in a later build."); return; }
    ui_open_dm(k_buf[i].pub, k_buf[i].name);
}
static void contacts_render(void);
static void mine_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= k_n) return;
    bool on = mine_toggle(k_buf[i].pub);
    toast(on ? "Added to your fleet" : "Removed from your fleet");
    contacts_render();
}
static void contacts_render(void) {
    hx_status_t st; hx_get_status(&st);
    k_n = hx_get_contacts(k_buf, HX_UI_CONTACTS);
    char hdr[112]; snprintf(hdr, sizeof hdr, "My fleet: %d marked  \xC2\xB7  %d contacts heard%s", s_mine_n, k_n, k_n > 120 ? "  \xC2\xB7  showing 120" : "");
    lv_label_set_text(k_count, hdr);
    int32_t keep_y = lv_obj_get_scroll_y(k_list);                     // a refresh must not throw the reader back to the top
    lv_obj_clean(k_list);
    int shown = 0;
    for (int pass = 0; pass < 2; pass++)                            // your own devices first
    for (int i = 0; i < k_n && shown < 120; i++) {                  // keep the widget count sane
        const hx_contact_t *c = &k_buf[i];
        bool mine = mine_find(c->pub) >= 0;
        if ((pass == 0) != mine) continue;
        shown++;
        lv_obj_t *b = lv_button_create(k_list);
        lv_obj_set_size(b, LV_PCT(100), 56);
        lv_obj_set_style_bg_color(b, C_CARD, 0); lv_obj_set_style_shadow_width(b, 0, 0);
        int mi = mine_find(c->pub);
        bool relayed = mi >= 0 && s_mine_relay[mi] > c->last_heard;
        uint32_t heard = relayed ? s_mine_relay[mi] : c->last_heard;
        char a[16]; ago(a, sizeof a, st.clock, heard);
        char dist[24] = "";
        if (st.gps_fix && (c->lat || c->lon)) snprintf(dist, sizeof dist, "  %.1f mi", miles(st.lat, st.lon, c->lat / 1e6, c->lon / 1e6));
        char route[24];
        if (c->path_len == 0xFF) snprintf(route, sizeof route, "flood");
        else snprintf(route, sizeof route, "%u hop%s", c->path_len & 63, (c->path_len & 63) == 1 ? "" : "s");
        char line[128];
        snprintf(line, sizeof line, "%s", c->name[0] ? c->name : "(no name)");
        lv_obj_t *l = text(b, &hx_f18, C_TEXT, 4, 2, line);
        snprintf(line, sizeof line, "%s  -  %02X%02X  -  %s  -  %s %s ago%s", type_name(c->type), c->pub[0], c->pub[1], route, relayed ? "relayed" : "heard", a, dist);
        text(b, &hx_f14, C_DIM, 4, 26, line);
        (void)l;
        if (mine) lv_obj_set_style_border_color(b, C_ACC, 0), lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_t *mb = lv_button_create(b);
        lv_obj_set_size(mb, 120, 44); lv_obj_align(mb, LV_ALIGN_RIGHT_MID, 0, 0); lv_obj_set_style_shadow_width(mb, 0, 0);
        lv_obj_set_style_bg_color(mb, mine ? C_LINE : C_BG, 0); lv_obj_set_style_radius(mb, 8, 0);
        lv_obj_t *ml = lv_label_create(mb); lv_label_set_text(ml, mine ? LV_SYMBOL_OK " Mine" : "Add"); lv_obj_center(ml);
        lv_obj_set_style_text_font(ml, &hx_f16, 0); lv_obj_set_style_text_color(ml, mine ? C_ACC : C_DIM, 0);
        lv_obj_add_event_cb(mb, mine_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, contact_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    lv_obj_update_layout(k_list);
    lv_obj_scroll_to_y(k_list, keep_y, LV_ANIM_OFF);
}
void build_contacts(lv_obj_t *pg) {
    k_count = text(pg, &hx_f20, C_ACC, 16, 12, "");
    k_list = lv_obj_create(pg);
    lv_obj_set_pos(k_list, 12, 48); lv_obj_set_size(k_list, CONTENT_W - 24, CONTENT_H - 60);
    lv_obj_set_style_bg_opa(k_list, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(k_list, 0, 0); lv_obj_set_style_pad_all(k_list, 0, 0);
    lv_obj_set_flex_flow(k_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(k_list, 6, 0);
}
void contacts_tick(const ui_ctx_t *c) {
    static uint32_t v = (uint32_t)-1; static uint64_t t = 0;
    if (s_page != P_CONTACTS) return;
    if (c->page_new || c->contacts_v != v || c->now_ms - t >= 30000) { v = c->contacts_v; t = c->now_ms; contacts_render(); }   // Fleet ages tick every 30 s
}
