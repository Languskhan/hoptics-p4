// Updates pop-up (Settings > About > Updates): checks GitHub releases and downloads only on a tap; installing
// still needs the usual Install tap.
#include <string.h>
#include <stdio.h>
#include "esp_app_desc.h"
#include "upd.h"
#include "web.h"
#include "fonts.h"
#include "ui_int.h"

// ---------------- Updates ----------------
static lv_obj_t *u_ov, *u_cur, *u_new, *u_msg, *u_check, *u_dl;
static void upd_fill(void) {
    if (!u_ov || lv_obj_has_flag(u_ov, LV_OBJ_FLAG_HIDDEN)) return;
    { web_ota_t o; web_get_ota(&o);                          // the Install prompt sits under this pop-up: make way for it
      if (o.state == OTA_CONFIRM) { lv_obj_add_flag(u_ov, LV_OBJ_FLAG_HIDDEN); return; } }
    upd_status_t s; upd_get(&s);
    char b[160];
    if (s.state == UPD_FOUND || s.state == UPD_DOWNLOADING || s.state == UPD_READY || (s.state == UPD_ERROR && s.latest[0])) {
        snprintf(b, sizeof b, "Newest release: %s%s, %s, %.1f MB", s.latest, s.pre ? " (pre-release)" : "", s.date, s.size / 1048576.0);
        set_text_if(u_new, b);
    } else set_text_if(u_new, "Tap Check to look for a newer version on GitHub.");
    set_text_if(u_msg, s.msg);
    text_color_if(u_msg, s.state == UPD_ERROR ? C_BAD : s.state == UPD_READY ? C_GOOD : C_DIM);
    bool can_dl = (s.state == UPD_FOUND || (s.state == UPD_ERROR && s.latest[0])) && s.latest[0];
    show_if(u_dl, can_dl);
    if (can_dl) set_text_if(lv_obj_get_child(u_dl, 0), s.newer ? LV_SYMBOL_DOWNLOAD " Download" : LV_SYMBOL_DOWNLOAD " Download again");
    if (s.state == UPD_DOWNLOADING) {
        web_ota_t o; web_get_ota(&o);
        snprintf(b, sizeof b, "Downloading and checking... %d%%", o.pct); set_text_if(u_msg, b);
    }
}
void updates_open(void) {
    if (!u_ov) return;
    lv_obj_remove_flag(u_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(u_ov, -1);
    upd_fill();
}
void updates_tick(void) { upd_fill(); }
void updates_build(lv_obj_t *scr) {
    u_ov = lv_obj_create(scr);
    lv_obj_set_size(u_ov, 1024, 600); lv_obj_set_pos(u_ov, 0, 0);
    lv_obj_set_style_bg_color(u_ov, C_BG, 0); lv_obj_set_style_border_width(u_ov, 0, 0); lv_obj_set_style_radius(u_ov, 0, 0);
    lv_obj_set_style_pad_all(u_ov, 0, 0); lv_obj_remove_flag(u_ov, LV_OBJ_FLAG_SCROLLABLE);
    text(u_ov, &hx_ox24, C_ACC, 20, 14, "Firmware updates");
    button(u_ov, 862, 14, 140, 48, "Close", [](lv_event_t *) { lv_obj_add_flag(u_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);
    lv_obj_t *c = box(u_ov, 20, 76, 984, 300, C_CARD);
    char b[80]; snprintf(b, sizeof b, "This console: %s", esp_app_get_description()->version);
    u_cur = text(c, &hx_f20, C_TEXT, 0, 0, b);
    u_new = text(c, &hx_f18, C_ACC, 0, 40, "");
    u_msg = text(c, &hx_f16, C_DIM, 0, 76, ""); lv_obj_set_width(u_msg, 950); lv_label_set_long_mode(u_msg, LV_LABEL_LONG_MODE_WRAP);
    u_check = button(c, 0, 130, 200, 52, LV_SYMBOL_REFRESH " Check", [](lv_event_t *) { if (!upd_check()) toast("Can't check right now"); upd_fill(); }, NULL, false);
    u_dl = button(c, 212, 130, 260, 52, LV_SYMBOL_DOWNLOAD " Download", [](lv_event_t *) { if (!upd_download()) toast("Can't download right now"); upd_fill(); }, NULL, true);
    lv_obj_add_flag(u_dl, LV_OBJ_FLAG_HIDDEN);
    text(c, &hx_f14, C_MUTE, 0, 200, "Releases come from github.com/Languskhan/hoptics-p4 over HTTPS. The download must match the checksum published\n"
                                        "with the release and pass the same checks as a dashboard upload. Nothing installs until you tap Install.\n"
                                        "If the new version fails to start, the console goes back to this one by itself.");
    lv_obj_add_flag(u_ov, LV_OBJ_FLAG_HIDDEN);
}
