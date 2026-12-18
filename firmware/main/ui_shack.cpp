// Shack page (pop-up): UTC and local clocks, your callsign and grid square, HF band conditions and solar numbers
// (N0NBH / hamqsl.com, fetched by the Area desk), Kp. Plus the Updates pop-up (Settings > About > Updates).
// Both only read data; the update download starts only on a tap, and installing needs the usual Install tap.
#include <string.h>
#include <stdio.h>
#include <time.h>
#include "nvs.h"
#include "esp_app_desc.h"
#include "node.h"
#include "area.h"
#include "upd.h"
#include "web.h"
#include "fonts.h"
#include "ui_int.h"

// ---------------- Shack ----------------
static lv_obj_t *k_ov, *k_utc, *k_utcd, *k_loc, *k_call, *k_grid, *k_sol, *k_cond[4][2], *k_note, *k_calltf;
static char s_call[12];
static void call_load(void) {
    nvs_handle_t h; size_t n = sizeof s_call; s_call[0] = 0;
    if (nvs_open("hxshack", NVS_READONLY, &h) == ESP_OK) { if (nvs_get_str(h, "call", s_call, &n) != ESP_OK) s_call[0] = 0; nvs_close(h); }
}
static void call_save_cb(lv_event_t *) {
    const char *t = lv_textarea_get_text(k_calltf); char c[12]; size_t k = 0;
    for (; t && *t && k + 1 < sizeof c; t++) {               // A-Z 0-9 and / only (a callsign, maybe with a portable suffix)
        char ch = *t; if (ch >= 'a' && ch <= 'z') ch -= 32;
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '/') c[k++] = ch;
    }
    c[k] = 0;
    nvs_handle_t h;
    if (nvs_open("hxshack", NVS_READWRITE, &h) == ESP_OK) { nvs_set_str(h, "call", c); nvs_commit(h); nvs_close(h); }
    snprintf(s_call, sizeof s_call, "%s", c); lv_textarea_set_text(k_calltf, c); kb_hide();
    toast(c[0] ? "Callsign saved" : "Callsign cleared");
}
static const char *CN[4] = {"?", "Poor", "Fair", "Good"};
static void shack_fill(void) {
    if (!k_ov || lv_obj_has_flag(k_ov, LV_OBJ_FLAG_HIDDEN)) return;
    hx_status_t st; hx_get_status(&st);
    char b[160];
    if (st.clock_set) {
        time_t t = st.clock; struct tm u, l; gmtime_r(&t, &u); localtime_r(&t, &l);
        strftime(b, sizeof b, "%H:%M:%S", &u); set_text_if(k_utc, b);
        strftime(b, sizeof b, "UTC  %a %d %b %Y", &u); set_text_if(k_utcd, b);
        strftime(b, sizeof b, "Local %H:%M  %a %d %b", &l); set_text_if(k_loc, b);
    } else { set_text_if(k_utc, "--:--:--"); set_text_if(k_utcd, "UTC  clock not set yet (GPS or Wi-Fi)"); set_text_if(k_loc, ""); }
    set_text_if(k_call, s_call[0] ? s_call : "No callsign");
    char g[7];
    double la, lo; bool live;
    if (area_my_pos(&la, &lo, &live) && ar_grid(la, lo, g)) { snprintf(b, sizeof b, live ? "Grid %s" : "Grid %s (last GPS fix)", g); set_text_if(k_grid, b); }
    else set_text_if(k_grid, "Grid: waiting for a first GPS fix");
    static ar_snap_t a; bool have = area_get(&a);
    if (have && a.hf_ok) {
        snprintf(b, sizeof b, "SFI %d   SSN %d   A %d   K %d   X-ray %s", a.sfi, a.ssn, a.a_idx, a.k_idx, a.xray[0] ? a.xray : "?");
        set_text_if(k_sol, b);
        for (int i = 0; i < 4; i++) for (int dn = 0; dn < 2; dn++) {
            uint8_t c = dn ? a.night[i] : a.day[i]; if (c > 3) c = 0;
            set_text_if(k_cond[i][dn], CN[c]);
            text_color_if(k_cond[i][dn], c == 3 ? C_GOOD : c == 2 ? C_WARN : c == 1 ? C_BAD : C_MUTE);
        }
        snprintf(b, sizeof b, "Geomagnetic field %s · noise %s · Kp %.1f · from N0NBH (hamqsl.com) via the Area desk",
                 a.geomag[0] ? a.geomag : "?", a.noise[0] ? a.noise : "?", a.kp_ok ? (double)a.kp : 0.0);
        set_text_if(k_note, b);
    } else {
        set_text_if(k_sol, "No band data yet");
        for (int i = 0; i < 4; i++) for (int dn = 0; dn < 2; dn++) { set_text_if(k_cond[i][dn], "-"); text_color_if(k_cond[i][dn], C_MUTE); }
        set_text_if(k_note, "Band conditions come with the Area desk (Alerts > Area desk): turn it on and connect Wi-Fi.");
    }
}
void shack_open(void) {
    if (!k_ov) return;
    call_load(); lv_textarea_set_text(k_calltf, s_call);
    lv_obj_remove_flag(k_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(k_ov, -1);
    shack_fill();
}
void shack_tick(void) { shack_fill(); }
void shack_build(lv_obj_t *scr) {
    k_ov = lv_obj_create(scr);
    lv_obj_set_size(k_ov, 1024, 600); lv_obj_set_pos(k_ov, 0, 0);
    lv_obj_set_style_bg_color(k_ov, C_BG, 0); lv_obj_set_style_border_width(k_ov, 0, 0); lv_obj_set_style_radius(k_ov, 0, 0);
    lv_obj_remove_flag(k_ov, LV_OBJ_FLAG_SCROLLABLE);
    text(k_ov, &hx_ox24, C_ACC, 20, 14, "Shack");
    button(k_ov, 862, 14, 140, 48, "Close", [](lv_event_t *) { kb_hide(); lv_obj_add_flag(k_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);
    // clocks
    lv_obj_t *c1 = box(k_ov, 20, 76, 480, 200, C_CARD);
    hud_label(c1, 0, 0, "TIME");
    k_utc = text(c1, &hx_f36, C_TEXT, 0, 26, "--:--:--");
    k_utcd = text(c1, &hx_f16, C_ACC, 0, 108, "");
    k_loc = text(c1, &hx_f16, C_DIM, 0, 136, "");
    // station
    lv_obj_t *c2 = box(k_ov, 520, 76, 484, 200, C_CARD);
    hud_label(c2, 0, 0, "STATION");
    k_call = text(c2, &hx_ox32, C_TEXT, 0, 24, "");
    k_grid = text(c2, &hx_f18, C_ACC, 0, 70, "");
    k_calltf = field(c2, 0, 112, 240, "Your callsign", 10);
    button(c2, 252, 112, 120, 48, "Save", call_save_cb, NULL, true);
    // HF conditions
    lv_obj_t *c3 = box(k_ov, 20, 292, 984, 288, C_CARD);
    hud_label(c3, 0, 0, "HF BAND CONDITIONS");
    k_sol = text(c3, &hx_f18, C_TEXT, 0, 28, "");
    static const char *BN[4] = {"80m - 40m", "30m - 20m", "17m - 15m", "12m - 10m"};
    text(c3, &hx_f14, C_MUTE, 200, 68, "DAY"); text(c3, &hx_f14, C_MUTE, 340, 68, "NIGHT");
    for (int i = 0; i < 4; i++) {
        text(c3, &hx_f18, C_TEXT, 0, 92 + i * 36, BN[i]);
        for (int dn = 0; dn < 2; dn++) k_cond[i][dn] = text(c3, &hx_f18, C_MUTE, 200 + dn * 140, 92 + i * 36, "-");
    }
    k_note = text(c3, &hx_f14, C_MUTE, 0, 244, ""); lv_obj_set_width(k_note, 950); lv_label_set_long_mode(k_note, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_add_flag(k_ov, LV_OBJ_FLAG_HIDDEN);
}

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
    lv_obj_remove_flag(u_ov, LV_OBJ_FLAG_SCROLLABLE);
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
