// Chasqui page: the command post. Team setup (create / join), your status and NEED HELP, the runners with roll
// call, markers, actions and the ops log. Runners and markers also show on the Map page (map.cpp team layer).
// All text from the mesh has been cleaned by chq_fmt.h before it gets here.
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
#include "chasqui.h"
#include "area.h"
#include "map.h"
#include "node.h"
#include "fonts.h"
#include "ui_int.h"

#define C_HELP lv_color_hex(0xFF4D4D)
#define RUN_ROWS CHQ_RUNNERS
#define MARK_ROWS CHQ_MARKS
#define LOG_ROWS 40

static lv_obj_t *q_setup, *q_team, *q_cname, *q_jname, *q_jcode;
static lv_obj_t *q_title, *q_st[CHQ_LABELS], *q_help, *q_banner, *q_btext, *q_roll, *q_rollinfo, *q_beacon;
static lv_obj_t *q_ackb, *q_reroll;                                 // v2: answer a call for help; roll call again
static lv_obj_t *q_lbl_f[CHQ_LABELS], *q_qk_f[CHQ_QUICKS], *q_qt_f[CHQ_QUICKS], *q_setup_pg[2], *q_setup_tab[2];
static char q_help_name[32], q_role_name[32];
static lv_obj_t *q_runc, *q_list, *q_rows[RUN_ROWS], *q_actc, *q_markc, *q_mlist, *q_mrows[MARK_ROWS], *q_logc, *q_lglist, *q_lrows[LOG_ROWS];
static lv_obj_t *q_empty_r, *q_empty_m;
static lv_obj_t *q_dlg, *q_dbox;                                    // one pop-up at a time (code, marker, report)
static chq_runner_t q_r[CHQ_RUNNERS]; static int q_nr;
static chq_mark_t q_m[CHQ_MARKS]; static int q_nm;
static uint32_t q_ver, q_help_seen;
static int q_mk_kind, q_rp_kind; static bool q_mk_mine_pos;
static lv_obj_t *q_mk_btn[MK_N], *q_rp_btn[RP_N], *q_mk_label, *q_rp_text, *q_mk_where, *q_mk_src[2];
// the status buttons, in the order the team's names go (CHQ_LABEL_ST): OK MOVE RALLY OUT, then S1-S3 once named
static const int ST_BTN[CHQ_LABELS] = {ST_OK, ST_MOVE, ST_RALLY, ST_OUT, ST_S1, ST_S2, ST_S3};

static void err_toast(bool ok, const char *err) { if (!ok && err[0]) toast(err); }
static const char *compass(double b) { static const char *D[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"}; return D[(int)floor(fmod(b + 382.5, 360.0) / 45.0) % 8]; }
static double bearing(double la1, double lo1, double la2, double lo2) {
    double p1 = la1 * M_PI / 180, p2 = la2 * M_PI / 180, dl = (lo2 - lo1) * M_PI / 180;
    return fmod(atan2(sin(dl) * cos(p2), cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl)) * 180 / M_PI + 360, 360);
}
static void where(char *o, size_t n, double la, double lo) {          // "1.8 mi NE" from this console, or ""
    double ml, mo; o[0] = 0;
    if (!area_my_pos(&ml, &mo, NULL)) return;
    double d = dist_shown(ml, mo, la, lo);
    if (d < 0.1) snprintf(o, n, "here"); else snprintf(o, n, "%.1f %s %s", d, dist_unit(), compass(bearing(ml, mo, la, lo)));
}
static void dlg_close(void) { kb_hide(); if (q_dbox) { lv_obj_delete(q_dbox); q_dbox = NULL; } lv_obj_add_flag(q_dlg, LV_OBJ_FLAG_HIDDEN); }
static lv_obj_t *dlg_open(int w, int h, const char *title) {
    if (q_dbox) lv_obj_delete(q_dbox);
    q_dbox = hud_card(q_dlg, (1024 - w) / 2, 40, w, h, NULL, true);
    lv_obj_set_style_border_color(q_dbox, C_ACC, 0);
    text(q_dbox, &hx_ox24, C_ACC, 0, 0, title);
    button(q_dbox, w - 30 - 120, -4, 120, 44, "Close", [](lv_event_t *) { dlg_close(); }, NULL, false);
    lv_obj_remove_flag(q_dlg, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(q_dlg);
    return q_dbox;
}

// ---------------- team setup ----------------
static void create_cb(lv_event_t *) {
    char err[96] = ""; kb_hide();
    if (chq_create(lv_textarea_get_text(q_cname), err, sizeof err)) { lv_textarea_set_text(q_cname, ""); toast("Team created: tap Team code to bring runners in"); q_ver = 0; }
    else err_toast(false, err);
}
static void join_cb(lv_event_t *) {
    char err[96] = ""; kb_hide();
    if (chq_join(lv_textarea_get_text(q_jname), lv_textarea_get_text(q_jcode), err, sizeof err)) { lv_textarea_set_text(q_jname, ""); lv_textarea_set_text(q_jcode, ""); toast("Joined"); q_ver = 0; }
    else err_toast(false, err);
}
static void leave_yes(void) { chq_leave(); dlg_close(); q_ver = 0; }
static void code_cb(lv_event_t *) {
    char code[34], hex[33]; chq_state_t s; chq_get(&s);
    if (!chq_code(code, hex)) return;
    lv_obj_t *d = dlg_open(760, 420, "Team code");
    char b[200];
    snprintf(b, sizeof b, "To bring a runner into \"%s\":", s.team); text(d, &hx_f16, C_DIM, 0, 50, b);
    lv_obj_t *c = text(d, &hx_ox32, C_TEXT, 0, 84, code); lv_obj_set_width(c, 700); lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_style_text_letter_space(c, 2, 0);
    lv_obj_t *t = text(d, &hx_f14, C_MUTE, 0, 140, "");
    snprintf(b, sizeof b, "Hoptics console or handheld:  Chasqui > Join, team name \"%s\" and this code.\n"
                          "MeshCore app:  add a private channel named \"%s\" with this key (hex):", s.team, s.team);
    lv_label_set_text(t, b); lv_obj_set_width(t, 700); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    text(d, &hx_mono12, C_TEXT, 0, 196, hex);
    t = text(d, &hx_f14, C_WARN, 0, 230, "Anyone with this code can read the team's messages and send as any name. Share it in person, "
                                         "or over a channel you trust. Leaving and creating a new team changes the code.");
    lv_obj_set_width(t, 700); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *lv = button(d, 0, 300, 200, 48, "Leave team", [](lv_event_t *) {
        confirm_danger("Leave this team?", "Its markers and runners are cleared here, and its channel is removed after the next restart (its chat stays "
                       "until then). Runners keep theirs. To come back you need the team code again.", "Leave", leave_yes);
    }, NULL, false);
    lv_obj_set_style_text_color(lv_obj_get_child(lv, 0), C_BAD, 0);
}

// ---------------- your status, help, roll call, beacon ----------------
static void st_cb(lv_event_t *e) {
    int st = ST_BTN[(intptr_t)lv_event_get_user_data(e)]; char err[64] = "";
    err_toast(chq_set_status(st, NULL, err, sizeof err), err); q_ver = 0;
}
static void help_yes(void) { char err[64] = ""; bool ok = chq_help(NULL, err, sizeof err); err_toast(ok, err); if (ok) toast("NEED HELP sent to the team"); q_ver = 0; }
static void help_cb(lv_event_t *) {
    confirm_danger("Send NEED HELP?", "Every runner gets an alarm with this console's position (if it has one). "
                   "Clear it afterwards with your status (OK).", "Send NEED HELP", help_yes);
}
static void roll_cb(lv_event_t *) { char err[64] = ""; bool ok = chq_roll(err, sizeof err); err_toast(ok, err); if (ok) toast("Roll call sent"); q_ver = 0; }
static void pos_cb(lv_event_t *) { char err[64] = ""; bool ok = chq_send_pos(err, sizeof err); err_toast(ok, err); if (ok) toast("Position shared with the team"); q_ver = 0; }
static void beacon_cb(lv_event_t *) {
    chq_state_t s; chq_get(&s);
    uint8_t n = s.beacon_min == 0 ? 5 : s.beacon_min == 5 ? 10 : s.beacon_min == 10 ? 15 : 0;
    chq_set_beacon(n);
    toast(n ? "Beacon on: your position goes out on its own (slower when the mesh is busy)" : "Beacon off");
}
static void map_cb(lv_event_t *) { show_page(P_MAP); }

// ---------------- markers ----------------
static void mk_fill(void) {
    for (int i = 0; i < MK_N; i++) {
        bool on = i == q_mk_kind;
        lv_obj_set_style_border_color(q_mk_btn[i], on ? lv_color_hex(chq_mk_color(i)) : C_LINE, 0);
        lv_obj_set_style_border_width(q_mk_btn[i], on ? 3 : 1, 0);
    }
    double la, lo; bool tapped = false; char b[120], ll[32];
    bool ok = q_mk_mine_pos ? area_my_pos(&la, &lo, NULL) : map_target(&la, &lo, &tapped);
    if (ok) { chq_ll(ll, sizeof ll, la, lo); snprintf(b, sizeof b, "%s: %s", q_mk_mine_pos ? "Your position" : tapped ? "The point you tapped on the map" : "The centre of the map", ll); }
    else snprintf(b, sizeof b, q_mk_mine_pos ? "No position yet (GPS)" : "Open the Map once first");
    lv_label_set_text(q_mk_where, b);
    for (int i = 0; i < 2; i++) lv_obj_set_style_border_color(q_mk_src[i], (i == 1) == q_mk_mine_pos ? C_ACC : C_LINE, 0);
}
static void mk_place_cb(lv_event_t *) {
    double la, lo; char err[80] = "";
    if (!(q_mk_mine_pos ? area_my_pos(&la, &lo, NULL) : map_target(&la, &lo, NULL))) { toast("No location for the marker"); return; }
    bool ok = chq_mark(q_mk_kind, la, lo, lv_textarea_get_text(q_mk_label), err, sizeof err);
    err_toast(ok, err); if (ok) { toast("Marker sent to the team"); dlg_close(); q_ver = 0; }
}
static void mark_cb(lv_event_t *) {
    lv_obj_t *d = dlg_open(760, 460, "Drop a marker");
    text(d, &hx_f14, C_MUTE, 0, 52, "KIND");
    for (int i = 0; i < MK_N; i++) {
        q_mk_btn[i] = button(d, i * 116, 74, 108, 48, CHQ_MK[i], [](lv_event_t *e) { q_mk_kind = (int)(intptr_t)lv_event_get_user_data(e); mk_fill(); }, (void *)(intptr_t)i, false);
        lv_obj_set_style_text_color(lv_obj_get_child(q_mk_btn[i], 0), lv_color_hex(chq_mk_color(i)), 0);
    }
    text(d, &hx_f14, C_MUTE, 0, 140, "LABEL (optional, 24 characters)");
    q_mk_label = field(d, 0, 162, 700, "e.g. North gate, Spring, Road closed", 24);
    text(d, &hx_f14, C_MUTE, 0, 230, "WHERE");
    q_mk_src[0] = button(d, 0, 252, 220, 44, "Map point", [](lv_event_t *) { q_mk_mine_pos = false; mk_fill(); }, NULL, false);
    q_mk_src[1] = button(d, 230, 252, 220, 44, "My position", [](lv_event_t *) { q_mk_mine_pos = true; mk_fill(); }, NULL, false);
    q_mk_where = text(d, &hx_f14, C_DIM, 0, 306, "");
    lv_obj_t *n = text(d, &hx_f14, C_MUTE, 0, 334, "Tip: on the Map, tap the spot first, then come back here.");
    (void)n;
    button(d, 480, 360, 220, 52, LV_SYMBOL_UPLOAD " Send marker", mk_place_cb, NULL, true);
    mk_fill();
}
static void unmark_yes(void);
static char q_unmark_id[4];
static void unmark_yes(void) { char err[64] = ""; err_toast(chq_unmark(q_unmark_id, err, sizeof err), err); q_ver = 0; }
static void mrow_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= q_nm) return;
    if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) {
        if (!q_m[i].mine) { toast("Only markers you placed can be removed"); return; }
        strlcpy(q_unmark_id, q_m[i].id, sizeof q_unmark_id);
        confirm_danger("Remove this marker?", "It is removed for the whole team.", "Remove", unmark_yes);
        return;
    }
    map_focus(q_m[i].lat, q_m[i].lon); show_page(P_MAP);
}

// ---------------- reports ----------------
static void rp_fill(void) { for (int i = 0; i < RP_N; i++) { lv_obj_set_style_border_color(q_rp_btn[i], i == q_rp_kind ? C_ACC : C_LINE, 0); lv_obj_set_style_border_width(q_rp_btn[i], i == q_rp_kind ? 3 : 1, 0); } }
static void rp_send_cb(lv_event_t *) {
    char err[64] = ""; bool ok = chq_report(q_rp_kind, lv_textarea_get_text(q_rp_text), err, sizeof err);
    err_toast(ok, err); if (ok) { toast("Report sent"); dlg_close(); q_ver = 0; }
}
static void report_cb(lv_event_t *) {
    lv_obj_t *d = dlg_open(760, 360, "Quick report");
    static const char *H[RP_N] = {"Spot: something seen", "Welfare: people OK?", "Need: supplies, help"};
    for (int i = 0; i < RP_N; i++) {
        q_rp_btn[i] = button(d, i * 236, 56, 226, 48, H[i], [](lv_event_t *e) { q_rp_kind = (int)(intptr_t)lv_event_get_user_data(e); rp_fill(); }, (void *)(intptr_t)i, false);
        lv_obj_set_style_text_font(lv_obj_get_child(q_rp_btn[i], 0), &hx_f14, 0);
    }
    q_rp_text = field(d, 0, 124, 700, "What, where, how many (keep it short: it travels over the mesh)", 72);
    button(d, 480, 240, 220, 52, LV_SYMBOL_UPLOAD " Send report", rp_send_cb, NULL, true);
    rp_fill();
}

// ---------------- v2: team setup (status names, quick reports), roles, answers ----------------
static void setup_tab(int t) {
    for (int i = 0; i < 2; i++) { show_if(q_setup_pg[i], i == t); lv_obj_set_style_border_color(q_setup_tab[i], i == t ? C_ACC : C_LINE, 0); }
    kb_hide();
}
static void setup_send_cb(lv_event_t *e) {
    char err[96] = ""; bool ok;
    if ((intptr_t)lv_event_get_user_data(e) == 0) {
        char l[CHQ_LABELS][CHQ_LABEL + 1];
        for (int i = 0; i < CHQ_LABELS; i++) strlcpy(l[i], lv_textarea_get_text(q_lbl_f[i]), sizeof l[i]);
        ok = chq_set_labels(l, err, sizeof err);
        if (ok) toast("Status names sent to the team");
    } else {
        chq_quick_t q[CHQ_QUICKS]; int n = 0;
        for (int i = 0; i < CHQ_QUICKS; i++) {
            const char *k = lv_textarea_get_text(q_qk_f[i]), *t = lv_textarea_get_text(q_qt_f[i]);
            if (!k[0] && !t[0]) continue;                                    // an empty row is left out
            memset(&q[n], 0, sizeof q[n]);
            for (int j = 0; k[j] && j < CHQ_QKEY; j++) q[n].key[j] = (char)(k[j] >= 'a' && k[j] <= 'z' ? k[j] - 32 : k[j]);
            strlcpy(q[n].text, t, sizeof q[n].text); n++;
        }
        ok = chq_set_quicks(q, n, err, sizeof err);
        if (ok) toast("Quick reports sent to the team");
    }
    err_toast(ok, err); if (ok) { kb_hide(); q_ver = 0; }
}
static void setup_defaults_cb(lv_event_t *) {
    for (int i = 0; i < CHQ_QUICKS; i++) { lv_textarea_set_text(q_qk_f[i], CHQ_QDEF[i].key); lv_textarea_set_text(q_qt_f[i], CHQ_QDEF[i].text); }
}
static void kb_done_cb(lv_event_t *) { kb_hide(); }                   // the keyboard's tick: Send is under the keyboard
static void setup_cb(lv_event_t *) {
    chq_state_t s; chq_get(&s);
    if (!s.own) { toast("The command post that created the team sets these"); return; }
    lv_obj_t *d = dlg_open(900, 520, "Team setup");
    q_setup_tab[0] = button(d, 0, 46, 220, 44, "Status buttons", [](lv_event_t *) { setup_tab(0); }, NULL, false);
    q_setup_tab[1] = button(d, 230, 46, 220, 44, "Quick reports", [](lv_event_t *) { setup_tab(1); }, NULL, false);
    char lb[CHQ_LABELS][CHQ_LABEL + 1]; chq_labels(lb);
    // status buttons: the team's names; the radios still send the word (OK, MOVE...), so every radio agrees
    q_setup_pg[0] = lv_obj_create(d); lv_obj_t *p = q_setup_pg[0];
    lv_obj_set_pos(p, 0, 100); lv_obj_set_size(p, 840, 360); lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_pad_all(p, 0, 0); lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *t = text(p, &hx_f14, C_MUTE, 0, 0, "Names for the team's status buttons (up to 10 letters). Empty: the radio shows the word. "
                                                  "S1-S3 are extra buttons, shown on the handhelds only once named.");
    lv_obj_set_width(t, 840); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    for (int i = 0; i < CHQ_LABELS; i++) {
        int x = (i % 2) * 420, y = 50 + (i / 2) * 62;
        text(p, &hx_mono12, C_DIM, x, y + 16, CHQ_ST[CHQ_LABEL_ST[i]]);
        q_lbl_f[i] = field(p, x + 70, y, 320, CHQ_ST[CHQ_LABEL_ST[i]], CHQ_LABEL);
        lv_textarea_set_text(q_lbl_f[i], lb[i]);
    }
    button(p, 600, 300, 240, 52, LV_SYMBOL_UPLOAD " Send to the team", setup_send_cb, (void *)0, true);
    // quick reports: a word (sent) and what the button says
    q_setup_pg[1] = lv_obj_create(d); p = q_setup_pg[1];
    lv_obj_set_pos(p, 0, 100); lv_obj_set_size(p, 840, 360); lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_pad_all(p, 0, 0); lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    t = text(p, &hx_f14, C_MUTE, 0, 0, "One tap on a handheld sends the report with its position. Word: up to 8 capital letters or "
                                        "numbers (WATER, MED...). Text: what the button says, up to 18 letters.");
    lv_obj_set_width(t, 840); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    chq_quick_t q[CHQ_QUICKS]; int nq = chq_quicks(q);
    for (int i = 0; i < CHQ_QUICKS; i++) {
        int x = (i % 2) * 420, y = 50 + (i / 2) * 60;
        q_qk_f[i] = field(p, x, y, 120, "WORD", CHQ_QKEY);
        q_qt_f[i] = field(p, x + 128, y, 270, "Button text", CHQ_QTEXT);
        if (i < nq) { lv_textarea_set_text(q_qk_f[i], q[i].key); lv_textarea_set_text(q_qt_f[i], q[i].text); }
    }
    button(p, 340, 300, 240, 52, "Back to the usual", setup_defaults_cb, NULL, false);
    button(p, 600, 300, 240, 52, LV_SYMBOL_UPLOAD " Send to the team", setup_send_cb, (void *)1, true);
    for (int i = 0; i < CHQ_LABELS; i++) lv_obj_add_event_cb(q_lbl_f[i], kb_done_cb, LV_EVENT_READY, NULL);
    for (int i = 0; i < CHQ_QUICKS; i++) { lv_obj_add_event_cb(q_qk_f[i], kb_done_cb, LV_EVENT_READY, NULL); lv_obj_add_event_cb(q_qt_f[i], kb_done_cb, LV_EVENT_READY, NULL); }
    setup_tab(0);
}
static void role_set(int r) { chq_set_role(q_role_name, (uint8_t)r); dlg_close(); q_ver = 0; }
static void role_dlg(const char *name) {
    strlcpy(q_role_name, name, sizeof q_role_name);
    char b[64]; snprintf(b, sizeof b, "Role: %s", name);
    lv_obj_t *d = dlg_open(760, 260, b);
    lv_obj_t *t = text(d, &hx_f14, C_MUTE, 0, 50, "Kept on this console only: it shows in the list, and the help banner names the nearest medic.");
    lv_obj_set_width(t, 700); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    static const char *N[CHR_N] = {"None", "Lead", "Medic", "Sweep", "Driver"};
    for (int i = 0; i < CHR_N; i++) button(d, i * 140, 110, 130, 52, N[i], [](lv_event_t *e) { role_set((int)(intptr_t)lv_event_get_user_data(e)); }, (void *)(intptr_t)i, false);
}
static void ack_cb(lv_event_t *) { char err[64] = ""; bool ok = chq_ack(q_help_name, err, sizeof err); err_toast(ok, err); if (ok) toast("They see that you have their call"); q_ver = 0; }
static void reroll_cb(lv_event_t *) { char err[64] = ""; bool ok = chq_reroll(err, sizeof err); err_toast(ok, err); if (ok) toast("Asked again: only those who haven't answered"); q_ver = 0; }
// the nearest teammate (or the nearest with a role) to a runner, with a position: "Kai 0.3 mi", or ""
static void nearest(const chq_runner_t *to, uint8_t role, char *o, size_t n) {
    o[0] = 0; double best = 1e9; int k = -1;
    if (!to->has_pos) return;
    for (int i = 0; i < q_nr; i++) {
        const chq_runner_t *u = &q_r[i];
        if (u == to || u->help || !u->has_pos || u->me || (role && u->role != role)) continue;
        double d = dist_shown(to->lat, to->lon, u->lat, u->lon); if (d < best) { best = d; k = i; }
    }
    if (k >= 0) snprintf(o, n, "%s %.1f %s", q_r[k].name, best, dist_unit());
}

// ---------------- runner rows ----------------
static void rrow_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= q_nr) return;
    if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) { if (!q_r[i].me) role_dlg(q_r[i].name); return; }
    if (!q_r[i].has_pos) { toast("No position from this runner yet"); return; }
    map_focus(q_r[i].lat, q_r[i].lon); show_page(P_MAP);
}
static lv_obj_t *row(lv_obj_t *list, int i, int h, lv_event_cb_t cb, bool lp) {
    lv_obj_t *r = lv_obj_create(list);
    lv_obj_set_size(r, lv_pct(100), h); lv_obj_set_style_pad_all(r, 0, 0); lv_obj_set_style_radius(r, 6, 0);
    lv_obj_set_style_bg_color(r, C_ACC, 0); lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0); lv_obj_set_style_bg_opa(r, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(r, 1, 0); lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(r, C_LINE, 0);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    if (cb) { lv_obj_add_event_cb(r, cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i); if (lp) lv_obj_add_event_cb(r, cb, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i); }
    else lv_obj_remove_flag(r, LV_OBJ_FLAG_CLICKABLE);
    return r;
}
static lv_obj_t *list(lv_obj_t *card, int y, int h) {
    lv_obj_t *l = lv_obj_create(card);
    lv_obj_set_pos(l, 0, y); lv_obj_set_size(l, lv_pct(100), h);
    lv_obj_set_style_bg_opa(l, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(l, 0, 0); lv_obj_set_style_pad_all(l, 0, 0); lv_obj_set_style_pad_row(l, 0, 0);
    lv_obj_set_flex_flow(l, LV_FLEX_FLOW_COLUMN); lv_obj_set_scroll_dir(l, LV_DIR_VER);
    return l;
}

// ---------------- fill ----------------
static void fill(void) {
    chq_state_t s; chq_get(&s);
    show_if(q_setup, !s.on); show_if(q_team, s.on);
    if (!s.on) return;
    uint32_t now = 0; { hx_status_t st; hx_get_status(&st); if (st.clock_set) now = st.clock; }
    static int sec; bool tick = ++sec % 2 == 0;
    if (s.ver == q_ver && !tick) return;
    q_ver = s.ver;
    set_text_if(q_title, s.team);
    // one row of four tall buttons; two rows of four when the team has named S1-S3
    bool two = chq_st_offered(ST_S1) || chq_st_offered(ST_S2) || chq_st_offered(ST_S3);
    for (int i = 0; i < CHQ_LABELS; i++) {
        bool on = s.my_st == ST_BTN[i], shown = chq_st_offered(ST_BTN[i]); lv_color_t c = lv_color_hex(chq_st_color(ST_BTN[i]));
        show_if(q_st[i], shown);
        if (!shown) continue;
        lv_obj_set_pos(q_st[i], 404 + (i % 4) * 90, two ? (i < 4 ? 6 : 38) : 12); lv_obj_set_size(q_st[i], 84, two ? 28 : 48);
        lv_obj_t *l = lv_obj_get_child(q_st[i], 0);
        set_text_if(l, chq_st_label(ST_BTN[i]));
        lv_obj_set_style_text_font(l, two ? &hx_f14 : &hx_f16, 0);
        lv_obj_set_style_border_color(q_st[i], on ? c : C_LINE, 0); lv_obj_set_style_border_width(q_st[i], on ? 3 : 1, 0);
        lv_obj_set_style_text_color(l, on ? c : C_DIM, 0);
    }
    q_nr = chq_runners(q_r, CHQ_RUNNERS); q_nm = chq_marks(q_m, CHQ_MARKS);
    // HELP banner: anyone (but you) whose status is HELP
    int hk = -1; for (int i = 0; i < q_nr; i++) if (q_r[i].help && !q_r[i].me) { hk = i; break; }
    show_if(q_banner, hk >= 0);
    int top = hk >= 0 ? 142 : 72;
    lv_obj_set_y(q_runc, top); lv_obj_set_height(q_runc, 548 - top - 8); lv_obj_set_height(q_list, 548 - top - 8 - 88);
    lv_obj_set_y(q_actc, top); lv_obj_set_y(q_markc, top + 158); lv_obj_set_height(q_logc, 548 - (top + 300) - 8); lv_obj_set_y(q_logc, top + 300);
    if (hk >= 0) {
        const chq_runner_t *h = &q_r[hk];
        char w[40] = "", a[24], b[320], nb[48], nm[48];
        if (h->has_pos) where(w, sizeof w, h->lat, h->lon);
        if (w[0] && now && h->t_pos && now > h->t_pos && now - h->t_pos >= 900) {
            char pa[24]; ago(pa, sizeof pa, now, h->t_pos); size_t k = strlen(w); snprintf(w + k, sizeof w - k, " (%s)", pa);
        }
        ago(a, sizeof a, now, h->t_seen);
        nearest(h, CHR_NONE, nb, sizeof nb); nearest(h, CHR_MEDIC, nm, sizeof nm);
        snprintf(b, sizeof b, LV_SYMBOL_WARNING "  NEED HELP: %s%s%s%s  ·  %s%s%s\n%s%s%s%s%s%s%s", h->name, h->note[0] ? " (" : "", h->note, h->note[0] ? ")" : "",
                 a, w[0] ? "  ·  " : "", w[0] ? w : (h->has_pos ? "" : "  ·  no position"),
                 h->acked ? LV_SYMBOL_OK " you answered" : "not answered yet", h->by[0] ? "  ·  on the way: " : "", h->by,
                 nb[0] ? "  ·  nearest: " : "", nb, nm[0] ? "  ·  medic: " : "", nm);
        set_text_if(q_btext, b);
        strlcpy(q_help_name, h->name, sizeof q_help_name);
        show_if(q_ackb, !h->acked);
        q_help_seen = s.help_n;
    }
    // runners
    int answered = 0, team_n = 0;
    for (int i = 0; i < RUN_ROWS; i++) {
        lv_obj_t *r = q_rows[i]; show_if(r, i < q_nr);
        if (i >= q_nr) continue;
        const chq_runner_t *u = &q_r[i];
        lv_color_t c = lv_color_hex(chq_st_color(u->st));
        lv_obj_set_style_bg_color(lv_obj_get_child(r, 0), c, 0);
        char b[96], w[40] = "", a[24], hp[24] = "";
        snprintf(b, sizeof b, "%s%s%s%s", u->name, u->me ? "  (you)" : "", u->role ? "  · " : "", chq_role_name(u->role));
        set_text_if(lv_obj_get_child(r, 1), b);
        set_text_if(lv_obj_get_child(r, 2), chq_st_label(u->st)); text_color_if(lv_obj_get_child(r, 2), c);
        if (u->has_pos && !u->me) where(w, sizeof w, u->lat, u->lon);
        if (w[0] && now && u->t_pos && now > u->t_pos && now - u->t_pos >= 900) {   // where they were: how long ago
            char pa[24]; ago(pa, sizeof pa, now, u->t_pos); size_t k = strlen(w); snprintf(w + k, sizeof w - k, " (%s)", pa);
        }
        ago(a, sizeof a, now, u->t_seen);
        if (!u->me && u->t_seen) snprintf(hp, sizeof hp, u->hops == 1 ? "1 hop" : u->hops ? "%u hops" : "direct", u->hops);
        snprintf(b, sizeof b, "%s%s%s%s%s%s%s%s%s", u->me ? "this console" : a, hp[0] ? "  ·  " : "", hp, w[0] ? "  ·  " : "", w,
                 u->note[0] ? "  ·  " : "", u->note, u->by[0] ? "  ·  on the way: " : "", u->by);
        set_text_if(lv_obj_get_child(r, 3), b);
        bool ans = s.roll_seq && u->ans_seq == s.roll_seq;
        set_text_if(lv_obj_get_child(r, 4), s.roll_seq && !u->me && !u->post ? (ans ? LV_SYMBOL_OK : "...") : "");
        text_color_if(lv_obj_get_child(r, 4), ans ? C_GOOD : C_MUTE);
        lv_obj_set_style_bg_opa(r, u->help ? LV_OPA_30 : LV_OPA_TRANSP, 0); lv_obj_set_style_bg_color(r, u->help ? C_HELP : C_ACC, 0);
        if (!u->me && !u->post) { team_n++; if (ans) answered++; }   // command posts aren't runners
    }
    show_if(q_empty_r, q_nr == 0);
    char b[96];
    if (s.roll_seq) { char a[24]; ago(a, sizeof a, now, s.roll_t); snprintf(b, sizeof b, "#%u: %d/%d  ·  %s", s.roll_seq, answered, team_n, a); }
    else snprintf(b, sizeof b, "%d runner%s heard", team_n, team_n == 1 ? "" : "s");
    set_text_if(q_rollinfo, b);
    show_if(q_reroll, s.roll_seq && answered < team_n);
    snprintf(b, sizeof b, "Beacon: %s", s.beacon_min ? (s.beacon_min == 5 ? "5 min" : s.beacon_min == 10 ? "10 min" : "15 min") : "off");
    set_text_if(lv_obj_get_child(q_beacon, 0), b);
    lv_obj_set_style_border_color(q_beacon, s.beacon_min ? C_ACC : C_LINE, 0);
    // markers
    for (int i = 0; i < MARK_ROWS; i++) {
        lv_obj_t *r = q_mrows[i]; show_if(r, i < q_nm);
        if (i >= q_nm) continue;
        const chq_mark_t *m = &q_m[i]; lv_color_t c = lv_color_hex(chq_mk_color(m->kind));
        lv_obj_t *tag = lv_obj_get_child(r, 0); lv_obj_set_style_border_color(tag, c, 0);
        set_text_if(lv_obj_get_child(tag, 0), chq_mk_letter(m->kind)); text_color_if(lv_obj_get_child(tag, 0), c);
        char w[40]; where(w, sizeof w, m->lat, m->lon);
        snprintf(b, sizeof b, "%s", m->label[0] ? m->label : CHQ_MK[m->kind]); set_text_if(lv_obj_get_child(r, 1), b);
        snprintf(b, sizeof b, "%s  ·  %s%s%s", CHQ_MK[m->kind], m->mine ? "you" : m->owner, w[0] ? "  ·  " : "", w); set_text_if(lv_obj_get_child(r, 2), b);
    }
    show_if(q_empty_m, q_nm == 0);
    // log
    static chq_log_t lg[LOG_ROWS]; int nl = chq_log(lg, LOG_ROWS);
    for (int i = 0; i < LOG_ROWS; i++) {
        lv_obj_t *r = q_lrows[i]; show_if(r, i < nl);
        if (i >= nl) continue;
        char tb[12] = "--:--";
        if (lg[i].t) { time_t t = lg[i].t; struct tm lt; localtime_r(&t, &lt); prefs_time(tb, sizeof tb, "%H:%M", &lt); }
        snprintf(b, sizeof b, "%s  %s", tb, lg[i].who); set_text_if(lv_obj_get_child(r, 0), b);
        set_text_if(lv_obj_get_child(r, 1), lg[i].text);
        text_color_if(lv_obj_get_child(r, 1), lg[i].kind == LG_HELP ? C_HELP : lg[i].kind == LG_REPORT ? C_WARN : C_TEXT);
    }
}

// ---------------- build ----------------
void chasqui_tick(void) {
    chq_tick();
    if (!lv_obj_has_flag(s_pages[P_CHQ], LV_OBJ_FLAG_HIDDEN)) { fill(); return; }
    chq_state_t s; chq_get(&s);                                // a new NEED HELP brings you to this page
    if (s.on && s.help_n != q_help_seen) { q_help_seen = s.help_n; show_page(P_CHQ); }
}
void build_chasqui(lv_obj_t *pg) {
    chq_start();
    // ---- setup (no team yet) ----
    q_setup = lv_obj_create(pg); lv_obj_set_size(q_setup, CONTENT_W, CONTENT_H); lv_obj_set_pos(q_setup, 0, 0);
    lv_obj_set_style_bg_opa(q_setup, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(q_setup, 0, 0); lv_obj_set_style_pad_all(q_setup, 0, 0);
    lv_obj_remove_flag(q_setup, LV_OBJ_FLAG_SCROLLABLE);
    text(q_setup, &hx_ox32, C_ACC, 24, 20, "HOPTICS CHASQUI");
    lv_obj_t *t = text(q_setup, &hx_f16, C_DIM, 24, 70,
        "Your team on the mesh, no internet needed. Like the Inca relay runners, every message travels hop to hop.\n"
        "This console is the command post: runners share positions and status, you call roll and drop markers.");
    lv_obj_set_width(t, 880); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *c = hud_card(q_setup, 24, 150, 430, 300, "START A TEAM", false);
    t = text(c, &hx_f14, C_MUTE, 0, 30, "Makes a private channel with a new random key.\nYou then share its team code with your runners.");
    q_cname = field(c, 0, 90, 394, "Team name (e.g. SMF Ops)", 23);
    lv_obj_add_event_cb(q_cname, create_cb, LV_EVENT_READY, NULL);          // keyboard OK = Create
    button(c, 0, 160, 220, 52, LV_SYMBOL_PLUS " Create team", create_cb, NULL, true);
    c = hud_card(q_setup, 474, 150, 430, 300, "JOIN A TEAM", false);
    text(c, &hx_f14, C_MUTE, 0, 30, "Use the exact team name and the 26-character\ncode from the team's command post.");
    q_jname = field(c, 0, 90, 394, "Team name", 23);
    q_jcode = field(c, 0, 150, 394, "Team code  XXXX-XXXX-...", 40);
    lv_obj_add_event_cb(q_jcode, join_cb, LV_EVENT_READY, NULL);
    button(c, 0, 214, 220, 52, LV_SYMBOL_OK " Join", join_cb, NULL, false);
    t = text(q_setup, &hx_f14, C_MUTE, 24, 470, "New runners get a short \"command post hears you\" by themselves; the rest is sent when you tap. Messages are short "
                                                 "lines on the team channel, so runners on a stock MeshCore app can read them too.");
    lv_obj_set_width(t, 880); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);

    // ---- team view ----
    q_team = lv_obj_create(pg); lv_obj_set_size(q_team, CONTENT_W, CONTENT_H); lv_obj_set_pos(q_team, 0, 0);
    lv_obj_set_style_bg_opa(q_team, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(q_team, 0, 0); lv_obj_set_style_pad_all(q_team, 0, 0);
    lv_obj_remove_flag(q_team, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *k = text(q_team, &hx_f14, C_MUTE, 12, 6, "CHASQUI TEAM"); lv_obj_set_style_text_letter_space(k, 2, 0);
    q_title = text(q_team, &hx_ox24, C_ACC, 12, 24, ""); one_line(q_title, 250);
    button(q_team, 270, 12, 120, 48, LV_SYMBOL_EYE_OPEN " Code", code_cb, NULL, false);
    for (int i = 0; i < CHQ_LABELS; i++) {
        q_st[i] = button(q_team, 404 + (i % 4) * 90, 12, 84, 48, CHQ_ST[ST_BTN[i]], st_cb, (void *)(intptr_t)i, false);
        lv_obj_t *l = lv_obj_get_child(q_st[i], 0); lv_obj_set_width(l, 78); lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    }
    q_help = button(q_team, 770, 12, 150, 48, LV_SYMBOL_WARNING " NEED HELP", help_cb, NULL, false);
    lv_obj_set_style_bg_color(q_help, C_HELP, 0); lv_obj_set_style_bg_opa(q_help, LV_OPA_COVER, 0); lv_obj_set_style_border_color(q_help, C_HELP, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(q_help, 0), lv_color_white(), 0);

    q_banner = lv_obj_create(q_team); lv_obj_set_pos(q_banner, 8, 70); lv_obj_set_size(q_banner, CONTENT_W - 16, 48);
    lv_obj_set_style_bg_color(q_banner, C_HELP, 0); lv_obj_set_style_bg_opa(q_banner, LV_OPA_COVER, 0); lv_obj_set_style_radius(q_banner, 8, 0);
    lv_obj_set_style_border_width(q_banner, 0, 0); lv_obj_set_style_shadow_color(q_banner, C_HELP, 0); lv_obj_set_style_shadow_width(q_banner, 24, 0);
    lv_obj_set_style_pad_all(q_banner, 0, 0); lv_obj_remove_flag(q_banner, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_height(q_banner, 64);
    q_btext = text(q_banner, &hx_f16, lv_color_white(), 8, 0, ""); lv_obj_align(q_btext, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_width(q_btext, CONTENT_W - 16 - 320); lv_label_set_long_mode(q_btext, LV_LABEL_LONG_MODE_DOTS); lv_obj_set_height(q_btext, 44);
    q_ackb = button(q_banner, CONTENT_W - 16 - 300, 12, 140, 40, LV_SYMBOL_OK " Answer", ack_cb, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(q_ackb, 0), &hx_f14, 0);
    lv_obj_t *sb = button(q_banner, CONTENT_W - 16 - 150, 12, 140, 40, "Show on map", [](lv_event_t *) {
        for (int i = 0; i < q_nr; i++) if (q_r[i].help && !q_r[i].me && q_r[i].has_pos) { map_focus(q_r[i].lat, q_r[i].lon); show_page(P_MAP); return; }
        toast("No position with the call");
    }, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(sb, 0), &hx_f14, 0);
    lv_obj_add_flag(q_banner, LV_OBJ_FLAG_HIDDEN);

    q_runc = hud_card(q_team, 8, 72, 452, 468, "RUNNERS", true);
    q_rollinfo = text(q_runc, &hx_f14, C_MUTE, 0, 26, ""); one_line(q_rollinfo, 176);
    q_reroll = button(q_runc, 184, -8, 108, 42, "Ask again", reroll_cb, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(q_reroll, 0), &hx_f14, 0); lv_obj_add_flag(q_reroll, LV_OBJ_FLAG_HIDDEN);
    q_roll = button(q_runc, 300, -8, 116, 42, LV_SYMBOL_BELL " Roll call", roll_cb, NULL, false);
    lv_obj_set_style_text_font(lv_obj_get_child(q_roll, 0), &hx_f14, 0);
    q_list = list(q_runc, 50, 380);
    for (int i = 0; i < RUN_ROWS; i++) {
        lv_obj_t *r = row(q_list, i, 54, rrow_cb, true);     // tap: on the map; hold: the runner's role
        lv_obj_t *d = lv_obj_create(r); lv_obj_set_size(d, 14, 14); lv_obj_set_pos(d, 4, 10); lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(d, 0, 0); no_click(d);
        lv_obj_t *n = text(r, &hx_f16, C_TEXT, 26, 4, ""); one_line(n, 250);
        lv_obj_t *st = text(r, &hx_ox14, C_GOOD, 290, 6, ""); lv_obj_set_style_text_letter_space(st, 1, 0);
        lv_obj_t *inf = text(r, &hx_f14, C_MUTE, 26, 28, ""); one_line(inf, 340);
        lv_obj_t *ans = text(r, &hx_f16, C_MUTE, 380, 14, "");
        (void)n; (void)st; (void)inf; (void)ans;
        lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN); q_rows[i] = r;
    }
    q_empty_r = text(q_runc, &hx_f14, C_DIM, 0, 70, "No runners heard yet.\n\nShare the team code (Code, top left). Runners appear\nhere as soon as their first message arrives.");

    q_actc = hud_card(q_team, 472, 72, 448, 150, "ACTIONS", true);
    button(q_actc, 0, 30, 200, 48, LV_SYMBOL_GPS " Share position", pos_cb, NULL, true);
    q_beacon = button(q_actc, 210, 30, 202, 48, "Beacon: off", beacon_cb, NULL, false);
    button(q_actc, 0, 86, 98, 44, LV_SYMBOL_PLUS " Marker", mark_cb, NULL, false);
    button(q_actc, 104, 86, 98, 44, LV_SYMBOL_EDIT " Report", report_cb, NULL, false);
    button(q_actc, 208, 86, 98, 44, LV_SYMBOL_SETTINGS " Setup", setup_cb, NULL, false);
    button(q_actc, 312, 86, 100, 44, LV_SYMBOL_GPS " Map", map_cb, NULL, false);

    q_markc = hud_card(q_team, 472, 230, 448, 134, "MARKERS", true);
    lv_obj_t *mh = text(q_markc, &hx_f14, C_MUTE, 210, 0, "tap: map  ·  hold: remove yours"); (void)mh;
    q_mlist = list(q_markc, 24, 84);
    for (int i = 0; i < MARK_ROWS; i++) {
        lv_obj_t *r = row(q_mlist, i, 40, mrow_cb, true);
        lv_obj_t *tg = lv_obj_create(r); lv_obj_set_size(tg, 30, 24); lv_obj_set_pos(tg, 2, 7); lv_obj_set_style_radius(tg, 4, 0);
        lv_obj_set_style_bg_opa(tg, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(tg, 2, 0); lv_obj_set_style_pad_all(tg, 0, 0); no_click(tg);
        lv_obj_t *tl = text(tg, &hx_mono12, C_TEXT, 0, 0, ""); lv_obj_center(tl);
        lv_obj_t *lb = text(r, &hx_f16, C_TEXT, 42, 0, ""); one_line(lb, 160);
        lv_obj_t *in = text(r, &hx_f14, C_MUTE, 206, 3, ""); one_line(in, 200);
        (void)lb; (void)in;
        lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN); q_mrows[i] = r;
    }
    q_empty_m = text(q_markc, &hx_f14, C_DIM, 0, 34, "No markers. Rally points, hazards, water, aid...");

    q_logc = hud_card(q_team, 472, 372, 448, 168, "OPS LOG", true);
    q_lglist = list(q_logc, 24, 118);
    for (int i = 0; i < LOG_ROWS; i++) {
        lv_obj_t *r = row(q_lglist, i, 22, NULL, false); lv_obj_set_style_border_width(r, 0, 0);
        lv_obj_t *a = text(r, &hx_mono12, C_MUTE, 0, 3, ""); one_line(a, 130);
        lv_obj_t *b = text(r, &hx_f14, C_TEXT, 136, 1, ""); one_line(b, 270);
        (void)a; (void)b;
        lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN); q_lrows[i] = r;
    }

    // pop-up layer (full screen, on top of the page)
    q_dlg = lv_obj_create(lv_obj_get_parent(pg)); lv_obj_set_size(q_dlg, 1024, 600); lv_obj_set_pos(q_dlg, 0, 0);
    lv_obj_set_style_bg_color(q_dlg, lv_color_black(), 0); lv_obj_set_style_bg_opa(q_dlg, LV_OPA_70, 0); lv_obj_set_style_border_width(q_dlg, 0, 0);
    lv_obj_set_style_pad_all(q_dlg, 0, 0); lv_obj_set_style_radius(q_dlg, 0, 0); lv_obj_remove_flag(q_dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(q_dlg, LV_OBJ_FLAG_HIDDEN);
    fill();
}
