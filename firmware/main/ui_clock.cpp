// Clock pop-up (Settings > Screen and sound > Clock, and first start): pick the time zone. LVGL task only.
#include <time.h>
#include "ui_int.h"
#include "tz.h"

static lv_obj_t *k_ov, *k_now, *k_list, *k_btn[HX_TZ_N];

static void marks(void) {
    for (int i = 0; i < HX_TZ_N; i++) {
        bool on = i == tz_current();
        lv_obj_set_style_border_color(k_btn[i], on ? C_ACC : C_LINE, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(k_btn[i], 0), on ? C_ACC : C_TEXT, 0);
    }
}
static void now_text(void) {
    hx_status_t st; hx_get_status(&st);
    char b[96], t[40] = "";
    if (st.clock_set) { time_t u = (time_t)st.clock; struct tm tm; localtime_r(&u, &tm); prefs_time(t, sizeof t, "%H:%M, %a %d %b %Y", &tm); }
    snprintf(b, sizeof b, "%s: %s", HX_TZ[tz_current()].name, t[0] ? t : "waiting for GPS or Wi-Fi to set the clock");
    set_text_if(k_now, b);
}
static void pick_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i == tz_current()) return;
    bool ok = tz_set(i);
    marks(); now_text();
    if (!ok) toast("Time zone changed, but it could not be saved");   // (the line at the top shows the new time)
}
static void close_cb(lv_event_t *e) {
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;   // taps on the card itself don't close
    lv_obj_add_flag(k_ov, LV_OBJ_FLAG_HIDDEN);
}
static void build(void) {
    k_ov = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(k_ov, 0, 0); lv_obj_set_size(k_ov, 1024, 600);
    lv_obj_set_style_bg_color(k_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(k_ov, LV_OPA_70, 0);
    lv_obj_set_style_border_width(k_ov, 0, 0); lv_obj_set_style_radius(k_ov, 0, 0); lv_obj_set_style_pad_all(k_ov, 0, 0);
    lv_obj_remove_flag(k_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(k_ov, close_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *c = box(k_ov, 0, 0, 840, 520, C_CARD);
    lv_obj_center(c); lv_obj_set_style_radius(c, 10, 0); lv_obj_set_style_pad_all(c, 20, 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, C_ACC, 0); lv_obj_set_style_border_opa(c, LV_OPA_50, 0);
    text(c, &hx_ox24, C_TEXT, 0, 0, "CLOCK");
    k_now = text(c, &hx_f18, C_ACC, 0, 36, "");
    text(c, &hx_f14, C_DIM, 0, 64, "Pick your time zone. Summer time changes by itself where it's used. GPS or Wi-Fi sets the time.");
    lv_obj_t *x = button(c, 0, 0, 48, 48, LV_SYMBOL_CLOSE, [](lv_event_t *) { lv_obj_add_flag(k_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, 8, -8);

    k_list = lv_obj_create(c);
    lv_obj_set_pos(k_list, 0, 92); lv_obj_set_size(k_list, 798, 384);
    lv_obj_set_style_bg_opa(k_list, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(k_list, 0, 0); lv_obj_set_style_pad_all(k_list, 0, 0);
    lv_obj_set_scroll_dir(k_list, LV_DIR_VER);
    for (int i = 0; i < HX_TZ_N; i++) {
        lv_obj_t *b = k_btn[i] = button(k_list, (i % 3) * 262, (i / 3) * 52, 252, 44, HX_TZ[i].name, pick_cb, (void *)(intptr_t)i, false);
        lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &hx_f16, 0);
    }
    lv_timer_create([](lv_timer_t *) { if (!lv_obj_has_flag(k_ov, LV_OBJ_FLAG_HIDDEN)) now_text(); }, 1000, NULL);
}
void clock_open(lv_event_t *) {
    if (!k_ov) build();
    marks(); now_text();
    lv_obj_remove_flag(k_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(k_ov, -1);
    lv_obj_scroll_to_view(k_btn[tz_current()], LV_ANIM_OFF);
}
