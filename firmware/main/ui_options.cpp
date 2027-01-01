// Options page (Settings > Theme card > Options): the choices Hoptics Scope has too (units, clock, animations, map
// pictures, chime, Verified mark). Each applies at once and is saved. LVGL task only.
#include "ui_int.h"
#include "prefs.h"

enum { O_DIST, O_CLOCK, O_ANIM, O_MAPS, O_RMAP, O_CHIME, O_VFY, O_VFYN, O_N };
typedef struct { const char *name, *note; const char *c[4]; } opt_t;
static const opt_t OPT[O_N] = {
    { "Distance",            "every page, and the radar's rings",                   { "Miles", "Kilometres" } },
    { "Clock",               "the time zone is under Settings > Clock",             { "12-hour", "24-hour" } },
    { "Animations",          "Reduced: no radar sweep, and a still start-up picture",             { "On", "Reduced" } },
    { "Map pictures",        "Saved only: nothing new is downloaded",               { "Download", "Saved only" } },
    { "Map in Reach",        "behind the routes, in the theme's colours",           { "Show", "Hide" } },
    { "Message chime",       "Direct: only messages sent to you. Off is for alerts too",               { "All", "Direct", "Off" } },
    { "Verified mark",       "on messages you sent; needs a server on Region",      { "On", "Off" } },
    { "Observers needed",    "your own nodes don't count",                          { "1", "2", "3", "5" } },
};
static const uint8_t VN[4] = {1, 2, 3, 5};
static lv_obj_t *o_ov, *o_b[O_N][4];

static int cur(int i) {
    const hx_prefs_t *p = prefs();
    switch (i) {
    case O_DIST: return p->km; case O_CLOCK: return p->h12 ? 0 : 1; case O_ANIM: return p->calm; case O_MAPS: return p->maps ? 0 : 1;
    case O_RMAP: return p->rmap ? 0 : 1; case O_CHIME: return !s_sound ? 2 : p->dm_only; case O_VFY: return p->verify ? 0 : 1;
    default: for (int k = 0; k < 4; k++) if (VN[k] == p->verify_n) return k; return 1;
    }
}
static void marks(void) {
    for (int i = 0; i < O_N; i++) for (int k = 0; k < 4 && OPT[i].c[k]; k++) {
        bool on = k == cur(i); lv_obj_t *b = o_b[i][k];
        lv_obj_set_style_bg_color(b, on ? C_ACC : C_CARD, 0); lv_obj_set_style_border_color(b, on ? C_ACC : C_LINE, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(b, 0), on ? C_ON_ACC : C_SOFT, 0);
        if (i == O_VFYN) lv_obj_set_style_opa(b, prefs()->verify ? LV_OPA_COVER : LV_OPA_50, 0);
    }
}
static void pick_cb(lv_event_t *e) {
    int v = (int)(intptr_t)lv_event_get_user_data(e), i = v >> 4, k = v & 15;
    hx_prefs_t *p = prefs_mut();
    switch (i) {
    case O_DIST: prefs_save("ukm", &p->km, (uint8_t)k); break;
    case O_CLOCK: prefs_save("h12", &p->h12, k == 0); break;
    case O_ANIM: prefs_save("calm", &p->calm, (uint8_t)k); break;
    case O_MAPS: prefs_save("mapdl", &p->maps, k == 0); break;
    case O_RMAP: prefs_save("rmap", &p->rmap, k == 0); break;
    case O_CHIME: sound_set(k != 2); if (k != 2) { prefs_save("snddm", &p->dm_only, (uint8_t)k); } settings_sound_sync(); break;
    case O_VFY: prefs_save("vfy", &p->verify, k == 0); break;
    case O_VFYN: prefs_save("vfyn", &p->verify_n, VN[k & 3]); break;
    }
    marks();
}
static void build(void) {
    o_ov = lv_obj_create(lv_screen_active());
    lv_obj_set_size(o_ov, 1024, 600); lv_obj_set_pos(o_ov, 0, 0);
    lv_obj_set_style_bg_color(o_ov, C_BG, 0); lv_obj_set_style_border_width(o_ov, 0, 0); lv_obj_set_style_radius(o_ov, 0, 0);
    lv_obj_set_style_pad_all(o_ov, 0, 0); lv_obj_remove_flag(o_ov, LV_OBJ_FLAG_SCROLLABLE);
    text(o_ov, &hx_ox24, C_ACC, 20, 14, "OPTIONS");
    text(o_ov, &hx_f14, C_DIM, 20, 48, "Each choice applies at once and is saved on this console.");
    button(o_ov, 852, 14, 152, 48, "Close", [](lv_event_t *) { lv_obj_add_flag(o_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);
    static const struct { const char *t; int x, y, h, from, n; } CARD[3] = {
        { "UNITS AND LOOK", 20, 80, 250, O_DIST, 3 }, { "MAPS", 20, 340, 178, O_MAPS, 2 }, { "CHAT", 518, 80, 250, O_CHIME, 3 } };
    for (const auto &c : CARD) {
        lv_obj_t *k = hud_card(o_ov, c.x, c.y, 486, c.h, c.t, true);
        for (int r = 0; r < c.n; r++) {
            int i = c.from + r, y = 30 + r * 70, n = 0; while (n < 4 && OPT[i].c[n]) n++;
            text(k, &hx_f16, C_TEXT, 0, y, OPT[i].name);
            lv_obj_t *nt = text(k, &hx_f14, C_DIM, 0, y + 22, OPT[i].note); lv_obj_set_width(nt, 200); lv_label_set_long_mode(nt, LV_LABEL_LONG_MODE_WRAP);
            int w = (250 - (n - 1) * 6) / n;
            for (int q = 0; q < n; q++) {
                lv_obj_t *b = o_b[i][q] = button(k, 212 + q * (w + 6), y, w, 46, OPT[i].c[q], pick_cb, (void *)(intptr_t)(i << 4 | q), false);
                lv_obj_set_style_text_font(lv_obj_get_child(b, 0), n == 3 ? &hx_f14 : &hx_f16, 0); lv_obj_set_style_pad_all(b, 0, 0);
            }
        }
    }
    lv_obj_t *w = hud_card(o_ov, 518, 340, 486, 178, "WHAT THE MARK MEANS", true);
    lv_obj_t *t = text(w, &hx_f14, C_SOFT, 0, 30, "A message you sent gets \"Verified\" once enough different observers on your Region page's server reported hearing it. "
                       "The console asks that server about each message for 15 minutes, five times at most. It never sends anything on the mesh.\n\n"
                       "Not verified doesn't mean lost: only observers report, and most nodes aren't one.");
    lv_obj_set_width(t, 462); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    text(o_ov, &hx_f14, C_MUTE, 20, 536, "Colours are under Settings > Theme. Brightness, sleep and night dim are under Settings > Display.");
}
void options_open(void) {
    if (!o_ov) build();
    marks();
    lv_obj_remove_flag(o_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(o_ov, -1);
}
