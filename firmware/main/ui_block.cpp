// Blocked senders pop-up (Settings > Screen and sound > Blocked): who is blocked, each with Unblock. People are
// blocked from a message's long-press menu (ui_chat.cpp). The list itself lives in node.cpp (block_fmt.h). LVGL task only.
#include "ui_int.h"

static lv_obj_t *b_ov, *b_list, *b_count;

static void fill(void);
static void unblock_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    hx_block_list_t l; hx_block_get(&l);
    if (i < 0 || i >= l.n) { fill(); return; }
    char t[HX_BLOCK_NAME + 24]; snprintf(t, sizeof t, "Unblocked %s", l.e[i].name[0] ? l.e[i].name : "a contact");
    toast(hx_unblock(i) ? t : "Couldn't unblock, try again");
    fill();
}
static void fill(void) {
    static hx_block_list_t l;                            // static: 1.3 KB, LVGL task only
    hx_block_get(&l);
    lv_obj_clean(b_list);
    char c[48]; snprintf(c, sizeof c, "%d of %d", l.n, HX_BLOCK_MAX);
    set_text_if(b_count, c);
    if (!l.n) { text(b_list, &hx_f16, C_MUTE, 0, 0, "Nobody is blocked. To block someone, long-press one of their messages."); return; }
    for (int i = 0; i < l.n; i++) {
        const hx_block_t *e = &l.e[i];
        lv_obj_t *row = box(b_list, 0, i * 56, 780, 48, C_CARD);
        lv_obj_set_style_pad_all(row, 0, 0); lv_obj_set_style_border_width(row, 1, 0); lv_obj_set_style_border_color(row, C_LINE, 0);
        lv_obj_t *n = text(row, &hx_f18, C_TEXT, 12, 4, e->name[0] ? e->name : "(a contact with no name)");
        lv_label_set_long_mode(n, LV_LABEL_LONG_MODE_DOTS); lv_obj_set_width(n, 520);
        char k[72] = "channel posts with this name";
        if (e->has_key) snprintf(k, sizeof k, "direct messages from %02X%02X%02X..., and its channel name", e->key[0], e->key[1], e->key[2]);
        text(row, &hx_mono12, C_MUTE, 12, 28, k);
        lv_obj_t *b = button(row, 640, 2, 132, 44, "Unblock", unblock_cb, (void *)(intptr_t)i, false);
        lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &hx_f16, 0);
    }
}
static void close_cb(lv_event_t *e) {
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;   // taps on the card itself don't close
    lv_obj_add_flag(b_ov, LV_OBJ_FLAG_HIDDEN);
}
static void build(void) {
    b_ov = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(b_ov, 0, 0); lv_obj_set_size(b_ov, 1024, 600);
    lv_obj_set_style_bg_color(b_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(b_ov, LV_OPA_70, 0);
    lv_obj_set_style_border_width(b_ov, 0, 0); lv_obj_set_style_radius(b_ov, 0, 0); lv_obj_set_style_pad_all(b_ov, 0, 0);
    lv_obj_remove_flag(b_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(b_ov, close_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *c = box(b_ov, 0, 0, 840, 520, C_CARD);
    lv_obj_center(c); lv_obj_set_style_radius(c, 10, 0); lv_obj_set_style_pad_all(c, 20, 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, C_ACC, 0); lv_obj_set_style_border_opa(c, LV_OPA_50, 0);
    text(c, &hx_ox24, C_TEXT, 0, 0, "BLOCKED SENDERS");
    b_count = text(c, &hx_f18, C_ACC, 0, 36, "");
    lv_obj_t *h = text(c, &hx_f14, C_DIM, 0, 64, "Their messages are dropped on this console: no line, chime or notice. The Chasqui team channel "
                                                 "is never filtered, and the companion app still gets everything.");
    lv_obj_set_width(h, 740); lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *x = button(c, 0, 0, 48, 48, LV_SYMBOL_CLOSE, [](lv_event_t *) { lv_obj_add_flag(b_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, 8, -8);

    b_list = lv_obj_create(c);
    lv_obj_set_pos(b_list, 0, 112); lv_obj_set_size(b_list, 798, 364);
    lv_obj_set_style_bg_opa(b_list, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(b_list, 0, 0); lv_obj_set_style_pad_all(b_list, 0, 0);
    lv_obj_set_scroll_dir(b_list, LV_DIR_VER);
}
void block_open(lv_event_t *) {
    if (!b_ov) build();
    fill();
    lv_obj_remove_flag(b_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(b_ov, -1);
}
