// Hoptics P4 UI simulator: runs the real UI code (ui*.cpp, theme, fonts, map) on the host against LVGL with a
// headless 1024x600 RGB565 display, fake node data (sim_data.cpp) and a scripted touch screen.
//   hx_sim --theme N --out DIR --script FILE
// Script language: see README.md. Exit code 1 if any "expect" line failed or the script had an error.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <time.h>
#include <string>
#include <vector>
#include <zlib.h>
#include "lvgl.h"
#include "src/core/lv_obj_class_private.h"   // LVGL 9.2+: the class struct (name) is private
#include "ui.h"
#include "hw.h"
#include "ui_int.h"
#include "theme.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sim.h"
#include "tz.h"
#include "ui_fieldtest.h"

#define W 1024
#define H 600
static uint16_t s_fb[W * H];                       // what the panel shows
static uint8_t s_draw[2][W * 100 * 2];             // partial render buffers, like the device (1/6 screen)
static lv_point_t s_pt; static bool s_down;        // scripted finger
static int s_fail, s_theme;
static std::string s_out;
extern "C" uint8_t sim_backlight(void);

static uint32_t tick_cb(void) { return (uint32_t)g_sim_ms; }
static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
    int w = lv_area_get_width(a);
    for (int y = a->y1; y <= a->y2; y++) memcpy(&s_fb[y * W + a->x1], px + (size_t)(y - a->y1) * w * 2, (size_t)w * 2);
    lv_display_flush_ready(d);
}
static void read_cb(lv_indev_t *, lv_indev_data_t *d) { d->point = s_pt; d->state = s_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED; }

// Advance simulated time in 5 ms steps (the device's LVGL task wakes about this often).
static void run_ms(uint32_t ms) { for (uint32_t t = 0; t < ms; t += 5) { g_sim_ms += 5; lv_timer_handler(); sim_task_run(); } }

// ---- PNG (zlib, filter 0) ----
static void be32(std::vector<uint8_t> &v, uint32_t x) { for (int s = 24; s >= 0; s -= 8) v.push_back((uint8_t)(x >> s)); }
static void chunk(FILE *f, const char *type, const std::vector<uint8_t> &data) {
    std::vector<uint8_t> b; be32(b, (uint32_t)data.size()); b.insert(b.end(), type, type + 4); b.insert(b.end(), data.begin(), data.end());
    uint32_t crc = (uint32_t)crc32(0, b.data() + 4, (uInt)(b.size() - 4)); be32(b, crc);
    fwrite(b.data(), 1, b.size(), f);
}
static bool write_png(const char *path) {
    std::vector<uint8_t> raw; raw.reserve((size_t)H * (W * 3 + 1));
    uint8_t dim = sim_backlight();                 // show the backlight level in the picture (0 = black panel)
    for (int y = 0; y < H; y++) {
        raw.push_back(0);
        for (int x = 0; x < W; x++) {
            uint16_t c = s_fb[y * W + x];
            uint32_t r = ((c >> 11) & 31) * 255 / 31, g = ((c >> 5) & 63) * 255 / 63, b = (c & 31) * 255 / 31;
            if (dim < 100) { r = r * dim / 100; g = g * dim / 100; b = b * dim / 100; }
            raw.push_back((uint8_t)r); raw.push_back((uint8_t)g); raw.push_back((uint8_t)b);
        }
    }
    uLongf zn = compressBound((uLong)raw.size()); std::vector<uint8_t> z(zn);
    if (compress2(z.data(), &zn, raw.data(), (uLong)raw.size(), 6) != Z_OK) return false;
    z.resize(zn);
    FILE *f = fopen(path, "wb"); if (!f) return false;
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10}; fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ih; be32(ih, W); be32(ih, H); ih.push_back(8); ih.push_back(2); ih.push_back(0); ih.push_back(0); ih.push_back(0);
    chunk(f, "IHDR", ih); chunk(f, "IDAT", z); chunk(f, "IEND", {});
    return fclose(f) == 0;
}

// ---- describing what a tap hit ----
static const char *first_text(lv_obj_t *o, int depth) {
    if (lv_obj_check_type(o, &lv_label_class)) { const char *t = lv_label_get_text(o); if (t && t[0]) return t; }
    if (depth > 3) return NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) { const char *t = first_text(lv_obj_get_child(o, (int32_t)i), depth + 1); if (t) return t; }
    return NULL;
}
static void describe(char *out, size_t n, lv_obj_t *o) {
    if (!o) { snprintf(out, n, "(nothing clickable)"); return; }
    lv_area_t a; lv_obj_get_coords(o, &a);
    const char *t = first_text(o, 0);
    char tt[48] = ""; if (t) { snprintf(tt, sizeof tt, "%s", t); for (char *p = tt; *p; p++) if (*p == '\n') *p = ' '; }
    snprintf(out, n, "%s \"%s\" at %d,%d %dx%d", lv_obj_get_class(o)->name ? lv_obj_get_class(o)->name : "obj", tt,
             (int)a.x1, (int)a.y1, (int)lv_area_get_width(&a), (int)lv_area_get_height(&a));
}
static int s_clicks;
static void indev_ev(lv_event_t *e) {
    char d[160]; describe(d, sizeof d, (lv_obj_t *)lv_event_get_param(e));
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) { s_clicks++; printf("  CLICKED %s\n", d); }
    else if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) printf("  LONG_PRESSED %s\n", d);
}

// Print every visible object under a point (top-most last), with size and label text: for layout debugging.
static void inspect_tree(lv_obj_t *o, const lv_point_t *p, int depth) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    lv_area_t a; lv_obj_get_coords(o, &a);
    if (p->x < a.x1 || p->x > a.x2 || p->y < a.y1 || p->y > a.y2) return;
    const char *t = lv_obj_check_type(o, &lv_label_class) ? lv_label_get_text(o) : "";
    printf("  %*s%s %d,%d %dx%d%s%s%s%s\n", depth * 2, "", lv_obj_get_class(o)->name ? lv_obj_get_class(o)->name : "obj", (int)a.x1, (int)a.y1,
           (int)lv_area_get_width(&a), (int)lv_area_get_height(&a), t[0] ? " \"" : "", t, t[0] ? "\"" : "",
           lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) ? " [scrollable]" : "");
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) inspect_tree(lv_obj_get_child(o, (int32_t)i), p, depth + 1);
}
// Every object on the screen and the top layer: repeated open/close or redraws must not make this grow.
static uint32_t count_objs(lv_obj_t *o) { uint32_t n = 1; for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) n += count_objs(lv_obj_get_child(o, (int32_t)i)); return n; }
static uint32_t s_objmark;
static void inspect_at(int x, int y) {
    lv_point_t p = {x, y};
    inspect_tree(lv_screen_active(), &p, 0); inspect_tree(lv_layer_top(), &p, 0);
}

static const char *PAGES[P_COUNT] = {"home", "map", "chasqui", "fleet", "chats", "region", "radio", "alerts", "settings"};
static int page_by_name(const char *s) { for (int i = 0; i < P_COUNT; i++) if (!strcmp(s, PAGES[i])) return i; return atoi(s) >= 0 && isdigit((unsigned char)s[0]) ? atoi(s) : -1; }
static bool toast_visible(void) { return s_toast && !lv_obj_has_flag(s_toast, LV_OBJ_FLAG_HIDDEN); }

static void shot(const char *name) {
    run_ms(20); lv_refr_now(NULL);
    char p[512]; snprintf(p, sizeof p, "%s/t%d_%s.png", s_out.c_str(), s_theme, name);
    if (!write_png(p)) { printf("ERROR: cannot write %s\n", p); s_fail++; } else printf("  shot %s\n", p);
}
static bool s_last_tap_clicked;
static void tap(int x, int y, uint32_t hold) {
    s_pt.x = x; s_pt.y = y; s_down = true; int before = s_clicks;
    run_ms(hold); s_down = false; run_ms(300);
    s_last_tap_clicked = s_clicks != before;
    if (!s_last_tap_clicked) printf("  (tap %d,%d: no click)\n", x, y);
}
// Close whatever pop-up is open: message boxes are deleted (like Cancel), other top-layer pop-ups get a tap in the
// top-left corner, outside their card (how a user dismisses the packet details / trace / nearby views).
static lv_obj_t *find_label(lv_obj_t *o, const char *needle) {     // first visible label containing needle
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), needle)) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) { lv_obj_t *r = find_label(lv_obj_get_child(o, (int32_t)i), needle); if (r) return r; }
    return NULL;
}
static bool full_screen_shown(lv_obj_t *o) {
    if (!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false;
    lv_area_t a; lv_obj_get_coords(o, &a); return a.x1 == 0 && a.y1 == 0 && lv_area_get_width(&a) == W && lv_area_get_height(&a) == H;
}
// Close whatever pop-up is open: message boxes are deleted (like Cancel), other pop-ups get a tap in the top-left
// corner, outside their card (how a user dismisses the packet details / trace / nearby / repeater stats views);
// views that swallow that tap or leave it to the top bar (field test) get their Close button tapped.
static void close_popups(void) {
    lv_obj_t *top = lv_layer_top();
    for (int i = (int)lv_obj_get_child_count(top) - 1; i >= 0; i--) {
        lv_obj_t *o = lv_obj_get_child(top, i);
        if (lv_obj_check_type(o, &lv_msgbox_backdrop_class)) { lv_obj_delete(o); continue; }
    }
    for (int pass = 0; pass < 3; pass++) {
        lv_obj_t *open = NULL;
        for (uint32_t i = 0; i < lv_obj_get_child_count(top); i++)
            if (!lv_obj_has_flag(lv_obj_get_child(top, (int32_t)i), LV_OBJ_FLAG_HIDDEN)) open = lv_obj_get_child(top, (int32_t)i);
        lv_obj_t *scr = lv_screen_active(); int n = (int)lv_obj_get_child_count(scr);
        if (!open && n && full_screen_shown(lv_obj_get_child(scr, n - 1))) open = lv_obj_get_child(scr, n - 1);
        if (!open) break;
        lv_obj_t *cl = open && !lv_obj_has_flag(open, LV_OBJ_FLAG_HIDDEN) && lv_obj_has_flag(open, LV_OBJ_FLAG_CLICKABLE) ? find_label(open, "Close") : NULL;
        if (cl) { lv_area_t a; lv_obj_get_coords(lv_obj_get_parent(cl), &a); tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 60); }
        else tap(3, 3, 60);
    }
    run_ms(100);
}

static void sim_confirm_yes(void) { sim_note("confirm: user pressed the action button"); }

static bool run_line(char *line, int ln) {
    char *c = strchr(line, '#'); if (c) *c = 0;
    char cmd[32] = "", a1[256] = "", a2[256] = ""; int x, y, x2, y2, ms;
    if (sscanf(line, "%31s", cmd) != 1) return true;
    printf("> %s", line); if (!strchr(line, '\n')) printf("\n");
    const char *rest = line + strspn(line, " \t"); rest += strlen(cmd); rest += strspn(rest, " \t");
    std::string r(rest); while (!r.empty() && (r.back() == '\n' || r.back() == '\r' || r.back() == ' ')) r.pop_back();
    if (!strcmp(cmd, "page")) {
        int p = page_by_name(r.c_str()); if (p < 0 || p >= P_COUNT) { printf("ERROR line %d: unknown page '%s'\n", ln, r.c_str()); return false; }
        show_page(p); run_ms(600);
    } else if (!strcmp(cmd, "wait")) { run_ms((uint32_t)atoi(rest));
    } else if (!strcmp(cmd, "shot")) { shot(r.c_str());
    } else if (!strcmp(cmd, "tap") && sscanf(rest, "%d %d", &x, &y) == 2) { tap(x, y, 80);
    } else if (!strcmp(cmd, "longpress") && sscanf(rest, "%d %d", &x, &y) == 2) { tap(x, y, 1500);
    } else if (!strcmp(cmd, "press") && sscanf(rest, "%d %d", &x, &y) == 2) { s_pt.x = x; s_pt.y = y; s_down = true; run_ms(120);
    } else if (!strcmp(cmd, "release")) { s_down = false; run_ms(300);
    } else if (!strcmp(cmd, "drag") && sscanf(rest, "%d %d %d %d", &x, &y, &x2, &y2) == 4) {
        ms = 300; s_pt.x = x; s_pt.y = y; s_down = true; run_ms(40);
        for (int t = 0; t <= ms; t += 10) { s_pt.x = x + (x2 - x) * t / ms; s_pt.y = y + (y2 - y) * t / ms; run_ms(10); }
        s_down = false; run_ms(600);
    } else if (!strcmp(cmd, "reach")) {
        const hx_pkt_t *p = sim_packet(atoi(rest)); if (!p) { printf("ERROR line %d: no packet %s\n", ln, rest); return false; }
        hx_pkt_t cp = *p; ui_reach_open_pkt(&cp); run_ms(400);
    } else if (!strcmp(cmd, "trace")) {
        int i = sim_contact_find(r.c_str()); if (i < 0) { printf("ERROR line %d: no contact '%s'\n", ln, r.c_str()); return false; }
        uint8_t pub[6]; memcpy(pub, sim_contact(i)->pub, 6); ui_trace_contact(pub); run_ms(400);
    } else if (!strcmp(cmd, "repstat")) {
        int i = sim_contact_find(r.c_str()); if (i < 0) { printf("ERROR line %d: no contact '%s'\n", ln, r.c_str()); return false; }
        ui_repstat_open(sim_contact(i)->pub, sim_contact(i)->name); run_ms(400);
    } else if (!strcmp(cmd, "fieldtest")) { ft_ui_open(); run_ms(400);
    } else if (!strcmp(cmd, "reachpg")) { reachpg_open(atoi(rest)); run_ms(400);
    } else if (!strcmp(cmd, "reachfollow")) {                        // "Follow in Reach" for the N-th newest packet
        const hx_pkt_t *p = sim_packet(atoi(rest)); if (!p) { printf("ERROR line %d: no packet %s\n", ln, rest); return false; }
        hx_pkt_t cp = *p; reachpg_follow_pkt(&cp); run_ms(400);
    } else if (!strcmp(cmd, "heardadv") && sscanf(rest, "%255s %d %255s", a1, &x, a2) >= 2) {   // heardadv NAME HOPS [other]
        int i = sim_contact_find(a1); if (i < 0) { printf("ERROR line %d: no contact '%s'\n", ln, a1); return false; }
        sim_heard_advert(i, x, !strcmp(a2, "other")); run_ms(600);
    } else if (!strcmp(cmd, "nearby")) { ui_discover_open(); run_ms(400);
    } else if (!strcmp(cmd, "confirm")) {
        confirm("Restart now?", "The console restarts to apply the new theme. Messages and contacts are kept.", "Restart", sim_confirm_yes); run_ms(400);
    } else if (!strcmp(cmd, "type")) {                                // text into the field the keyboard is typing in
        lv_obj_t *ta = s_kb ? lv_keyboard_get_textarea(s_kb) : NULL;
        if (!ta) { printf("ERROR line %d: no text field is open (tap one first)\n", ln); return false; }
        std::string tx(rest); while (!tx.empty() && (tx.back() == '\n' || tx.back() == '\r')) tx.pop_back();
        lv_textarea_set_text(ta, tx.c_str()); run_ms(100);
    } else if (!strcmp(cmd, "dconfirm")) {
        confirm_danger("Forget password?", "The saved password for this repeater is removed from this console.", "Forget", sim_confirm_yes); run_ms(400);
    } else if (!strcmp(cmd, "close")) { close_popups();
    } else if (!strcmp(cmd, "opendm")) {                              // open the DM conversation with a contact
        int i = sim_contact_find(r.c_str()); if (i < 0) { printf("ERROR line %d: no contact '%s'\n", ln, r.c_str()); return false; }
        ui_open_dm(sim_contact(i)->pub, sim_contact(i)->name); run_ms(400);
    } else if (!strcmp(cmd, "expect_unread") && sscanf(rest, "%d", &x) == 1) {
        int u = chat_unread_total(); bool ok = u == x;
        printf("  %s: %d unread conversations (expected %d)\n", ok ? "PASS" : "FAIL", u, x); if (!ok) s_fail++;
    } else if (!strcmp(cmd, "msg") && sscanf(rest, "%255s %255s", a1, a2) == 2) {
        const char *t = strstr(rest, a2) + strlen(a2); t += strspn(t, " \t");
        std::string tx(t); while (!tx.empty() && (tx.back() == '\n' || tx.back() == '\r')) tx.pop_back();
        if (!strcmp(a1, "team")) sim_team_msg(a2, tx.c_str()); else sim_inject_msg(!strcmp(a1, "dm"), a2, tx.c_str());
        run_ms(300);
    } else if (!strcmp(cmd, "set") && sscanf(rest, "%255s %d", a1, &x) == 2) {
        if (!strcmp(a1, "gps")) g_knobs.gps_fix = x; else if (!strcmp(a1, "clock")) g_knobs.clock_set = x;
        else if (!strcmp(a1, "wifi")) g_knobs.wifi = x; else if (!strcmp(a1, "ota")) g_knobs.ota_state = x;
        else if (!strcmp(a1, "named")) g_knobs.named = x;
        else if (!strcmp(a1, "ft")) g_knobs.ft = x; else if (!strcmp(a1, "rs")) g_knobs.rs = x;
        else if (!strcmp(a1, "busy")) g_knobs.busy = x;
        else if (!strcmp(a1, "rx")) g_knobs.rx = x; else if (!strcmp(a1, "rxsent")) g_knobs.rxsent = x;
        else if (!strcmp(a1, "rxlate")) g_knobs.rxlate = x;
        else { printf("ERROR line %d: unknown knob '%s'\n", ln, a1); return false; }
        run_ms(300);
    } else if (!strcmp(cmd, "rxbump")) { sim_reach_bump(); run_ms(600);
    } else if (!strcmp(cmd, "expect_asks")) {                        // expect_asks KIND LO HI: server asks since the last check
        int k = 0, lo = 0, hi = 0; sscanf(r.c_str(), "%d %d %d", &k, &lo, &hi);
        int n = sim_reach_asks(k); bool ok = n >= lo && n <= hi;
        printf("  %s: %d asks of kind %d (want %d..%d)\n", ok ? "PASS" : "FAIL", n, k, lo, hi); if (!ok) s_fail++;
    } else if (!strcmp(cmd, "expect_toast")) {
        bool ok = toast_visible() && strstr(lv_label_get_text(s_toast), r.c_str());
        printf("  %s: toast contains \"%s\" (toast: \"%s\")\n", ok ? "PASS" : "FAIL", r.c_str(), toast_visible() ? lv_label_get_text(s_toast) : "(none)");
        if (!ok) s_fail++;
    } else if (!strcmp(cmd, "expect_text") || !strcmp(cmd, "expect_no_text")) {
        bool want = !strcmp(cmd, "expect_text");
        lv_obj_t *hit = find_label(lv_layer_top(), r.c_str()); if (!hit) hit = find_label(lv_screen_active(), r.c_str());
        bool ok = (hit != NULL) == want;
        printf("  %s: %s \"%s\" on screen\n", ok ? "PASS" : "FAIL", hit ? "found" : "did not find", r.c_str()); if (!ok) s_fail++;
    } else if (!strcmp(cmd, "expect_page")) {
        int p = page_by_name(r.c_str()); bool ok = p == s_page;
        printf("  %s: page is %s (now %s)\n", ok ? "PASS" : "FAIL", r.c_str(), PAGES[s_page]); if (!ok) s_fail++;
    } else if (!strcmp(cmd, "expect_clicks") && sscanf(rest, "%d", &x) == 1) {
        bool ok = s_clicks == x; printf("  %s: %d clicks so far (expected %d)\n", ok ? "PASS" : "FAIL", s_clicks, x); if (!ok) s_fail++;
    } else if (!strcmp(cmd, "expect_tap")) {
        bool want = r == "click", ok = (r == "click" || r == "noclick") && s_last_tap_clicked == want;
        printf("  %s: last tap %s (expected %s)\n", ok ? "PASS" : "FAIL", s_last_tap_clicked ? "clicked" : "did not click", r.c_str()); if (!ok) s_fail++;
    } else if (!strcmp(cmd, "expect_backlight") && sscanf(rest, "%d", &x) == 1) {
        bool ok = sim_backlight() == x; printf("  %s: backlight %u (expected %d)\n", ok ? "PASS" : "FAIL", sim_backlight(), x); if (!ok) s_fail++;
    } else if (!strcmp(cmd, "objmark")) { s_objmark = count_objs(lv_screen_active()) + count_objs(lv_layer_top()); printf("  objects: %u\n", (unsigned)s_objmark);
    } else if (!strcmp(cmd, "expect_objs_same")) {
        uint32_t n = count_objs(lv_screen_active()) + count_objs(lv_layer_top()); bool ok = n == s_objmark;
        printf("  %s: %u objects (marked %u)\n", ok ? "PASS" : "FAIL", (unsigned)n, (unsigned)s_objmark); if (!ok) s_fail++;
    } else if (!strcmp(cmd, "inspect") && sscanf(rest, "%d %d", &x, &y) == 2) {
        inspect_at(x, y);
    } else if (!strcmp(cmd, "othertrace")) {                       // a trace someone else started (the field test)
        uint8_t p[2] = {0xAB, 0xCD}; hx_cmd_trace(p, 1, 2); run_ms(100);
    } else if (!strcmp(cmd, "toast")) { toast(r.c_str()); run_ms(100);
    } else if (!strcmp(cmd, "echo")) { printf("  %s\n", r.c_str());
    } else { printf("ERROR line %d: cannot read '%s'\n", ln, line); return false; }
    return true;
}

int main(int argc, char **argv) {
    const char *script = NULL; s_out = ".";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--theme") && i + 1 < argc) s_theme = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) s_out = argv[++i];
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) script = argv[++i];
        else { fprintf(stderr, "usage: %s --theme N --out DIR --script FILE\n", argv[0]); return 2; }
    }
    sim_nvs_set_u8("hxui", "theme2", (uint8_t)s_theme);
    tz_boot();                                                   // the firmware's own clock zone code
    sim_data_init();

    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(d, s_draw[0], s_draw[1], sizeof s_draw[0], LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush_cb);
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(in, read_cb); lv_indev_set_display(in, d);
    lv_indev_add_event_cb(in, indev_ev, LV_EVENT_CLICKED, NULL);
    lv_indev_add_event_cb(in, indev_ev, LV_EVENT_LONG_PRESSED, NULL);

    printf("== theme %d: %s\n", s_theme, hx_theme_at(s_theme)->name);
    ui_start();
    hw_backlight(ui_saved_brightness());                          // like app_main
    run_ms(70000);                                                // a minute of traffic so rates and strips have data

    FILE *f = script ? fopen(script, "r") : NULL;
    if (!f) { fprintf(stderr, "cannot open script %s\n", script ? script : "(none)"); return 2; }
    char line[1024]; int ln = 0;
    while (fgets(line, sizeof line, f)) { ln++; if (!run_line(line, ln)) s_fail++; }
    fclose(f);
    printf("== theme %d done: %d failure(s)\n", s_theme, s_fail);
    return s_fail ? 1 : 0;
}
