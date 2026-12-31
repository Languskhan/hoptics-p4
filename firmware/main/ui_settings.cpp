#include "esp_ota_ops.h"
#include "ui_int.h"
#include "esp_timer.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "nvs.h"
#include "hw.h"
#include "net.h"
#include "web.h"

static void build_wifi_card(lv_obj_t *pg);
static void build_wifi_picker(lv_obj_t *scr); static void build_ota_prompt(lv_obj_t *scr); static void build_setup(lv_obj_t *scr);
// ================= SETTINGS =================
static lv_obj_t *s_name_ta, *s_tag_ta, *s_about;
bool s_sound = true;
static void save_name_cb(lv_event_t *) {
    const char *t = lv_textarea_get_text(s_name_ta);
    if (!t || strlen(t) < 2) { toast("Use at least 2 characters"); return; }
    hx_cmd_set_name(t); kb_hide(); toast("Name saved. Tap Advert on the Radio page to announce it.");
}
static void add_tag_cb(lv_event_t *) {
    const char *t = lv_textarea_get_text(s_tag_ta);
    if (!t || t[0] != '#' || strlen(t) < 2) { toast("Hashtag channels start with #, like #test"); return; }
    // Check here so the message tells the truth (the add itself runs later on the mesh task)
    char low[HX_NAME_MAX]; size_t tl = strnlen(t, sizeof low - 1); memcpy(low, t, tl); low[tl] = 0;
    for (char *q = low; *q; q++) if (*q >= 'A' && *q <= 'Z') *q = *q - 'A' + 'a';
    char names[HX_UI_CHANNELS][HX_NAME_MAX]; int n = hx_get_channels(names, HX_UI_CHANNELS);
    for (int i = 0; i < n; i++) if (!strcmp(names[i], low)) { toast("You already have that channel"); return; }
    if (n >= HX_UI_CHANNELS) { toast("This screen shows up to 8 channels, and all 8 are in use."); return; }
    hx_cmd_add_hashtag(t); lv_textarea_set_text(s_tag_ta, ""); kb_hide();
    char m[64]; snprintf(m, sizeof m, "Channel %s added", low); toast(m);
}
// Brightness and chime survive a restart (saved when you let go of the slider, not on every step: flash wear)
static void pref_save_u8(const char *k, uint8_t v) { nvs_handle_t h; if (nvs_open("hxui", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, k, v); nvs_commit(h); nvs_close(h); } }
static uint8_t pref_get_u8(const char *k, uint8_t def) { nvs_handle_t h; uint8_t v = def; if (nvs_open("hxui", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, k, &v); nvs_close(h); } return v; }
extern "C" uint8_t ui_saved_brightness(void) { uint8_t b = pref_get_u8("bri", 80); return b < 5 ? 5 : b > 100 ? 100 : b; }
static void bright_cb(lv_event_t *e) {
    lv_obj_t *sl = (lv_obj_t *)lv_event_get_target(e); uint8_t v = (uint8_t)lv_slider_get_value(sl);
    bool done = lv_event_get_code(e) == LV_EVENT_RELEASED;
    power_user_brightness(v, done);                      // [D] sets the backlight and the awake level
    if (done) pref_save_u8("bri", v);
}
static void sound_cb(lv_event_t *e) {
    sound_set(lv_obj_has_state((lv_obj_t *)lv_event_get_target(e), LV_STATE_CHECKED)); if (s_sound) hw_beep(1200, 80);
}
void sound_set(bool on) { if (s_sound != on) { s_sound = on; pref_save_u8("snd", on ? 1 : 0); } }
static lv_obj_t *s_sound_sw;
void settings_sound_sync(void) {                         // changed on the Options page: the switch here follows
    if (s_sound == lv_obj_has_state(s_sound_sw, LV_STATE_CHECKED)) return;
    if (s_sound) lv_obj_add_state(s_sound_sw, LV_STATE_CHECKED); else lv_obj_remove_state(s_sound_sw, LV_STATE_CHECKED);
}
// ---- theme picker: saved now, used from the next start (restyling every widget live would cost far more) ----
static lv_obj_t *s_th_chip[TH_COUNT], *s_th_note;
static void restart_timer_cb(lv_timer_t *) { esp_restart(); }
// After a Wi-Fi update the new version checks itself (radio, screen, Wi-Fi) for up to a minute before it is kept.
// A restart during that check counts as a failed start and the bootloader brings the old version back, so a theme
// change waits until the check is done (the choice is saved either way).
static bool update_checking(void) {
    esp_ota_img_states_t st;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
}
static void restart_do(void) {
    hx_cmd_save_now();                                   // contacts and channels to flash first (mesh task)
    mine_flush();                                        // fleet relay times too (normally saved every 15 min)
    toast("Restarting...");
    lv_timer_t *t = lv_timer_create(restart_timer_cb, 1500, NULL);   // same grace period as the OTA restart
    lv_timer_set_repeat_count(t, 1);
}
static void theme_marks(void) {
    int sv = hx_theme_saved();
    for (int i = 0; i < hx_theme_count(); i++) {
        bool on = i == sv;
        lv_obj_set_style_border_color(s_th_chip[i], on ? C_ACC : C_LINE, 0);
        lv_obj_set_style_bg_opa(s_th_chip[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s_th_chip[i], 1), on ? C_TEXT : C_DIM, 0);
    }
    char b[96];
    if (hx_theme_at(sv) == hx_th()) snprintf(b, sizeof b, "In use: %s", hx_th()->name);
    else snprintf(b, sizeof b, "%s starts after a restart (in use: %s)", hx_theme_at(sv)->name, hx_th()->name);
    set_text_if(s_th_note, b);
}
static void theme_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= hx_theme_count()) return;
    if (i == hx_theme_saved() && hx_theme_at(i) == hx_th()) { toast("That theme is already in use"); return; }
    hx_theme_save(i); theme_marks();
    if (hx_theme_at(i) == hx_th()) { toast("Back to the theme in use"); return; }
    if (update_checking()) { toast("Saved. The new update is still checking itself: tap the theme again in a minute to restart"); return; }
    confirm("Restart now to apply?", "The new colours need a restart. Contacts and settings are saved first; it takes about 15 seconds.", "Restart", restart_do);
}
// ---- a new node ID (key pair): for a path code that another node also uses ----
static void newid_do(void) {
    static lv_timer_t *t;
    if (t) return;                                       // one is being made already
    if (!hx_cmd_new_id()) { toast("Busy, try again"); return; }
    toast("Making a new ID...");
    t = lv_timer_create([](lv_timer_t *) {               // restart only when the key is really saved
        int st = hx_new_id_state();
        if (st == HX_NEWID_BUSY) return;
        lv_timer_delete(t); t = NULL;
        if (st == HX_NEWID_SAVED) restart_do(); else toast("The new ID could not be saved. Nothing changed.");
    }, 200, NULL);
}
static void newid_cb(lv_event_t *) {
    if (update_checking()) { toast("The new update is still checking itself. Try again in a minute."); return; }
    confirm_danger("Make a new node ID?", "Other nodes will see a brand-new node: contacts must add you again, and repeaters or teams that know this ID won't know the new one. "
                   "Make a Backup first: restoring it is the only way back. Your name, contacts and channels stay. The console restarts.", "New ID", newid_do);
}
// ---- frame rate overlay (LVGL performance monitor, built in with CONFIG_LV_USE_PERF_MONITOR) ----
static bool s_fps;
static void fps_cb(lv_event_t *e) {
#if LV_USE_PERF_MONITOR
    s_fps = lv_obj_has_state((lv_obj_t *)lv_event_get_target(e), LV_STATE_CHECKED);
#else
    lv_obj_remove_state((lv_obj_t *)lv_event_get_target(e), LV_STATE_CHECKED);
    toast("This build has no frame rate monitor");
#endif
}
static void fps_apply(void) {
#if LV_USE_PERF_MONITOR
    static lv_obj_t *lbl;                                // LVGL creates it on the system layer shortly after start
    if (!lbl) {
        lv_obj_t *sys = lv_layer_sys();
        for (uint32_t i = 0; i < lv_obj_get_child_count(sys); i++) {
            lv_obj_t *c = lv_obj_get_child(sys, (int32_t)i);
            if (c != s_toast && lv_obj_check_type(c, &lv_label_class)) { lbl = c; break; }   // the toast lives there too
        }
        if (!lbl) return;
        lv_obj_set_style_text_color(lbl, C_TEXT, 0); lv_obj_set_style_text_font(lbl, &hx_mono12, 0);
        lv_obj_set_style_bg_color(lbl, lv_color_black(), 0); lv_obj_set_style_bg_opa(lbl, LV_OPA_70, 0);
    }
    if (s_fps == lv_obj_has_flag(lbl, LV_OBJ_FLAG_HIDDEN)) { if (s_fps) lv_obj_remove_flag(lbl, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(lbl, LV_OBJ_FLAG_HIDDEN); }
#endif
}

static lv_obj_t *mk_switch(lv_obj_t *p, int x, int y, bool on, lv_event_cb_t cb) {
    lv_obj_t *sw = lv_switch_create(p); lv_obj_set_pos(sw, x, y); lv_obj_set_size(sw, 64, 34);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_set_ext_click_area(sw, 6);
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return sw;
}
void build_settings(lv_obj_t *pg) {
    // left column: name, screen and sound, Wi-Fi; right column: hashtag, theme, about
    lv_obj_t *c1 = box(pg, 12, 12, 440, 104, C_CARD);
    hud_label(c1, 0, 0, "NODE NAME");
    text(c1, &hx_mono12, C_MUTE, 126, 2, "shown to the mesh");
    s_name_ta = field(c1, 0, 26, 214, "e.g. BLUFFS BASE", 31);
    button(c1, 222, 26, 90, 48, "Save", save_name_cb, NULL, true);
    // position in adverts: public (anyone in range, and LetsMesh's map), so it's off until the owner turns it on
    text(c1, &hx_mono12, C_MUTE, 330, 2, "share GPS");
    mk_switch(c1, 334, 33, hx_get_share_pos(), [](lv_event_t *e) {
        bool on = lv_obj_has_state((lv_obj_t *)lv_event_get_target(e), LV_STATE_CHECKED);
        hx_set_share_pos(on);
        toast(on ? "Your GPS position will be in your next adverts (public)" : "Adverts won't include your position");
    });

    lv_obj_t *c2 = box(pg, 464, 12, 440, 104, C_CARD);
    hud_label(c2, 0, 0, "ADD #HASHTAG CHANNEL");
    s_tag_ta = field(c2, 0, 26, 290, "#test", 31);
    button(c2, 302, 26, 110, 48, "Add", add_tag_cb, NULL, true);

    lv_obj_t *c3 = box(pg, 12, 126, 440, 182, C_CARD);
    hud_label(c3, 0, 0, "SCREEN AND SOUND");
    lv_obj_t *db = button(c3, 286, -8, 128, 40, "Display " LV_SYMBOL_RIGHT, power_open_settings, NULL, false);   // [D] sleep, night dim
    lv_obj_set_style_text_font(lv_obj_get_child(db, 0), &hx_f16, 0); lv_obj_set_ext_click_area(db, 4);
    lv_obj_t *kb = button(c3, 184, -8, 94, 40, "Clock " LV_SYMBOL_RIGHT, clock_open, NULL, false);   // time zone
    lv_obj_set_style_text_font(lv_obj_get_child(kb, 0), &hx_f16, 0); lv_obj_set_ext_click_area(kb, 4);
    text(c3, &hx_f16, C_TEXT, 0, 34, "Brightness");
    lv_obj_t *sl = lv_slider_create(c3); lv_obj_set_pos(sl, 120, 38); lv_obj_set_width(sl, 280);
    lv_slider_set_range(sl, 5, 100); lv_slider_set_value(sl, ui_saved_brightness(), LV_ANIM_OFF);
    lv_obj_add_event_cb(sl, bright_cb, LV_EVENT_VALUE_CHANGED, NULL); lv_obj_add_event_cb(sl, bright_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_set_height(sl, 12); lv_obj_set_ext_click_area(sl, 20);
    text(c3, &hx_f16, C_TEXT, 0, 78, "Message chime");
    lv_obj_t *tb = button(c3, 186, 70, 130, 40, LV_SYMBOL_AUDIO " Tones", [](lv_event_t *) { tones_open(); }, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(tb, 0), &hx_f16, 0); lv_obj_set_ext_click_area(tb, 4);
    s_sound = pref_get_u8("snd", 1) != 0;
    s_sound_sw = mk_switch(c3, 336, 70, s_sound, sound_cb);
    lv_obj_t *bb = button(c3, 186, 114, 130, 40, LV_SYMBOL_CLOSE " Blocked", block_open, NULL, false);   // blocked senders
    lv_obj_set_style_text_font(lv_obj_get_child(bb, 0), &hx_f16, 0); lv_obj_set_ext_click_area(bb, 4);
    text(c3, &hx_f16, C_TEXT, 0, 122, "Show frame rate");
    text(c3, &hx_mono12, C_MUTE, 0, 142, "for checking smoothness");
    mk_switch(c3, 336, 114, false, fps_cb);

    build_wifi_card(pg);

    lv_obj_t *c5 = box(pg, 464, 126, 440, 182, C_CARD);
    hud_label(c5, 0, 0, "THEME");
    lv_obj_t *ob = button(c5, 412 - 128, -8, 128, 40, "Options " LV_SYMBOL_RIGHT, [](lv_event_t *) { options_open(); }, NULL, false);   // units, clock, maps, chime
    lv_obj_set_style_text_font(lv_obj_get_child(ob, 0), &hx_f16, 0); lv_obj_set_ext_click_area(ob, 4);
    lv_obj_t *tl = lv_obj_create(c5);                                // more themes than fit: this part scrolls
    lv_obj_remove_style_all(tl); lv_obj_set_pos(tl, 0, 36); lv_obj_set_size(tl, 418, 94);
    lv_obj_set_scroll_dir(tl, LV_DIR_VER); lv_obj_set_scrollbar_mode(tl, LV_SCROLLBAR_MODE_ON);
    lv_obj_set_style_width(tl, 4, LV_PART_SCROLLBAR); lv_obj_set_style_bg_color(tl, C_MUTE, LV_PART_SCROLLBAR); lv_obj_set_style_bg_opa(tl, LV_OPA_COVER, LV_PART_SCROLLBAR);
    int n = hx_theme_count();
    for (int i = 0; i < n; i++) {
        const hx_theme_t *t = hx_theme_at(i);
        lv_obj_t *b = lv_button_create(tl);
        lv_obj_set_pos(b, (i % 3) * 136, (i / 3) * 42); lv_obj_set_size(b, 130, 38);
        lv_obj_set_style_radius(b, 6, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_bg_color(b, lv_color_mix(C_ACC, C_CARD, 50), 0);
        lv_obj_t *sw = lv_obj_create(b);                            // swatch: that theme's background with its accent
        lv_obj_set_pos(sw, 7, 10); lv_obj_set_size(sw, 18, 18); no_click(sw);
        lv_obj_set_style_bg_color(sw, hx_th()->night ? C_BG : lv_color_hex(t->bg), 0); lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(sw, 3, 0); lv_obj_set_style_border_color(sw, hx_th()->night ? C_DIM : lv_color_hex(t->acc), 0); lv_obj_set_style_radius(sw, 3, 0);
        if (t != hx_th()) lv_obj_set_style_border_opa(sw, LV_OPA_40, 0);   // other themes dimmed (Night red shows no other accents)
        lv_obj_t *l = text(b, &hx_f14, C_DIM, 31, 0, t->name); lv_obj_align(l, LV_ALIGN_LEFT_MID, 31, 0);
        lv_obj_add_event_cb(b, theme_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_th_chip[i] = b;
    }
    s_th_note = text(c5, &hx_f14, C_MUTE, 0, 134, "");
    one_line(s_th_note, 412);
    theme_marks();
    lv_obj_scroll_to_view(s_th_chip[hx_theme_saved()], LV_ANIM_OFF);

    lv_obj_t *c4 = box(pg, 464, 318, 440, 218, C_CARD);
    hud_label(c4, 0, 0, "ABOUT");
    lv_obj_t *dv = button(c4, 412 - 128, -8, 128, 40, "Devices " LV_SYMBOL_RIGHT, [](lv_event_t *) { devices_open(); }, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(dv, 0), &hx_f16, 0); lv_obj_set_ext_click_area(dv, 4);
    lv_obj_t *up = button(c4, 412 - 128 - 136, -8, 128, 40, "Updates " LV_SYMBOL_RIGHT, [](lv_event_t *) { updates_open(); }, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(up, 0), &hx_f16, 0); lv_obj_set_ext_click_area(up, 4);
    lv_obj_t *ni = button(c4, 412 - 128 - 108, 156, 100, 40, "New ID", newid_cb, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(ni, 0), &hx_f16, 0); lv_obj_set_ext_click_area(ni, 4);
    lv_obj_t *bk = button(c4, 412 - 128, 156, 128, 40, "Backup " LV_SYMBOL_RIGHT, [](lv_event_t *) { backup_open(); }, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(bk, 0), &hx_f16, 0); lv_obj_set_ext_click_area(bk, 4);
    s_about = text(c4, &hx_f14, C_TEXT, 0, 36, "");          // clear of the buttons above and below
    lv_obj_set_width(s_about, 412); lv_label_set_long_mode(s_about, LV_LABEL_LONG_MODE_WRAP);
}


// ================= Wi-Fi + web =================
static lv_obj_t *w_status, *w_code, *w_switch, *s_wifi, *w_list, *w_sel, *w_pass, *w_scanlbl, *s_ota, *o_text, *o_btns;
EXT_RAM_BSS_ATTR static net_ap_t w_aps[NET_SCAN_MAX];
static int w_ap_n;
static bool w_scan_wait;
static char w_ssid[33];

static void wifi_switch_cb(lv_event_t *e) { net_set_enabled(lv_obj_has_state((lv_obj_t *)lv_event_get_target(e), LV_STATE_CHECKED)); }
static void new_code_do(void) { web_new_code(); toast("New access code. All browsers are signed out."); }
static void new_code_cb(lv_event_t *) { confirm_danger("New access code?", "Every browser that's signed in to the dashboard will be signed out.", "New code", new_code_do); }
// The access code stays hidden until tapped (anyone walking past could read it), then hides again after 30 s
static int64_t s_code_shown_until;
static void code_show_cb(lv_event_t *) { s_code_shown_until = esp_timer_get_time() + 30LL * 1000000; }
static void wifi_scan_start(void) {
    net_scan(); w_scan_wait = true;
    lv_label_set_text(w_scanlbl, "Scanning...");
    lv_obj_clean(w_list);
}
static void wifi_open_cb(lv_event_t *) {
    w_ssid[0] = 0; lv_label_set_text(w_sel, "Tap a network on the left");
    lv_textarea_set_text(w_pass, "");
    lv_obj_remove_flag(s_wifi, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(s_wifi, -1);
    lv_obj_add_state(w_switch, LV_STATE_CHECKED);
    wifi_scan_start();
}
static void wifi_close_cb(lv_event_t *) { kb_hide(); lv_textarea_set_text(w_pass, ""); lv_obj_add_flag(s_wifi, LV_OBJ_FLAG_HIDDEN); }
static void wifi_rescan_cb(lv_event_t *) { wifi_scan_start(); }
static void wifi_pick_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= w_ap_n) return;
    if (!w_aps[i].secure_ok) { toast("Only WPA2 or WPA3 networks are supported"); return; }
    strlcpy(w_ssid, w_aps[i].ssid, sizeof w_ssid);
    char b[64]; snprintf(b, sizeof b, "Network: %s", w_ssid); lv_label_set_text(w_sel, b);
    lv_obj_send_event(w_pass, LV_EVENT_CLICKED, NULL);
}
static void wifi_join_cb(lv_event_t *) {
    const char *p = lv_textarea_get_text(w_pass);
    if (!w_ssid[0]) { toast("Pick a network first"); return; }
    size_t n = p ? strlen(p) : 0;
    if (n < 8 || n > 63) { toast("Wi-Fi passwords are 8 to 63 characters"); return; }
    net_connect(w_ssid, p);
    lv_textarea_set_text(w_pass, "");
    kb_hide(); lv_obj_add_flag(s_wifi, LV_OBJ_FLAG_HIDDEN);
    toast("Joining Wi-Fi...");
}
static void wifi_forget_do(void) { net_forget(); toast("Wi-Fi network forgotten"); }
static void wifi_forget_cb(lv_event_t *) { confirm_danger("Forget this Wi-Fi?", "The panel will disconnect and stop uploading until you choose a network again.", "Forget", wifi_forget_do); }
static void build_wifi_card(lv_obj_t *pg) {
    lv_obj_t *c = box(pg, 12, 318, 440, 218, C_CARD);
    hud_label(c, 0, 0, "WI-FI AND WEB DASHBOARD");
    w_switch = lv_switch_create(c); lv_obj_set_pos(w_switch, 348, -6); lv_obj_set_size(w_switch, 64, 34); lv_obj_set_ext_click_area(w_switch, 6);
    lv_obj_add_event_cb(w_switch, wifi_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);
    w_status = text(c, &hx_f16, C_TEXT, 0, 34, "");
    lv_obj_set_width(w_status, 412); lv_label_set_long_mode(w_status, LV_LABEL_LONG_MODE_WRAP);
    w_code = text(c, &hx_f16, C_ACC, 0, 80, "");
    lv_obj_add_flag(w_code, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(w_code, 12);
    lv_obj_add_event_cb(w_code, code_show_cb, LV_EVENT_CLICKED, NULL);
    button(c, 0, 146, 170, 44, "Choose network", wifi_open_cb, NULL, false);   // text needs ~146 px plus padding
    button(c, 180, 146, 104, 44, "Forget", wifi_forget_cb, NULL, false);
    button(c, 294, 146, 118, 44, "New code", new_code_cb, NULL, false);
}
static void build_wifi_picker(lv_obj_t *scr) {
    s_wifi = lv_obj_create(scr);
    lv_obj_set_size(s_wifi, 1024, 600); lv_obj_set_pos(s_wifi, 0, 0);
    lv_obj_set_style_bg_color(s_wifi, C_BG, 0); lv_obj_set_style_border_width(s_wifi, 0, 0); lv_obj_set_style_radius(s_wifi, 0, 0);
    lv_obj_remove_flag(s_wifi, LV_OBJ_FLAG_SCROLLABLE);
    text(s_wifi, &hx_ox24, C_ACC, 20, 14, "Choose a Wi-Fi network");
    w_scanlbl = text(s_wifi, &hx_f16, C_DIM, 20, 50, "");
    w_list = lv_list_create(s_wifi);
    lv_obj_set_pos(w_list, 20, 80); lv_obj_set_size(w_list, 480, 500);
    lv_obj_set_style_bg_color(w_list, C_CARD, 0); lv_obj_set_style_border_color(w_list, C_LINE, 0); lv_obj_set_style_radius(w_list, 6, 0);
    w_sel = text(s_wifi, &hx_f18, C_TEXT, 520, 84, "");
    one_line(w_sel, 480);
    w_pass = field(s_wifi, 520, 120, 330, "Wi-Fi password", 63);
    lv_textarea_set_password_mode(w_pass, true);
    lv_obj_add_event_cb(w_pass, wifi_join_cb, LV_EVENT_READY, NULL);
    button(s_wifi, 862, 120, 140, 48, "Join", wifi_join_cb, NULL, true);
    button(s_wifi, 520, 190, 140, 48, "Rescan", wifi_rescan_cb, NULL, false);
    button(s_wifi, 862, 14, 140, 48, "Close", wifi_close_cb, NULL, false);
    text(s_wifi, &hx_f14, C_DIM, 680, 196, "2.4 GHz, WPA2/WPA3 only");
    lv_obj_add_flag(s_wifi, LV_OBJ_FLAG_HIDDEN);
}
static void wifi_fill_list(void) {
    lv_obj_clean(w_list);
    if (!w_ap_n) { lv_label_set_text(w_scanlbl, "No networks found. Tap Rescan."); return; }
    lv_label_set_text(w_scanlbl, "Tap your network, then type its password");
    for (int i = 0; i < w_ap_n; i++) {
        char t[96];
        if (!w_aps[i].secure_ok) snprintf(t, sizeof t, "%.32s  (not supported)", w_aps[i].ssid);
        else if (w_aps[i].rssi) snprintf(t, sizeof t, "%.32s  (%d dBm)", w_aps[i].ssid, w_aps[i].rssi);
        else snprintf(t, sizeof t, "%.32s", w_aps[i].ssid);
        lv_obj_t *b = lv_list_add_button(w_list, w_aps[i].secure_ok ? LV_SYMBOL_WIFI : LV_SYMBOL_CLOSE, t);
        lv_obj_set_style_text_font(b, &hx_f18, 0);
        lv_obj_set_style_bg_color(b, C_CARD, 0); lv_obj_set_style_text_color(b, w_aps[i].secure_ok ? C_TEXT : C_DIM, 0);
        lv_obj_add_event_cb(b, wifi_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}
// update prompt: only a touch on this screen can install an uploaded update
static void ota_btn_cb(lv_event_t *e) { web_ota_confirm(lv_event_get_user_data(e) != NULL); }
static void build_ota_prompt(lv_obj_t *scr) {
    s_ota = lv_obj_create(scr);
    lv_obj_set_size(s_ota, 1024, 600); lv_obj_set_pos(s_ota, 0, 0);
    lv_obj_set_style_bg_color(s_ota, lv_color_hex(0x000000), 0); lv_obj_set_style_bg_opa(s_ota, LV_OPA_80, 0);
    lv_obj_set_style_border_width(s_ota, 0, 0); lv_obj_set_style_radius(s_ota, 0, 0); lv_obj_remove_flag(s_ota, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *c = box(s_ota, 212, 150, 600, 300, C_CARD);
    lv_obj_set_style_border_color(c, C_WARN, 0); lv_obj_set_style_border_width(c, 2, 0);
    text(c, &hx_ox24, C_WARN, 0, 0, "Install firmware update?");
    o_text = text(c, &hx_f18, C_TEXT, 0, 44, "");
    lv_obj_set_width(o_text, 570); lv_label_set_long_mode(o_text, LV_LABEL_LONG_MODE_WRAP);
    o_btns = lv_obj_create(c); lv_obj_set_pos(o_btns, 0, 196); lv_obj_set_size(o_btns, 572, 60);
    lv_obj_set_style_bg_opa(o_btns, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o_btns, 0, 0); lv_obj_set_style_pad_all(o_btns, 0, 0);
    button(o_btns, 0, 0, 270, 56, "Cancel", ota_btn_cb, NULL, false);
    button(o_btns, 300, 0, 270, 56, LV_SYMBOL_DOWNLOAD " Install", ota_btn_cb, (void *)1, true);
    lv_obj_add_flag(s_ota, LV_OBJ_FLAG_HIDDEN);
}
static void wifi_refresh(uint64_t now_ms) {
    static uint64_t last = 0;
    if (w_scan_wait) {
        int n = net_scan_results(w_aps, NET_SCAN_MAX);
        if (n >= 0) { w_scan_wait = false; w_ap_n = n; wifi_fill_list(); }
    }
    web_ota_t o; web_get_ota(&o);
    bool show = o.state == OTA_CONFIRM || o.state == OTA_INSTALLING;
    if (show) {
        char b[256];
        if (o.state == OTA_CONFIRM) {
            snprintf(b, sizeof b, "Version %s was uploaded from the web dashboard and passed its checks.\n\nOnly install it if you started this update.", o.version);
            show_if(o_btns, true);                                   // every 250 ms while shown: only on a change
        } else {
            snprintf(b, sizeof b, "Installing %s.\nRestarting now...", o.version);
            show_if(o_btns, false);
        }
        if (strcmp(lv_label_get_text(o_text), b)) lv_label_set_text(o_text, b);
        if (lv_obj_has_flag(s_ota, LV_OBJ_FLAG_HIDDEN)) { kb_hide(); lv_obj_remove_flag(s_ota, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(s_ota, -1); hw_beep(880, 120); }
    } else if (!lv_obj_has_flag(s_ota, LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(s_ota, LV_OBJ_FLAG_HIDDEN);

    if (now_ms - last < 1000) return;
    last = now_ms;
    net_status_t ns; net_get_status(&ns);
    if (ns.enabled != lv_obj_has_state(w_switch, LV_STATE_CHECKED)) { if (ns.enabled) lv_obj_add_state(w_switch, LV_STATE_CHECKED); else lv_obj_remove_state(w_switch, LV_STATE_CHECKED); }
    char b[160], code[12];
    if (!ns.enabled) snprintf(b, sizeof b, "Wi-Fi is off.");
    else if (ns.connected) snprintf(b, sizeof b, "Connected to %s\nDashboard: https://%s", ns.ssid, ns.ip);
    else if (!ns.have_creds) snprintf(b, sizeof b, "No network chosen yet.");
    else snprintf(b, sizeof b, "%s\n%s", ns.ssid, ns.note[0] ? ns.note : "Joining...");
    set_text_if(w_status, b);
    if (esp_timer_get_time() < s_code_shown_until) {
        char fp[64]; web_get_fingerprint(fp, sizeof fp);
        web_get_code(code, sizeof code);
        snprintf(b, sizeof b, "Access code  %s\nCertificate starts %s", code, fp[0] ? fp : "(after Wi-Fi joins)");
        memset(code, 0, sizeof code);
    } else snprintf(b, sizeof b, "Access code  \xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2  (tap to show)");
    if (strcmp(lv_label_get_text(w_code), b)) lv_label_set_text(w_code, b);
}

// ================= first boot =================
static lv_obj_t *setup_ta, *s_setup_radio;
static void setup_save_cb(lv_event_t *) {
    const char *t = lv_textarea_get_text(setup_ta);
    if (!t || strlen(t) < 2) { toast("Use at least 2 characters"); return; }
    hx_cmd_set_name(t); kb_hide();
    lv_obj_add_flag(s_setup, LV_OBJ_FLAG_HIDDEN);
    toast("Welcome! Tap Advert on the Radio page to announce this node.");
}
static void build_setup(lv_obj_t *scr) {
    s_setup = lv_obj_create(scr);
    lv_obj_set_size(s_setup, 1024, 600); lv_obj_set_pos(s_setup, 0, 0);
    lv_obj_set_style_bg_color(s_setup, C_BG, 0); lv_obj_set_style_border_width(s_setup, 0, 0); lv_obj_set_style_radius(s_setup, 0, 0);
    lv_obj_remove_flag(s_setup, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *lg = text(s_setup, &hx_ox32, C_ACC, 300, 40, "HOPTICS"); lv_obj_set_style_text_letter_space(lg, 4, 0);
    text(s_setup, &hx_f20, C_TEXT, 300, 96, "Name this node to join the mesh");
    text(s_setup, &hx_f14, C_DIM, 300, 128, "Others will see this name. Nothing is transmitted until you send an advert.");
    text(s_setup, &hx_f14, C_DIM, 300, 146, "Your GPS position stays private unless you turn on share GPS in Settings.");
    setup_ta = field(s_setup, 300, 170, 300, "e.g. BLUFFS CONSOLE", 31);
    button(s_setup, 612, 170, 112, 48, "Start", setup_save_cb, NULL, true);
    lv_obj_add_event_cb(setup_ta, setup_save_cb, LV_EVENT_READY, NULL);
    // radio: SMF until someone picks; anyone outside Sacramento needs their own preset before the mesh hears them
    text(s_setup, &hx_f14, C_DIM, 300, 236, "Radio preset (must match your local mesh):");
    s_setup_radio = text(s_setup, &hx_f16, C_TEXT, 300, 256, "");
    button(s_setup, 300, 284, 210, 48, LV_SYMBOL_SETTINGS " Choose preset", [](lv_event_t *) { kb_hide(); radioset_open(); }, NULL, false);
    button(s_setup, 522, 284, 202, 48, "Time zone", [](lv_event_t *e) { kb_hide(); clock_open(e); }, NULL, false);
}
void build_overlays(lv_obj_t *scr) { build_wifi_picker(scr); build_ota_prompt(scr); build_setup(scr); }
void settings_tick(const ui_ctx_t *c) {
    wifi_refresh(c->now_ms);
    if (c->second && s_setup_radio && !lv_obj_has_flag(s_setup, LV_OBJ_FLAG_HIDDEN)) {
        char r[96]; const hx_status_t &s = c->st;
        snprintf(r, sizeof r, "%s, %.3f MHz, SF%u", s.preset < HX_PRESET_N ? HX_PRESETS[s.preset].name : "Custom", (double)s.freq, s.sf);
        set_text_if(s_setup_radio, r);
    }
    if (c->second) fps_apply();
    if (s_page != P_SETTINGS || !(c->second || c->page_new)) return;
    const hx_status_t &st = c->st; char buf[320];
    // show the current node name in its field when the page opens (not while it's being edited)
    if (c->page_new && st.named && !lv_obj_has_state(s_name_ta, LV_STATE_FOCUSED) && strcmp(lv_textarea_get_text(s_name_ta), st.name))
        lv_textarea_set_text(s_name_ta, st.name);
    snprintf(buf, sizeof buf, "Hoptics P4 Console %s\nBoard: CrowPanel Advanced 10.1 (ESP32-P4)\n"
             "Node ID: %s\nRadio: SX1262  %.3f MHz\nBW %.1f kHz  SF%u  CR%u  TX %d dBm\n"
             "MeshCore 1.19 (a292187) natively on ESP-IDF\nMode: companion (does not repeat)",
             esp_app_get_description()->version, st.pub_hex, st.freq, st.bw, st.sf, st.cr, st.tx_power);
    set_text_if(s_about, buf);
}
