// Screen sleep and night dim (Settings > Display). Runs only on the LVGL task.
//  - dims after N minutes without a touch, turns the backlight off after M minutes (only if a touch panel exists)
//  - night dim: between two local hours the screen stays at the dim level (needs the clock from GPS or internet)
//  - the first touch on a dim or dark screen only wakes it: the touch is hidden from LVGL until the finger lifts
//  - an incoming direct message, a new alert or an update prompt wakes the screen
//  - while the backlight is off LVGL draws nothing (invalidation is switched off); the data ticks keep running
// Settings live in NVS "hxui": dimm, offm, diml, ngt, ngs, nge (each checked against the allowed values on load).
#include "ui_int.h"
#include "power_calc.h"
#include "hw.h"
#include "ui.h"
#include "nvs.h"
#include "web.h"
#include "esp_timer.h"

static uint8_t p_dim_min = 5, p_off_min = 0, p_dim_pct = 10, p_ngt_from = 22, p_ngt_to = 6;
static bool p_ngt_on;
static uint8_t p_normal = 80;          // Brightness slider value
static int p_state = PW_AWAKE;
static uint8_t p_applied = 255;        // last percent sent to the backlight (255 = none yet)
static bool p_can_off;                 // a touch panel exists, so a dark screen can be woken
static bool p_night_now, p_clock_known;
static int64_t p_preview_until;        // the slider is showing its value: leave the backlight alone until then
static lv_indev_t *p_touch; static lv_indev_read_cb_t p_read;
static bool p_swallow, p_was_down;     // touch hidden from LVGL until the finger lifts / raw state last read

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static void save_u8(const char *k, uint8_t v) {
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, k, v); nvs_commit(h); nvs_close(h); }
}
static uint8_t load_u8(nvs_handle_t h, const char *k, uint8_t def, const uint8_t *ok, int n, int max) {
    uint8_t v;
    if (nvs_get_u8(h, k, &v) != ESP_OK) return def;
    if (ok ? !pw_allowed(ok, n, v) : v > max) return def;   // never trust stored values
    return v;
}

// ---- backlight and drawing ----
static void apply(uint8_t pct) {
    if (pct == p_applied) return;
    // Dark: stop recording invalidated areas, so LVGL has nothing to draw. (Pausing the refresh timer does not hold
    // in LVGL 9.3: every invalidation resumes it, and with the performance monitor built in it never pauses.)
    // The enable is a counter, so it is only touched on the change into and out of dark.
    if (pct && p_applied == 0) {                       // back from dark: draw everything again
        lv_display_enable_invalidation(NULL, true);
        lv_obj_invalidate(lv_screen_active()); lv_obj_invalidate(lv_layer_top()); lv_obj_invalidate(lv_layer_sys());
    }
    hw_backlight(pct);
    if (!pct) lv_display_enable_invalidation(NULL, false);
    p_applied = pct;
}
static void wake_now(void) {
    lv_display_trigger_activity(NULL);
    p_state = PW_AWAKE;
    apply(pw_level(PW_AWAKE, p_normal, p_dim_pct, p_night_now));
}

// Touch filter: wraps the touch driver's read callback (same task as every other LVGL call).
static void read_wrap(lv_indev_t *in, lv_indev_data_t *d) {
    p_read(in, d);
    bool down = d->state == LV_INDEV_STATE_PRESSED;
    // a new touch while the screen is visibly darker than awake (at night, dim and awake look the same: no swallow)
    if (down && !p_was_down && p_state != PW_AWAKE && p_applied < pw_level(PW_AWAKE, p_normal, p_dim_pct, p_night_now)) { p_swallow = true; wake_now(); }
    p_was_down = down;
    if (!down) p_swallow = false;
    if (p_swallow) d->state = LV_INDEV_STATE_RELEASED;   // LVGL never sees this touch: nothing under it is pressed
}

// ---- incoming events that wake the screen ----
EXT_RAM_BSS_ATTR static hx_msg_t p_mbuf[8];
static uint32_t p_msg_id, p_msgs_v;
static int p_attn_seen;
static void watch_init(void) {
    p_msgs_v = hx_msgs_version();
    int n;
    do { n = hx_get_messages(p_mbuf, 8, p_msg_id); if (n > 0) p_msg_id = p_mbuf[n - 1].id; } while (n == 8);   // skip the history
}
static bool new_dm(void) {
    uint32_t v = hx_msgs_version();
    if (v == p_msgs_v) return false;
    p_msgs_v = v;
    bool dm = false; int n;
    do {
        n = hx_get_messages(p_mbuf, 8, p_msg_id);
        for (int i = 0; i < n; i++) { p_msg_id = p_mbuf[i].id; if (!p_mbuf[i].outgoing && p_mbuf[i].kind == HX_MSG_DM) dm = true; }
    } while (n == 8);
    return dm;
}

// ---- settings pop-up ----
static lv_obj_t *d_ov, *d_card, *d_state, *d_ngt_sw, *d_from, *d_to, *d_chip[3][6];
static const uint8_t *const CH_LIST[3] = {PW_DIM_MIN, PW_DIM_PCT, PW_OFF_MIN};
static const int CH_N[3] = {PW_N(PW_DIM_MIN), PW_N(PW_DIM_PCT), PW_N(PW_OFF_MIN)};
static uint8_t *const CH_VAL[3] = {&p_dim_min, &p_dim_pct, &p_off_min};
static const char *const CH_KEY[3] = {"dimm", "diml", "offm"};

static void chip_marks(void) {
    for (int r = 0; r < 3; r++) for (int i = 0; i < CH_N[r]; i++) {
        lv_obj_t *b = d_chip[r][i]; if (!b) continue;
        bool on = CH_LIST[r][i] == *CH_VAL[r];
        bool dis = r == 2 && !p_can_off && CH_LIST[r][i];
        lv_obj_set_style_border_color(b, on ? C_ACC : C_LINE, 0);
        lv_obj_set_style_bg_opa(b, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(b, 0), on ? C_ACC : dis ? C_FAINT : C_DIM, 0);
    }
}
static void hour_txt(lv_obj_t *l, int h) { char b[8]; snprintf(b, sizeof b, "%02d:00", h); set_text_if(l, b); }
static void state_text(void) {
    if (!d_state || lv_obj_has_flag(d_ov, LV_OBJ_FLAG_HIDDEN)) return;
    char b[256], ngt[96] = "";
    uint32_t idle = lv_display_get_inactive_time(NULL) / 1000;
    if (p_ngt_on) {
        if (!p_clock_known) snprintf(ngt, sizeof ngt, "\nNight dim waits for the clock (GPS fix or internet time): not active yet.");
        else snprintf(ngt, sizeof ngt, "\nNight dim %02d:00 to %02d:00: %s.", p_ngt_from, p_ngt_to, p_night_now ? "on now" : "off now");
    }
    char dim[40], off[64];
    uint32_t ds = (uint32_t)p_dim_min * 60u, os = (uint32_t)p_off_min * 60u;
    if (!p_dim_min) snprintf(dim, sizeof dim, "never dims");
    else if (idle >= ds) snprintf(dim, sizeof dim, "dimmed");
    else snprintf(dim, sizeof dim, "dims in %lu:%02lu", (unsigned long)((ds - idle) / 60), (unsigned long)((ds - idle) % 60));
    if (!p_can_off) snprintf(off, sizeof off, "never turns off (no touch panel found)");
    else if (!p_off_min) snprintf(off, sizeof off, "never turns off");
    else snprintf(off, sizeof off, "turns off in %lu:%02lu", (unsigned long)((os > idle ? os - idle : 0) / 60), (unsigned long)((os > idle ? os - idle : 0) % 60));
    snprintf(b, sizeof b, "Screen at %u %%: %s, %s.%s", (unsigned)(p_applied == 255 ? p_normal : p_applied), dim, off, ngt);
    set_text_if(d_state, b);
}
static void chip_cb(lv_event_t *e) {
    int v = (int)(intptr_t)lv_event_get_user_data(e), r = v >> 8, i = v & 0xFF;
    if (r < 0 || r > 2 || i >= CH_N[r]) return;
    if (r == 2 && !p_can_off && CH_LIST[r][i]) { toast("No touch panel found: the screen stays on so it can't get stuck dark"); return; }
    *CH_VAL[r] = CH_LIST[r][i]; save_u8(CH_KEY[r], *CH_VAL[r]);
    if (r == 2 && p_off_min && p_dim_min && p_dim_min >= p_off_min) toast("The screen turns off before it would dim");
    chip_marks(); state_text();
}
static void ngt_cb(lv_event_t *e) {
    p_ngt_on = lv_obj_has_state((lv_obj_t *)lv_event_get_target(e), LV_STATE_CHECKED);
    save_u8("ngt", p_ngt_on);
    if (p_ngt_on && !p_clock_known) toast("Night dim starts once the clock is set (GPS fix or Wi-Fi)");
    state_text();
}
static void hour_cb(lv_event_t *e) {
    int v = (int)(intptr_t)lv_event_get_user_data(e);           // bit 1: 'to', bit 0: +1 (else -1)
    uint8_t *h = (v & 2) ? &p_ngt_to : &p_ngt_from, other = (v & 2) ? p_ngt_from : p_ngt_to;
    int n = (*h + ((v & 1) ? 1 : 23)) % 24;
    if (n == other) n = (n + ((v & 1) ? 1 : 23)) % 24;            // from == to would mean "never": skip over it
    *h = (uint8_t)n; save_u8((v & 2) ? "nge" : "ngs", *h);
    hour_txt((v & 2) ? d_to : d_from, *h);
    state_text();
}
static void close_cb(lv_event_t *e) {
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;   // taps on the card itself don't close
    lv_obj_add_flag(d_ov, LV_OBJ_FLAG_HIDDEN);
}
static lv_obj_t *chip(lv_obj_t *p, int x, int y, int w, const char *t, lv_event_cb_t cb, intptr_t ud) {
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_pos(b, x, y); lv_obj_set_size(b, w, 44);
    lv_obj_set_style_radius(b, RAD, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_mix(C_ACC, C_CARD, 50), 0); lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(b, lv_color_mix(C_ACC, C_CARD, 90), LV_STATE_PRESSED); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_border_color(b, C_LINE, 0);
    lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t); lv_obj_center(l);
    lv_obj_set_style_text_font(l, &hx_f16, 0); lv_obj_set_style_text_color(l, C_DIM, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    return b;
}
static void build_popup(void) {
    d_ov = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(d_ov, 0, 0); lv_obj_set_size(d_ov, 1024, 600);
    lv_obj_set_style_bg_color(d_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(d_ov, LV_OPA_70, 0);
    lv_obj_set_style_border_width(d_ov, 0, 0); lv_obj_set_style_radius(d_ov, 0, 0); lv_obj_set_style_pad_all(d_ov, 0, 0);
    lv_obj_remove_flag(d_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(d_ov, close_cb, LV_EVENT_CLICKED, NULL);              // tap outside the card closes

    d_card = box(d_ov, 0, 0, 840, 520, C_CARD);
    lv_obj_center(d_card); lv_obj_set_style_radius(d_card, 10, 0); lv_obj_set_style_pad_all(d_card, 20, 0);
    lv_obj_set_style_bg_opa(d_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(d_card, C_ACC, 0); lv_obj_set_style_border_opa(d_card, LV_OPA_50, 0);
    text(d_card, &hx_ox24, C_TEXT, 0, 0, "DISPLAY");
    text(d_card, &hx_f14, C_DIM, 0, 34, "Dims and sleeps the screen when nobody is using it. Saved on this console.");
    lv_obj_t *x = button(d_card, 0, 0, 48, 48, LV_SYMBOL_CLOSE, [](lv_event_t *) { lv_obj_add_flag(d_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, 8, -8);

    static const char *const ROW[3] = {"Dim when idle", "Dim level", "Screen off when idle"};
    static const int RY[3] = {70, 130, 190};
    for (int r = 0; r < 3; r++) {
        text(d_card, &hx_f18, C_TEXT, 0, RY[r] + 11, ROW[r]);
        for (int i = 0; i < CH_N[r]; i++) {
            char t[16]; uint8_t v = CH_LIST[r][i];
            if (r == 1) snprintf(t, sizeof t, "%u %%", v); else if (!v) snprintf(t, sizeof t, "Never"); else snprintf(t, sizeof t, "%u min", v);
            d_chip[r][i] = chip(d_card, 220 + i * 96, RY[r], 88, t, chip_cb, (r << 8) | i);
        }
    }
    // night dim: switch, then from / to hour steppers
    text(d_card, &hx_f18, C_TEXT, 0, 261, "Night dim");
    d_ngt_sw = lv_switch_create(d_card); lv_obj_set_pos(d_ngt_sw, 220, 255); lv_obj_set_size(d_ngt_sw, 64, 34);
    lv_obj_set_ext_click_area(d_ngt_sw, 6);
    if (p_ngt_on) lv_obj_add_state(d_ngt_sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(d_ngt_sw, ngt_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t **lbl[2] = {&d_from, &d_to};
    for (int k = 0; k < 2; k++) {
        int x0 = 316 + k * 242;
        text(d_card, &hx_f16, C_DIM, x0, 262, k ? "to" : "from");
        button(d_card, x0 + 42, 250, 44, 44, LV_SYMBOL_MINUS, hour_cb, (void *)(intptr_t)(k * 2), false);
        *lbl[k] = text(d_card, &hx_mono16, C_TEXT, x0 + 94, 262, "");
        button(d_card, x0 + 156, 250, 44, 44, LV_SYMBOL_PLUS, hour_cb, (void *)(intptr_t)(k * 2 + 1), false);
    }
    hour_txt(d_from, p_ngt_from); hour_txt(d_to, p_ngt_to);
    lv_obj_t *nn = text(d_card, &hx_f14, C_DIM, 0, 306, "Between these hours the screen stays at the dim level, even while you use it.");
    lv_obj_set_width(nn, 798); lv_label_set_long_mode(nn, LV_LABEL_LONG_MODE_WRAP);

    lv_obj_t *sb = lv_obj_create(d_card);                                 // live state, in a quiet panel
    lv_obj_set_pos(sb, 0, 340); lv_obj_set_size(sb, 798, 76);
    lv_obj_set_style_bg_color(sb, C_BG, 0); lv_obj_set_style_bg_opa(sb, LV_OPA_COVER, 0); lv_obj_set_style_radius(sb, RAD, 0);
    lv_obj_set_style_border_width(sb, 1, 0); lv_obj_set_style_border_color(sb, C_LINE, 0); lv_obj_set_style_pad_hor(sb, 12, 0); lv_obj_set_style_pad_ver(sb, 8, 0);
    no_click(sb);
    d_state = text(sb, &hx_f16, C_TEXT, 0, 0, "");
    lv_obj_set_width(d_state, 770); lv_label_set_long_mode(d_state, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *h = text(d_card, &hx_f14, C_MUTE, 0, 430, "A touch on a dim or dark screen only wakes it, it never presses a button. "
                                                     "Direct messages, new alerts and update prompts wake it too.");
    lv_obj_set_width(h, 798); lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
    chip_marks();
}
void power_open_settings(lv_event_t *) {
    if (!d_ov) build_popup();
    lv_obj_remove_flag(d_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(d_ov, -1);
    state_text();
}

// Brightness slider: show the value right away; the normal level is what the screen returns to when awake.
void power_user_brightness(uint8_t v, bool done) {
    p_normal = v < 5 ? 5 : v > 100 ? 100 : v;
    apply(p_normal);                                   // (also resumes drawing, should the screen have been dark)
    p_preview_until = now_ms() + (done ? 1500 : 3000);
    if (done && p_night_now) {
        char m[80]; snprintf(m, sizeof m, "Night dim is on until %02d:00: the screen stays at the dim level", p_ngt_to);
        toast(m);
    }
}

// ---- 4 times a second ----
static void power_tick(lv_timer_t *) {
    static int64_t last_sec;
    int64_t t = now_ms();
    if (t - last_sec >= 1000) {                                          // clock, alerts: once a second
        last_sec = t;
        hx_status_t st; hx_get_status(&st);
        p_clock_known = st.clock_set;
        int hour = -1;
        if (st.clock_set) { time_t ut = (time_t)st.clock; struct tm tm; localtime_r(&ut, &tm); hour = tm.tm_hour; }
        p_night_now = p_ngt_on && pw_night(hour, p_ngt_from, p_ngt_to);
        if (s_attn_n > p_attn_seen) wake_now();                         // something new needs the owner
        p_attn_seen = s_attn_n;
        web_ota_t o; web_get_ota(&o);
        if (o.state == OTA_CONFIRM || o.state == OTA_INSTALLING) wake_now();   // the update prompt needs a tap
        state_text();
    }
    if (new_dm()) wake_now();
    // The touch runs in event mode (GT911 interrupt). While a wake touch is hidden LVGL sees "released" and stops
    // polling, so the lift is only seen on the panel's next interrupt; poll it here too so a missed one can't leave
    // the filter on (that would also hide the next real touch).
    if (p_swallow && p_touch) lv_indev_read(p_touch);
    if (t < p_preview_until) return;                                     // the slider is in charge right now
    p_state = pw_state(lv_display_get_inactive_time(NULL) / 1000, p_dim_min, p_off_min, p_can_off);
    apply(pw_level(p_state, p_normal, p_dim_pct, p_night_now));
}

void power_init(void) {
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READONLY, &h) == ESP_OK) {
        p_dim_min = load_u8(h, "dimm", 5, PW_DIM_MIN, PW_N(PW_DIM_MIN), 0);
        p_off_min = load_u8(h, "offm", 0, PW_OFF_MIN, PW_N(PW_OFF_MIN), 0);
        p_dim_pct = load_u8(h, "diml", 10, PW_DIM_PCT, PW_N(PW_DIM_PCT), 0);
        p_ngt_on = load_u8(h, "ngt", 0, NULL, 0, 1) != 0;
        p_ngt_from = load_u8(h, "ngs", 22, NULL, 0, 23);
        p_ngt_to = load_u8(h, "nge", 6, NULL, 0, 23);
        if (p_ngt_from == p_ngt_to) { p_ngt_from = 22; p_ngt_to = 6; }
        nvs_close(h);
    }
    p_normal = ui_saved_brightness();
    // the touch panel: the first pointer input device (none if the GT911 didn't answer at boot)
    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in))
        if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER && lv_indev_get_read_cb(in)) { p_touch = in; break; }
    if (p_touch) { p_read = lv_indev_get_read_cb(p_touch); lv_indev_set_read_cb(p_touch, read_wrap); p_can_off = true; }
    watch_init();
    p_attn_seen = s_attn_n;
    lv_display_trigger_activity(NULL);
    lv_timer_create(power_tick, 250, NULL);
}
