// Backup & restore pop-up (Settings > About > Backup). Save: everything, locked with a passphrase, to the SD card.
// Restore: pick a backup, unlock it (checked, nothing written yet), confirm, the console restarts and writes it.
// Passphrase boxes are cleared as soon as a job starts; the passphrase itself never leaves backup.cpp's buffer.
#include <string.h>
#include <stdio.h>
#include <time.h>
#include "backup.h"
#include "fonts.h"
#include "ui_int.h"

#define NROW BK_LIST_MAX
static lv_obj_t *b_ov, *b_pass1, *b_pass2, *b_save, *b_msg, *b_rows[NROW], *b_rpass, *b_open, *b_empty;
static char b_names[NROW][52]; static int b_n, b_sel = -1;
static uint8_t b_last = 255;

static void rows_fill(void) {
    b_n = bk_list(b_names, NROW);
    if (b_sel >= b_n) b_sel = -1;
    for (int i = 0; i < NROW; i++) {
        show_if(b_rows[i], i < b_n);
        if (i >= b_n) continue;
        int y, mo, d, h, mi; char lab[52];                            // "hoptics-backup-20261218-0930.hxb" -> "18 Dec 2026  09:30"
        static const char *MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        if (sscanf(b_names[i], "hoptics-backup-%4d%2d%2d-%2d%2d", &y, &mo, &d, &h, &mi) == 5 && mo >= 1 && mo <= 12)
            snprintf(lab, sizeof lab, "%d %s %d  %02d:%02d%s", d, MON[mo - 1], y, h, mi, strlen(b_names[i]) > 32 ? " (2)" : "");
        else snprintf(lab, sizeof lab, "%s", b_names[i]);
        set_text_if(lv_obj_get_child(b_rows[i], 0), lab);
        lv_obj_set_style_border_color(b_rows[i], i == b_sel ? C_ACC : C_LINE, 0);
        lv_obj_set_style_border_width(b_rows[i], i == b_sel ? 2 : 1, 0);
    }
    show_if(b_empty, b_n == 0);
}
static void ready_yes(void) { if (!bk_apply()) toast("Could not restore. Nothing changed."); }
static void b_fill(void) {
    if (!b_ov || lv_obj_has_flag(b_ov, LV_OBJ_FLAG_HIDDEN)) return;
    bk_status_t s; bk_get_status(&s);
    set_text_if(b_msg, s.msg[0] ? s.msg : "Backups are saved in the SD card's files folder (web dashboard > SD card files).");
    text_color_if(b_msg, s.state == BKS_FAIL ? C_BAD : s.state == BKS_SAVED || s.state == BKS_READY ? C_GOOD : C_DIM);
    bool busy = s.state == BKS_BUSY;
    if (busy) { lv_obj_add_state(b_save, LV_STATE_DISABLED); lv_obj_add_state(b_open, LV_STATE_DISABLED); }
    else { lv_obj_remove_state(b_save, LV_STATE_DISABLED); lv_obj_remove_state(b_open, LV_STATE_DISABLED); }
    if (s.state != b_last) {
        if (s.state == BKS_SAVED) rows_fill();
        if (s.state == BKS_READY) {
            char when[40] = "at an unknown time", m[300];
            if (s.info.created) { time_t t = s.info.created; struct tm lt; localtime_r(&t, &lt); prefs_time(when, sizeof when, "%a %d %b %Y, %H:%M", &lt); }
            snprintf(m, sizeof m, "%s\nMade %s with firmware %s, %u settings.\n\nEverything in this console's settings is replaced: node identity, contacts, "
                     "channels, Wi-Fi, passwords. It then restarts.", s.file, when, s.info.fw, (unsigned)s.info.count);
            confirm_danger("Restore this backup?", m, "Restore and restart", ready_yes);
        }
        b_last = s.state;
    }
}
static void save_cb(lv_event_t *) {
    const char *a = lv_textarea_get_text(b_pass1), *b = lv_textarea_get_text(b_pass2);
    if (strlen(a) < BK_PASS_MIN) { toast("Use at least 8 characters"); return; }
    if (strcmp(a, b)) { toast("The two passphrases don't match"); return; }
    kb_hide(); bk_cancel();
    bk_save(a);
    lv_textarea_set_text(b_pass1, ""); lv_textarea_set_text(b_pass2, "");
    b_fill();
}
static void open_cb(lv_event_t *) {
    if (b_sel < 0) { toast("Pick a backup first"); return; }
    const char *p = lv_textarea_get_text(b_rpass);
    if (!*p) { toast("Type the backup's passphrase"); return; }
    kb_hide(); bk_cancel();
    bk_open_file(b_names[b_sel], p);
    lv_textarea_set_text(b_rpass, "");
    b_fill();
}
static void row_cb(lv_event_t *e) { b_sel = (int)(intptr_t)lv_event_get_user_data(e); rows_fill(); }
static lv_obj_t *pass_field(lv_obj_t *p, int x, int y, int w, const char *ph) {
    lv_obj_t *t = field(p, x, y, w, ph, BK_PASS_MAX); lv_textarea_set_password_mode(t, true); return t;
}
void backup_open(void) {
    if (!b_ov) return;
    bk_cancel(); b_sel = -1; b_last = 255;
    lv_obj_remove_flag(b_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(b_ov, -1);
    rows_fill(); b_fill();
}
void backup_tick(void) { b_fill(); }
void backup_build(lv_obj_t *scr) {
    b_ov = lv_obj_create(scr);
    lv_obj_set_size(b_ov, 1024, 600); lv_obj_set_pos(b_ov, 0, 0);
    lv_obj_set_style_bg_color(b_ov, C_BG, 0); lv_obj_set_style_border_width(b_ov, 0, 0); lv_obj_set_style_radius(b_ov, 0, 0);
    lv_obj_set_style_pad_all(b_ov, 0, 0); lv_obj_remove_flag(b_ov, LV_OBJ_FLAG_SCROLLABLE);
    text(b_ov, &hx_ox24, C_ACC, 20, 14, "Backup and restore");
    button(b_ov, 862, 14, 140, 48, "Close", [](lv_event_t *) {
        kb_hide(); bk_cancel(); lv_obj_add_flag(b_ov, LV_OBJ_FLAG_HIDDEN);
        lv_textarea_set_text(b_pass1, ""); lv_textarea_set_text(b_pass2, ""); lv_textarea_set_text(b_rpass, "");   // no passphrase left behind
    }, NULL, false);

    lv_obj_t *c = hud_card(b_ov, 20, 76, 486, 420, "SAVE A BACKUP", false);
    lv_obj_t *t = text(c, &hx_f16, C_DIM, 0, 30, "Everything: settings, contacts, channels, the node's identity key, Wi-Fi, MQTT and "
                                                  "repeater passwords. Locked with AES-256 and your passphrase. GPS positions are left out.");
    lv_obj_set_width(t, 450); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    b_pass1 = pass_field(c, 0, 132, 450, "Passphrase (8 or more characters)");
    b_pass2 = pass_field(c, 0, 190, 450, "Type it again");
    b_save = button(c, 0, 252, 260, 52, LV_SYMBOL_SAVE " Save to SD card", save_cb, NULL, true);
    t = text(c, &hx_f14, C_WARN, 0, 318, "Without the passphrase the backup can't be opened by anyone, you included. Keep it somewhere safe.");
    lv_obj_set_width(t, 450); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);

    c = hud_card(b_ov, 518, 76, 486, 420, "RESTORE", false);
    for (int i = 0; i < NROW; i++) {
        int y = 30 + (i % 4) * 46, x = (i / 4) * 228;
        b_rows[i] = button(c, x, y, 222, 40, "", row_cb, (void *)(intptr_t)i, false);
        lv_obj_set_style_text_font(lv_obj_get_child(b_rows[i], 0), &hx_f14, 0);
        one_line(lv_obj_get_child(b_rows[i], 0), 200);
    }
    b_empty = text(c, &hx_f16, C_MUTE, 0, 40, "No backups on the SD card yet. Save one, or upload a .hxb\nfile on the web dashboard's SD card list.");
    b_rpass = pass_field(c, 0, 228, 450, "Passphrase of that backup");
    b_open = button(c, 0, 290, 260, 52, LV_SYMBOL_UPLOAD " Unlock and check", open_cb, NULL, false);
    t = text(c, &hx_f14, C_MUTE, 0, 356, "Nothing changes until you confirm. A wrong passphrase or a changed file is refused.");
    lv_obj_set_width(t, 450); lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);

    b_msg = text(b_ov, &hx_f16, C_DIM, 24, 512, ""); lv_obj_set_width(b_msg, 976); lv_label_set_long_mode(b_msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_add_flag(b_ov, LV_OBJ_FLAG_HIDDEN);
}
