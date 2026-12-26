// Area desk pop-up: weather alerts, earthquakes, wildfires and space weather around the console.
#include "ui_int.h"
#include "area.h"
#include <time.h>

static lv_obj_t *a_ov, *a_sub, *a_sw, *a_card[4], *a_body[4], *a_head[4];
static uint32_t a_seen = (uint32_t)-1;

static void when(char *o, size_t n, int64_t t, bool future) {            // "14:05" today, else "Dec 18 14:05"
    if (t <= 0) { snprintf(o, n, "-"); return; }
    time_t tt = (time_t)t, now = time(NULL); struct tm a, b; localtime_r(&tt, &a); localtime_r(&now, &b);
    if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) prefs_time(o, n, future ? "until %H:%M" : "%H:%M", &a);
    else prefs_time(o, n, future ? "until %b %d %H:%M" : "%b %d %H:%M", &a);
}
static void fill(void) {
    ar_status_t st; area_get_status(&st);
    if (st.on != lv_obj_has_state(a_sw, LV_STATE_CHECKED)) { if (st.on) lv_obj_add_state(a_sw, LV_STATE_CHECKED); else lv_obj_remove_state(a_sw, LV_STATE_CHECKED); }
    static ar_snap_t s; bool have = area_get(&s);
    char b[160], t[32];
    if (!st.on) snprintf(b, sizeof b, "Off. Turn on to check the area every 10 minutes over Wi-Fi.");
    else if (!st.wifi) snprintf(b, sizeof b, "Needs Wi-Fi.");
    else if (st.busy) snprintf(b, sizeof b, "Updating...");
    else if (!have) snprintf(b, sizeof b, "First update shortly after Wi-Fi joins.%s%s", st.err[0] ? " " : "", st.err);
    else { when(t, sizeof t, s.updated, false); snprintf(b, sizeof b, "Near %.1f, %.1f (%s) \xC2\xB7 updated %s%s%s", s.lat, s.lon, st.where, t, st.err[0] ? " \xC2\xB7 " : "", st.err); }
    set_text_if(a_sub, b);
    if (!have) { for (int i = 0; i < 4; i++) set_text_if(a_body[i], ""); return; }
    // weather alerts
    char o[900]; size_t k = 0; o[0] = 0;
    if (!s.al_ok) snprintf(o, sizeof o, "Not available (US only).");
    else if (!s.al_n) snprintf(o, sizeof o, "No active alerts.");
    else for (int i = 0; i < s.al_n && i < 4; i++) {
        when(t, sizeof t, s.al[i].ends, true);
        static const char *SV[5] = { "", "minor", "moderate", "SEVERE", "EXTREME" };
        k += (size_t)snprintf(o + k, sizeof o - k, "%s%s  %s %s", i ? "\n" : "", s.al[i].event, SV[s.al[i].sev], s.al[i].ends ? t : "");
        if (k >= sizeof o) break;
    }
    set_text_if(a_body[0], o);
    int worst = 0; for (int i = 0; i < s.al_n; i++) if (s.al[i].sev > worst) worst = s.al[i].sev;
    lv_obj_set_style_border_color(a_card[0], worst >= AR_SEV_SEVERE ? C_BAD : worst == AR_SEV_MODERATE ? C_WARN : C_LINE, 0);
    // earthquakes
    k = 0; o[0] = 0;
    if (!s.q_ok) snprintf(o, sizeof o, "Not available.");
    else if (!s.q_n) snprintf(o, sizeof o, "None M2.5+ within 300 km in 24 h.");
    else for (int i = 0; i < s.q_n && i < 5; i++) {
        when(t, sizeof t, s.q[i].t, false);
        k += (size_t)snprintf(o + k, sizeof o - k, "%sM%.1f  %s  %.0f km away  %s", i ? "\n" : "", s.q[i].mag, t, s.q[i].km, s.q[i].place);
        if (k >= sizeof o) break;
    }
    set_text_if(a_body[1], o);
    // wildfires
    k = 0; o[0] = 0;
    if (!s.f_ok) snprintf(o, sizeof o, "Not available (US only).");
    else if (!s.f_n) snprintf(o, sizeof o, "No active wildfires within about 150 km.");
    else for (int i = 0; i < s.f_n && i < 5; i++) {
        char ac[24], ct[24];
        if (s.f[i].acres >= 0) snprintf(ac, sizeof ac, "%.0f acres", s.f[i].acres); else snprintf(ac, sizeof ac, "size unknown");
        if (s.f[i].pct >= 0) snprintf(ct, sizeof ct, "%d%% contained", s.f[i].pct); else ct[0] = 0;
        k += (size_t)snprintf(o + k, sizeof o - k, "%s%s  %s  %.0f km  %s", i ? "\n" : "", s.f[i].name, ac, s.f[i].km, ct);
        if (k >= sizeof o) break;
    }
    set_text_if(a_body[2], o);
    // space weather
    if (!s.kp_ok) snprintf(o, sizeof o, "Not available.");
    else {
        int g = ar_g(s.kp), gm = ar_g(s.kp_max24);
        char gs[12] = ""; if (g) snprintf(gs, sizeof gs, " \xC2\xB7 G%d", g);
        snprintf(o, sizeof o, "Kp %.1f now%s, highest %.1f in 24 h%s\n%s", s.kp, gs, s.kp_max24, gm ? " (storm)" : "",
                 g >= 2 ? "Geomagnetic storm: HF propagation degraded, GPS can wander. LoRa on 900 MHz is hardly affected." :
                 g == 1 ? "Minor storm: HF may be noisy at high latitudes. No effect on the mesh." :
                          "Quiet. No effect on the mesh.");
    }
    set_text_if(a_body[3], o);
}
void area_tick(void) {
    if (!a_ov || lv_obj_has_flag(a_ov, LV_OBJ_FLAG_HIDDEN)) return;
    static uint32_t sec; sec++;
    uint32_t v = area_version();
    if (v != a_seen || sec % 2 == 0) { a_seen = v; fill(); }
}
void area_open(void) {
    a_seen = (uint32_t)-1;
    lv_obj_remove_flag(a_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(a_ov, -1);
    fill();
}
void area_build(lv_obj_t *scr) {
    a_ov = lv_obj_create(scr);
    lv_obj_set_size(a_ov, 1024, 600); lv_obj_set_pos(a_ov, 0, 0);
    lv_obj_set_style_bg_color(a_ov, C_BG, 0); lv_obj_set_style_border_width(a_ov, 0, 0); lv_obj_set_style_radius(a_ov, 0, 0);
    lv_obj_remove_flag(a_ov, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_style_pad_all(a_ov, 0, 0);
    text(a_ov, &hx_ox24, C_ACC, 20, 14, "Area desk");
    a_sub = text(a_ov, &hx_f14, C_DIM, 20, 52, ""); one_line(a_sub, 984);
    a_sw = lv_switch_create(a_ov); lv_obj_set_pos(a_sw, 580, 21); lv_obj_set_size(a_sw, 64, 34); lv_obj_set_ext_click_area(a_sw, 6);
    lv_obj_add_event_cb(a_sw, [](lv_event_t *) { bool on = lv_obj_has_state(a_sw, LV_STATE_CHECKED); area_set_on(on); toast(on ? "Area desk on: updating" : "Area desk off: no requests"); fill(); }, LV_EVENT_VALUE_CHANGED, NULL);
    button(a_ov, 676, 14, 150, 48, LV_SYMBOL_REFRESH " Refresh", [](lv_event_t *) {
        int r = area_refresh(); char b[64];
        if (r == 0) snprintf(b, sizeof b, "Updating..."); else if (r < 0) snprintf(b, sizeof b, "Turn the area desk on first"); else snprintf(b, sizeof b, "Try again in %d s", r);
        toast(b); fill(); }, NULL, false);
    button(a_ov, 852, 14, 152, 48, "Close", [](lv_event_t *) { lv_obj_add_flag(a_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);
    static const char *T[4] = { "WEATHER ALERTS \xC2\xB7 NWS", "EARTHQUAKES \xC2\xB7 USGS \xC2\xB7 24 H, 300 KM", "WILDFIRES \xC2\xB7 NIFC", "SPACE WEATHER \xC2\xB7 NOAA SWPC" };
    for (int i = 0; i < 4; i++) {
        lv_obj_t *c = box(a_ov, 20 + (i % 2) * 497, 80 + (i / 2) * 244, 487, 234, C_CARD);
        a_card[i] = c; lv_obj_set_style_border_width(c, 1, 0);
        a_head[i] = hud_label(c, 0, 0, T[i]);
        a_body[i] = text(c, &hx_f16, C_TEXT, 0, 26, "");
        lv_obj_set_width(a_body[i], 452); lv_label_set_long_mode(a_body[i], LV_LABEL_LONG_MODE_WRAP);
    }
    lv_obj_t *n = text(a_ov, &hx_f14, C_MUTE, 20, 570, "Sources: NWS, USGS, NIFC WFIGS, NOAA SWPC \xC2\xB7 your location is sent rounded to about 11 km \xC2\xB7 nothing goes on the mesh");
    one_line(n, 984);
    lv_obj_add_flag(a_ov, LV_OBJ_FLAG_HIDDEN);
}
