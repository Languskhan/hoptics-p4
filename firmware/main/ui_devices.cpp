// Devices pop-up: what the console found on its I2C port, with live values and an on/off switch per add-on.
#include "ui_int.h"
#include "devices.h"
#include "devices_calc.h"

static lv_obj_t *d_ov, *d_list, *d_empty, *d_cmp, *d_cmp_sw;
static uint32_t d_cmp_ms;                              // when the switch was flipped (the mesh task applies it a moment later)
static uint32_t d_seen = (uint32_t)-1;
typedef struct { lv_obj_t *row, *name, *val, *sw; uint8_t addr; } drow_t;
static drow_t d_row[DEV_MAX]; static int d_rows;

static void sw_cb(lv_event_t *e) {
    drow_t *r = (drow_t *)lv_event_get_user_data(e);
    bool on = lv_obj_has_state(r->sw, LV_STATE_CHECKED);
    devices_set_on(r->addr, on);
    toast(on ? "Turned on" : "Turned off: it won't be read");
}
static void fill(void) {
    dev_info_t d[DEV_MAX]; int n = devices_get(d, DEV_MAX);
    if (n != d_rows) {                                     // rebuild only when the list itself changed
        lv_obj_clean(d_list); d_rows = 0;
        for (int i = 0; i < n; i++) {
            drow_t *r = &d_row[d_rows++]; r->addr = d[i].addr;
            r->row = lv_obj_create(d_list); lv_obj_remove_style_all(r->row);
            lv_obj_set_size(r->row, 940, 64); lv_obj_remove_flag(r->row, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_style_border_side(r->row, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_width(r->row, 1, 0);
            lv_obj_set_style_border_color(r->row, C_LINE, 0);
            r->name = text(r->row, &hx_f18, C_TEXT, 12, 8, ""); one_line(r->name, 560);
            r->val = text(r->row, &hx_f14, C_DIM, 12, 36, ""); one_line(r->val, 760);
            r->sw = lv_switch_create(r->row); lv_obj_set_pos(r->sw, 860, 14); lv_obj_set_size(r->sw, 64, 34); lv_obj_set_ext_click_area(r->sw, 6);
            lv_obj_add_event_cb(r->sw, sw_cb, LV_EVENT_VALUE_CHANGED, r);
        }
    }
    for (int i = 0; i < n && i < d_rows; i++) {
        drow_t *r = &d_row[i]; r->addr = d[i].addr;
        char b[64]; snprintf(b, sizeof b, "%s  \xC2\xB7  0x%02X", d[i].name, d[i].addr); set_text_if(r->name, b);
        set_text_if(r->val, d[i].value);
        text_color_if(r->val, d[i].kind == DK_BUILTIN ? C_MUTE : d[i].ok ? C_GOOD : C_WARN);
        show_if(r->sw, d[i].kind != DK_BUILTIN && d[i].kind != DK_CLOCK);   // the clock always runs
        if (d[i].on != lv_obj_has_state(r->sw, LV_STATE_CHECKED)) { if (d[i].on) lv_obj_add_state(r->sw, LV_STATE_CHECKED); else lv_obj_remove_state(r->sw, LV_STATE_CHECKED); }
    }
    show_if(d_empty, n == 0);
}
void devices_tick(void) {
    if (!d_ov || lv_obj_has_flag(d_ov, LV_OBJ_FLAG_HIDDEN)) return;
    hx_cmp_status_t cs; hx_companion_status(&cs);
    char b[96];
    if (!cs.on) snprintf(b, sizeof b, "Off");
    else snprintf(b, sizeof b, "%s\n%lu in \xC2\xB7 %lu out", cs.app ? "App connected" : "Waiting for an app", (unsigned long)cs.rx, (unsigned long)cs.tx);
    set_text_if(d_cmp, b); text_color_if(d_cmp, cs.on ? (cs.app ? C_GOOD : C_WARN) : C_MUTE);
    if (cs.on != lv_obj_has_state(d_cmp_sw, LV_STATE_CHECKED) && lv_tick_elaps(d_cmp_ms) > 3000) {
        if (cs.on) lv_obj_add_state(d_cmp_sw, LV_STATE_CHECKED); else lv_obj_remove_state(d_cmp_sw, LV_STATE_CHECKED);
    }
    uint32_t v = devices_version(); if (v == d_seen) return;
    d_seen = v; fill();
}
void devices_open(void) {
    d_seen = (uint32_t)-1;
    lv_obj_remove_flag(d_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(d_ov, -1);
    devices_tick();
}
void devices_build(lv_obj_t *scr) {
    d_ov = lv_obj_create(scr);
    lv_obj_set_size(d_ov, 1024, 600); lv_obj_set_pos(d_ov, 0, 0);
    lv_obj_set_style_bg_color(d_ov, C_BG, 0); lv_obj_set_style_border_width(d_ov, 0, 0); lv_obj_set_style_radius(d_ov, 0, 0);
    lv_obj_remove_flag(d_ov, LV_OBJ_FLAG_SCROLLABLE);
    text(d_ov, &hx_ox24, C_ACC, 20, 14, "Devices");
    text(d_ov, &hx_f14, C_DIM, 20, 50, "Sensors plug into the I2C OUT port (3.3 V). The console finds them at start, or tap Rescan.");
    button(d_ov, 712, 14, 140, 48, LV_SYMBOL_REFRESH " Rescan", [](lv_event_t *) { devices_rescan(); toast("Looking for devices..."); }, NULL, false);
    button(d_ov, 862, 14, 140, 48, "Close", [](lv_event_t *) { lv_obj_add_flag(d_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);
    d_list = lv_obj_create(d_ov);
    lv_obj_set_pos(d_list, 0, 72); lv_obj_set_size(d_list, 984, 364);   // the companion card sits under it
    lv_obj_set_style_bg_color(d_list, C_CARD, 0); lv_obj_set_style_border_color(d_list, C_LINE, 0); lv_obj_set_style_radius(d_list, RAD, 0);
    lv_obj_set_style_pad_all(d_list, 8, 0); lv_obj_set_flex_flow(d_list, LV_FLEX_FLOW_COLUMN);
    d_empty = text(d_ov, &hx_f16, C_DIM, 20, 80, "Nothing found on the I2C port yet.");
    // companion port: the MeshCore app / meshcore-cli / a Flipper or Cardputer uses this console as its radio
    lv_obj_t *cp = box(d_ov, 0, 452, 984, 96, C_CARD);
    hud_label(cp, 0, 0, "COMPANION PORT \xC2\xB7 UART 5V IN");
    lv_obj_t *ch = text(cp, &hx_f14, C_DIM, 0, 22, "MeshCore companion protocol, 115200 baud (TX GPIO34, RX GPIO33, 5 V levels).\n"
                                              "Same send limits as the screen. Keys are never shared over it.");
    lv_obj_set_width(ch, 700);
    d_cmp = text(cp, &hx_f14, C_TEXT, 720, 4, ""); lv_obj_set_width(d_cmp, 150);
    d_cmp_sw = lv_switch_create(cp); lv_obj_set_pos(d_cmp_sw, 880, 16); lv_obj_set_size(d_cmp_sw, 64, 34); lv_obj_set_ext_click_area(d_cmp_sw, 6);
    lv_obj_add_event_cb(d_cmp_sw, [](lv_event_t *) {
        bool on = lv_obj_has_state(d_cmp_sw, LV_STATE_CHECKED);
        hx_companion_enable(on); d_cmp_ms = lv_tick_get();
        toast(on ? "Companion port on: plug a MeshCore client into UART 5V IN" : "Companion port off");
    }, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_flag(d_ov, LV_OBJ_FLAG_HIDDEN);
}
