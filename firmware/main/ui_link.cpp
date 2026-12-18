// Hoptics Link pop-up (Settings > About > Link): your Hoptics boards on the same Wi-Fi, one card each, plus
// Find and Pair. Everything shown comes from link.cpp; text from boards is cleaned there (link_clean).
#include <string.h>
#include <stdio.h>
#include "link.h"
#include "fonts.h"
#include "ui_int.h"

#define CW 320
#define CH 214
#define NM 6                                                       // metric slots per card
typedef struct { lv_obj_t *card, *name, *chip, *sub, *ml[NM], *mv[NM], *foot, *forget; char id[13]; } lcard_t;
static lv_obj_t *l_ov, *l_find, *l_found, *l_flbl, *l_fbtn[3], *l_empty, *l_grid, *l_pair, *l_pcode, *l_pname;
static lcard_t l_c[LINK_PEERS];
static link_hello_t l_f[LINK_FOUND]; static char l_fip[LINK_FOUND][16]; static int l_nf;
static uint32_t l_ver; static bool l_finding;
static char l_forget_id[13];

static void ago_s(char *o, size_t n, uint32_t s) {
    if (s == UINT32_MAX) snprintf(o, n, "never");
    else if (s < 90) snprintf(o, n, "%lu s ago", (unsigned long)s);
    else if (s < 5400) snprintf(o, n, "%lu min ago", (unsigned long)(s / 60));
    else snprintf(o, n, "%lu h ago", (unsigned long)(s / 3600));
}
static void dur(char *o, size_t n, uint32_t s) {
    if (s < 3600) snprintf(o, n, "%lu min", (unsigned long)(s / 60));
    else if (s < 86400) snprintf(o, n, "%lu h %lu min", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
    else snprintf(o, n, "%lu d %lu h", (unsigned long)(s / 86400), (unsigned long)(s % 86400 / 3600));
}
static void forget_yes(void) { link_forget(l_forget_id); l_ver = 0; }
static void forget_cb(lv_event_t *e) {
    const lcard_t *c = (const lcard_t *)lv_event_get_user_data(e);
    strlcpy(l_forget_id, c->id, sizeof l_forget_id);
    char m[160]; snprintf(m, sizeof m, "%s stops showing here. To link it again, Find it and type a new code on it.", lv_label_get_text(c->name));
    confirm_danger("Forget this board?", m, "Forget", forget_yes);
}
static void card_fill(lcard_t *c, const link_view_t *v) {
    strlcpy(c->id, v->h.id, sizeof c->id);
    set_text_if(c->name, v->h.name);
    static const char *ST[] = {"WAITING", "ONLINE", "OFFLINE", "PAIR AGAIN"};
    lv_color_t col = v->state == LK_ONLINE ? C_GOOD : v->state == LK_WAIT ? C_WARN : C_BAD;
    set_text_if(c->chip, ST[v->state < 4 ? v->state : 2]);
    text_color_if(c->chip, col);
    lv_obj_set_style_border_color(c->chip, col, 0);
    lv_obj_set_style_border_color(c->card, v->state == LK_ONLINE ? C_ACC : C_LINE, 0);
    char b[96];
    snprintf(b, sizeof b, "%s%s%s", v->h.kind[0] ? v->h.kind : "board", v->h.fw[0] ? " · " : "", v->h.fw);
    set_text_if(c->sub, b);
    const link_stat_t *s = &v->st; int k = 0;
    const char *lab[NM]; char val[NM][40];
    if (s->has & (LS_BATT | LS_MV)) {
        lab[k] = "Battery";
        if ((s->has & LS_BATT) && (s->has & LS_MV)) snprintf(val[k], 40, "%d%%  %.2f V", s->batt_pct, s->batt_mv / 1000.0);
        else if (s->has & LS_BATT) snprintf(val[k], 40, "%d%%", s->batt_pct); else snprintf(val[k], 40, "%.2f V", s->batt_mv / 1000.0);
        k++;
    }
    if (s->has & LS_UP) { lab[k] = "Up"; dur(val[k], 40, s->uptime_s); k++; }
    if (s->has & LS_RXTX) { lab[k] = "RX / TX"; snprintf(val[k], 40, "%lu / %lu", (unsigned long)s->rx, (unsigned long)s->tx); k++; }
    if (s->has & LS_NOISE) { lab[k] = "Noise floor"; snprintf(val[k], 40, "%d dBm", s->noise_dbm); k++; }
    if ((s->has & LS_NB) && k < NM) { lab[k] = "Neighbours"; snprintf(val[k], 40, "%d", s->neighbors); k++; }
    if ((s->has & LS_AIR) && k < NM) { lab[k] = "Airtime"; snprintf(val[k], 40, "%.1f%%", s->airtime_pct); k++; }
    if ((s->has & LS_LAST) && k < NM) { lab[k] = "Last heard"; snprintf(val[k], 40, "%d dBm  %.1f dB", s->last_rssi, s->last_snr); k++; }
    if ((s->has & LS_TEMP) && k < NM) { lab[k] = "Temp"; snprintf(val[k], 40, "%.0f °C", s->temp_c); k++; }
    if ((s->has & LS_RADIO) && k < NM) { lab[k] = "Radio"; snprintf(val[k], 40, "%.3f SF%d %gk", s->freq_mhz, s->sf, s->bw_khz); k++; }
    for (int i = 0; i < NM; i++) {
        show_if(c->ml[i], i < k); show_if(c->mv[i], i < k);
        if (i < k) { set_text_if(c->ml[i], lab[i]); set_text_if(c->mv[i], val[i]); }
    }
    char a[24]; ago_s(a, sizeof a, v->seen_s);
    if (s->nalerts && v->state == LK_ONLINE) { snprintf(b, sizeof b, LV_SYMBOL_WARNING " %s", s->alerts[0]); text_color_if(c->foot, C_WARN); }
    else if (v->err[0] && v->state != LK_ONLINE) { snprintf(b, sizeof b, "%s", v->err); text_color_if(c->foot, C_MUTE); }
    else { snprintf(b, sizeof b, "Answered %s · %s", a, v->ip); text_color_if(c->foot, C_MUTE); }
    set_text_if(c->foot, b);
}
static void pair_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= l_nf) return;
    char code[20], err[80];
    if (!link_pair(l_f[i].id, code, err, sizeof err)) { toast(err); return; }
    char b[96]; snprintf(b, sizeof b, "Pair with %s", l_f[i].name); set_text_if(l_pname, b);
    lv_label_set_text(l_pcode, code);
    memset(code, 0, sizeof code);
    lv_obj_remove_flag(l_pair, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(l_pair);
    l_ver = 0;
}
static void l_fill(void) {
    if (!l_ov || lv_obj_has_flag(l_ov, LV_OBJ_FLAG_HIDDEN)) return;
    bool finding = link_finding();                              // refilled every second ("answered 12 s ago")
    l_ver = link_version(); l_finding = finding;
    if (finding) lv_obj_add_state(l_find, LV_STATE_DISABLED); else lv_obj_remove_state(l_find, LV_STATE_DISABLED);
    l_nf = link_found(l_f, l_fip, LINK_FOUND);
    show_if(l_found, finding || l_nf);
    if (finding) set_text_if(l_flbl, "Searching your Wi-Fi network for Hoptics boards...");
    else if (l_nf) set_text_if(l_flbl, "FOUND ON YOUR WI-FI");
    for (int i = 0; i < 3; i++) {
        show_if(l_fbtn[i], !finding && i < l_nf);
        if (!finding && i < l_nf) { char b[80]; snprintf(b, sizeof b, "%s · %s   Pair " LV_SYMBOL_RIGHT, l_f[i].name, l_f[i].kind[0] ? l_f[i].kind : "board"); set_text_if(lv_obj_get_child(l_fbtn[i], 0), b); }
    }
    static link_view_t pv[LINK_PEERS];
    int n = link_get(pv, LINK_PEERS);
    for (int i = 0; i < LINK_PEERS; i++) { show_if(l_c[i].card, i < n); if (i < n) card_fill(&l_c[i], &pv[i]); }
    show_if(l_empty, n == 0);
    lv_obj_set_y(l_grid, (finding || l_nf) ? 146 : 76);
    lv_obj_set_height(l_grid, (finding || l_nf) ? 404 : 474);
}
void link_open(void) {
    if (!l_ov) return;
    l_ver = 0;
    lv_obj_remove_flag(l_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(l_ov, -1);
    l_fill();
}
void link_tick(void) { l_fill(); }
static lv_obj_t *lbl(lv_obj_t *p, const lv_font_t *f, lv_color_t c, int x, int y, int w, const char *t) {
    lv_obj_t *l = text(p, f, c, x, y, t); one_line(l, w); return l;
}
void link_build(lv_obj_t *scr) {
    l_ov = lv_obj_create(scr);
    lv_obj_set_size(l_ov, 1024, 600); lv_obj_set_pos(l_ov, 0, 0);
    lv_obj_set_style_bg_color(l_ov, C_BG, 0); lv_obj_set_style_border_width(l_ov, 0, 0); lv_obj_set_style_radius(l_ov, 0, 0);
    lv_obj_set_style_pad_all(l_ov, 0, 0); lv_obj_remove_flag(l_ov, LV_OBJ_FLAG_SCROLLABLE);
    text(l_ov, &hx_ox24, C_ACC, 20, 14, "Hoptics Link");
    lv_obj_t *t = text(l_ov, &hx_f14, C_MUTE, 220, 24, "your Hoptics boards on this Wi-Fi"); (void)t;
    l_find = button(l_ov, 692, 14, 160, 48, LV_SYMBOL_REFRESH " Find boards", [](lv_event_t *) { if (!link_find()) toast("Can't search right now (Wi-Fi off?)"); l_fill(); }, NULL, true);
    button(l_ov, 862, 14, 140, 48, "Close", [](lv_event_t *) { lv_obj_add_flag(l_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);

    l_found = hud_card(l_ov, 20, 72, 984, 64, NULL, false);
    l_flbl = text(l_found, &hx_f14, C_DIM, 0, 2, "");
    lv_obj_set_style_text_letter_space(l_flbl, 1, 0);
    for (int i = 0; i < 3; i++) {
        l_fbtn[i] = button(l_found, 230 + i * 250, -6, 240, 40, "", pair_cb, (void *)(intptr_t)i, false);
        lv_obj_set_style_text_font(lv_obj_get_child(l_fbtn[i], 0), &hx_f14, 0);
        lv_label_set_long_mode(lv_obj_get_child(l_fbtn[i], 0), LV_LABEL_LONG_MODE_DOTS); lv_obj_set_width(lv_obj_get_child(l_fbtn[i], 0), 224);
    }
    lv_obj_add_flag(l_found, LV_OBJ_FLAG_HIDDEN);

    l_grid = lv_obj_create(l_ov);
    lv_obj_set_pos(l_grid, 12, 76); lv_obj_set_size(l_grid, 1000, 474);
    lv_obj_set_style_bg_opa(l_grid, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(l_grid, 0, 0); lv_obj_set_style_pad_all(l_grid, 8, 0);
    lv_obj_set_scroll_dir(l_grid, LV_DIR_VER);
    for (int i = 0; i < LINK_PEERS; i++) {
        lcard_t *c = &l_c[i];
        c->card = hud_card(l_grid, (i % 3) * (CW + 12), (i / 3) * (CH + 12), CW, CH, NULL, false);
        lv_obj_set_style_border_width(c->card, 1, 0);
        c->name = lbl(c->card, &hx_ox18, C_TEXT, 0, -2, 196, "");
        c->chip = text(c->card, &hx_f14, C_GOOD, 0, 0, "");
        lv_obj_align(c->chip, LV_ALIGN_TOP_RIGHT, 0, -4);
        lv_obj_set_style_border_width(c->chip, 1, 0); lv_obj_set_style_radius(c->chip, 4, 0); lv_obj_set_style_pad_hor(c->chip, 6, 0); lv_obj_set_style_pad_ver(c->chip, 1, 0);
        lv_obj_set_style_text_letter_space(c->chip, 1, 0);
        c->sub = lbl(c->card, &hx_f14, C_MUTE, 0, 24, 286, "");
        for (int m = 0; m < NM; m++) {
            int x = (m % 2) * 146, y = 50 + (m / 2) * 38;
            c->ml[m] = lbl(c->card, &hx_f14, C_MUTE, x, y, 140, "");
            c->mv[m] = lbl(c->card, &hx_f16, C_TEXT, x, y + 16, 142, "");
        }
        c->foot = lbl(c->card, &hx_f14, C_MUTE, 0, 170, 204, "");
        c->forget = button(c->card, 214, 162, 72, 30, "Forget", forget_cb, c, false);
        lv_obj_set_style_text_font(lv_obj_get_child(c->forget, 0), &hx_f14, 0);
        lv_obj_add_flag(c->card, LV_OBJ_FLAG_HIDDEN);
    }
    l_empty = text(l_ov, &hx_f18, C_DIM, 40, 200,
                   "No boards linked yet.\n\nTap Find boards: Hoptics boards on this Wi-Fi network answer, and you pair each one once\n"
                   "by typing the code shown here on the board. Hoptics Scope, Hoptics-MC and Hoptics MT get Link in\n"
                   "their next versions; any Linux board can run tools/hxlink_peer.py from the Hoptics P4 repo.");
    lv_obj_t *ft = text(l_ov, &hx_f14, C_MUTE, 24, 556, "Read-only: the console only asks boards for their status, never sends commands. A reply counts only "
                                          "if it is signed with that board's pairing key. No radio airtime is used.");
    lv_obj_set_width(ft, 976); lv_label_set_long_mode(ft, LV_LABEL_LONG_MODE_WRAP);

    l_pair = lv_obj_create(l_ov);
    lv_obj_set_size(l_pair, 1024, 600); lv_obj_set_pos(l_pair, 0, 0);
    lv_obj_set_style_bg_color(l_pair, lv_color_black(), 0); lv_obj_set_style_bg_opa(l_pair, LV_OPA_70, 0);
    lv_obj_set_style_border_width(l_pair, 0, 0); lv_obj_remove_flag(l_pair, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *d = hud_card(l_pair, 192, 110, 640, 360, NULL, true);
    l_pname = lbl(d, &hx_ox24, C_ACC, 0, 0, 600, "");
    lv_obj_t *s = text(d, &hx_f16, C_DIM, 0, 44, "On that board, open Hoptics Link and type this code:");
    (void)s;
    l_pcode = text(d, &hx_ox32, C_TEXT, 0, 84, "");
    lv_obj_set_width(l_pcode, 600); lv_obj_set_style_text_align(l_pcode, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_style_text_letter_space(l_pcode, 4, 0);
    lv_obj_t *n = text(d, &hx_f14, C_MUTE, 0, 150, "Linux board with the reference program:  python3 hxlink_peer.py pair <code>\n\n"
                                                    "This code is shown only now. If it gets lost, Forget the board and pair again.\n"
                                                    "The card says WAITING until the board has the code, then ONLINE.");
    lv_obj_set_width(n, 600); lv_label_set_long_mode(n, LV_LABEL_LONG_MODE_WRAP);
    button(d, 440, 266, 160, 52, "Done", [](lv_event_t *) { lv_label_set_text(l_pcode, ""); lv_obj_add_flag(l_pair, LV_OBJ_FLAG_HIDDEN); }, NULL, true);
    lv_obj_add_flag(l_pair, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(l_ov, LV_OBJ_FLAG_HIDDEN);
}
