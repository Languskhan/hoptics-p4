// Notification tones pop-up: pick a tone for each event, and a step editor to make your own.
#include "ui_int.h"
#include "tones.h"
#include "hw.h"

static lv_obj_t *t_ov, *t_ev[TE_COUNT], *t_evsub[TE_COUNT], *t_list, *t_sel_name, *t_sel_note, *t_edit_b, *t_del_b, *t_wave, *t_vol;
static int t_event = TE_DM, t_pick = -2;        // event being set; tone id shown on the right (-2 none)
// editor
static lv_obj_t *e_ov, *e_bm, *e_name, *e_bpm, *e_bpml;
static int8_t e_steps[HX_ED_STEPS]; static int e_slot = -1;
static const char *e_map[HX_ED_ROWS * (HX_ED_STEPS + 1)];

static void list_fill(void);
static void ev_marks(void) {
    for (int e = 0; e < TE_COUNT; e++) {
        bool on = e == t_event;
        lv_obj_set_style_border_color(t_ev[e], on ? C_ACC : C_LINE, 0);
        lv_obj_set_style_bg_color(t_ev[e], on ? lv_color_mix(C_ACC, C_CARD, 60) : C_CARD, 0);
        char n[HX_TONE_NAME + 1]; tone_name(tone_for(e), n, sizeof n);
        char b[48]; snprintf(b, sizeof b, "Tone: %s", n); set_text_if(t_evsub[e], b);
    }
}
static void side(int id) {
    t_pick = id;
    char n[HX_TONE_NAME + 1]; tone_name(id, n, sizeof n);
    set_text_if(t_sel_name, n);
    bool user = id >= TONE_USER0 && id < TONE_USER0 + TONE_USER_MAX;
    char b[96]; snprintf(b, sizeof b, "Now plays for: %s", tone_event_name(t_event));
    set_text_if(t_sel_note, id == TONE_OFF ? "This event makes no sound." : b);
    show_if(t_edit_b, user); show_if(t_del_b, user);
}
static void pick_cb(lv_event_t *e) {
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    tone_assign(t_event, id);
    if (id != TONE_OFF) tone_play_id(id); else hw_sound_stop();
    ev_marks(); side(id);
}
static void event_cb(lv_event_t *e) {
    t_event = (int)(intptr_t)lv_event_get_user_data(e);
    ev_marks(); side(tone_for(t_event));
    tone_event(t_event);
}
static void list_add(int id, const char *label) {
    lv_obj_t *b = lv_list_add_button(t_list, NULL, label);
    lv_obj_set_style_text_font(b, &hx_f18, 0); lv_obj_set_style_min_height(b, 48, 0);
    lv_obj_set_style_bg_color(b, C_CARD, 0); lv_obj_set_style_text_color(b, C_TEXT, 0);
    lv_obj_add_event_cb(b, pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)id);
}
static void list_fill(void) {
    lv_obj_clean(t_list);
    list_add(TONE_OFF, "Off (no sound)");
    char n[HX_TONE_NAME + 1];
    for (int i = 0; i < tone_builtin_count(); i++) { tone_name(i, n, sizeof n); list_add(i, n); }
    lv_obj_t *h = lv_list_add_text(t_list, "YOUR TONES");
    lv_obj_set_style_text_font(h, &hx_f14, 0); lv_obj_set_style_text_color(h, C_DIM, 0); lv_obj_set_style_bg_color(h, C_CARD, 0);
    int k = 0;
    for (int i = 0; i < TONE_USER_MAX; i++) if (tone_name(TONE_USER0 + i, n, sizeof n)) { list_add(TONE_USER0 + i, n); k++; }
    if (!k) { lv_obj_t *t = lv_list_add_text(t_list, "None yet. Tap New tone."); lv_obj_set_style_text_color(t, C_MUTE, 0); lv_obj_set_style_bg_color(t, C_CARD, 0); }
}

// ---- editor ----
static void e_draw(void) {
    for (int c = 0; c < HX_ED_STEPS; c++) for (int r = 0; r < HX_ED_ROWS; r++) {
        uint32_t id = (uint32_t)((HX_ED_ROWS - 1 - r) * HX_ED_STEPS + c);           // top row = highest note
        if (e_steps[c] == r) lv_buttonmatrix_set_button_ctrl(e_bm, id, LV_BUTTONMATRIX_CTRL_CHECKED);
        else lv_buttonmatrix_clear_button_ctrl(e_bm, id, LV_BUTTONMATRIX_CTRL_CHECKED);
    }
}
static void e_bpm_label(void) { char b[24]; snprintf(b, sizeof b, "%d BPM", (int)lv_slider_get_value(e_bpm)); lv_label_set_text(e_bpml, b); }
static void e_open(int slot) {
    memset(e_steps, -1, sizeof e_steps); e_slot = slot;
    int bpm = 160; char name[HX_TONE_NAME + 1] = "";
    if (slot >= 0) {
        hx_note_t t[HX_TONE_NOTES]; const char *s = tone_text(TONE_USER0 + slot, NULL, 0);
        int n = s ? hx_rtttl_parse(s, HX_TONE_LEN + 1, name, sizeof name, t, HX_TONE_NOTES) : -1;
        if (n < 1 || !hx_rtttl_to_steps(t, n, e_steps)) { toast("This tone was made elsewhere: it can be played and picked, not edited"); return; }
        bpm = hx_rtttl_bpm(t[0].ms);
    } else e_steps[0] = 0, e_steps[1] = 2, e_steps[2] = 4;                         // a start: C E G
    if (bpm < 60) bpm = 60;
    if (bpm > 300) bpm = 300;
    lv_slider_set_value(e_bpm, bpm, LV_ANIM_OFF); e_bpm_label();
    lv_textarea_set_text(e_name, name);
    e_draw();
    lv_obj_remove_flag(e_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(e_ov, -1);
}
static bool e_make(char *out, size_t n) {
    const char *nm = lv_textarea_get_text(e_name);
    return hx_rtttl_make(nm && nm[0] ? nm : "Mine", (int)lv_slider_get_value(e_bpm), e_steps, out, n);
}
static void e_bm_cb(lv_event_t *) {
    uint32_t id = lv_buttonmatrix_get_selected_button(e_bm);
    if (id == LV_BUTTONMATRIX_BUTTON_NONE || id >= HX_ED_ROWS * HX_ED_STEPS) return;
    int c = (int)(id % HX_ED_STEPS), r = HX_ED_ROWS - 1 - (int)(id / HX_ED_STEPS);
    e_steps[c] = e_steps[c] == r ? -1 : (int8_t)r;                                  // one note per step; tap again = rest
    e_draw();
    if (e_steps[c] >= 0) {                                                          // hear the note
        static const int8_t semi[HX_ED_ROWS] = { 0, 2, 4, 5, 7, 9, 11, 12 };
        hw_sound_stop(); hw_note(hx_note_hz(semi[r] % 12, 5 + semi[r] / 12), 120, tone_wave(), tone_vol());
    }
}
static void e_play_cb(lv_event_t *) { char t[HX_TONE_LEN + 1]; if (!e_make(t, sizeof t) || !tone_play_text(t)) toast("Place at least one note"); }
static void e_save_cb(lv_event_t *) {
    char t[HX_TONE_LEN + 1];
    if (!e_make(t, sizeof t)) { toast("Place at least one note"); return; }
    int s = tone_user_save(e_slot, t);
    if (s < 0) { toast("All 8 of your tone slots are used. Delete one first."); return; }
    kb_hide(); lv_obj_add_flag(e_ov, LV_OBJ_FLAG_HIDDEN);
    tone_assign(t_event, TONE_USER0 + s);
    list_fill(); ev_marks(); side(TONE_USER0 + s);
    char m[80]; snprintf(m, sizeof m, "Saved, and set for %s", tone_event_name(t_event)); toast(m);
}
static void e_build(lv_obj_t *scr) {
    e_ov = lv_obj_create(scr);
    lv_obj_set_size(e_ov, 1024, 600); lv_obj_set_pos(e_ov, 0, 0);
    lv_obj_set_style_bg_color(e_ov, C_BG, 0); lv_obj_set_style_border_width(e_ov, 0, 0); lv_obj_set_style_radius(e_ov, 0, 0);
    lv_obj_remove_flag(e_ov, LV_OBJ_FLAG_SCROLLABLE);
    text(e_ov, &hx_ox24, C_ACC, 20, 14, "Make a tone");
    text(e_ov, &hx_f14, C_DIM, 20, 50, "Tap a square to place a note. One note per step; an empty step is a rest.");
    button(e_ov, 862, 14, 140, 48, "Cancel", [](lv_event_t *) { kb_hide(); hw_sound_stop(); lv_obj_add_flag(e_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);
    static const char *rown[HX_ED_ROWS] = { "C6", "B5", "A5", "G5", "F5", "E5", "D5", "C5" };   // top to bottom
    int k = 0;
    for (int r = 0; r < HX_ED_ROWS; r++) {
        text(e_ov, &hx_mono14, C_DIM, 22, 86 + r * 44 + 14, rown[r]);
        for (int c = 0; c < HX_ED_STEPS; c++) e_map[k++] = " ";
        e_map[k++] = r < HX_ED_ROWS - 1 ? "\n" : "";
    }
    e_bm = lv_buttonmatrix_create(e_ov);
    lv_buttonmatrix_set_map(e_bm, e_map);
    lv_obj_set_pos(e_bm, 60, 80); lv_obj_set_size(e_bm, 944, 360);
    lv_buttonmatrix_set_button_ctrl_all(e_bm, LV_BUTTONMATRIX_CTRL_NO_REPEAT);
    lv_obj_set_style_pad_all(e_bm, 4, 0); lv_obj_set_style_pad_gap(e_bm, 4, 0);
    lv_obj_set_style_bg_color(e_bm, C_CARD, 0); lv_obj_set_style_border_color(e_bm, C_LINE, 0);
    lv_obj_set_style_bg_color(e_bm, C_BG, LV_PART_ITEMS); lv_obj_set_style_radius(e_bm, 4, LV_PART_ITEMS);
    lv_obj_set_style_border_width(e_bm, 1, LV_PART_ITEMS); lv_obj_set_style_border_color(e_bm, C_LINE, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(e_bm, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(e_bm, C_ACC, (lv_style_selector_t)LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_add_event_cb(e_bm, e_bm_cb, LV_EVENT_VALUE_CHANGED, NULL);
    for (int c = 0; c < HX_ED_STEPS; c += 4) {                                      // beat marks under the grid
        char b[4]; snprintf(b, sizeof b, "%d", c / 4 + 1);
        text(e_ov, &hx_mono12, C_MUTE, 60 + 8 + c * 59, 444, b);
    }
    text(e_ov, &hx_f14, C_DIM, 20, 470, "Name");
    e_name = field(e_ov, 20, 490, 260, "Mine", HX_TONE_NAME);
    lv_textarea_set_accepted_chars(e_name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -");
    text(e_ov, &hx_f14, C_DIM, 300, 470, "Speed");
    e_bpm = lv_slider_create(e_ov); lv_obj_set_pos(e_bpm, 300, 510); lv_obj_set_size(e_bpm, 250, 12);
    lv_slider_set_range(e_bpm, 60, 300); lv_obj_set_ext_click_area(e_bpm, 20);
    lv_obj_add_event_cb(e_bpm, [](lv_event_t *) { e_bpm_label(); }, LV_EVENT_VALUE_CHANGED, NULL);
    e_bpml = text(e_ov, &hx_f16, C_TEXT, 566, 503, "");
    button(e_ov, 670, 490, 150, 52, LV_SYMBOL_PLAY " Play", e_play_cb, NULL, false);
    button(e_ov, 834, 490, 170, 52, LV_SYMBOL_SAVE " Save", e_save_cb, NULL, true);
    lv_obj_add_flag(e_ov, LV_OBJ_FLAG_HIDDEN);
}

// ---- main pop-up ----
static void del_do(void) {
    int s = t_pick - TONE_USER0;
    tone_user_delete(s); list_fill(); ev_marks(); side(tone_for(t_event)); toast("Tone deleted");
}
void tones_open(void) {
    lv_dropdown_set_selected(t_wave, tone_wave());
    lv_slider_set_value(t_vol, tone_vol(), LV_ANIM_OFF);
    list_fill(); ev_marks(); side(tone_for(t_event));
    lv_obj_remove_flag(t_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(t_ov, -1);
}
void tones_build(lv_obj_t *scr) {
    t_ov = lv_obj_create(scr);
    lv_obj_set_size(t_ov, 1024, 600); lv_obj_set_pos(t_ov, 0, 0);
    lv_obj_set_style_bg_color(t_ov, C_BG, 0); lv_obj_set_style_border_width(t_ov, 0, 0); lv_obj_set_style_radius(t_ov, 0, 0);
    lv_obj_remove_flag(t_ov, LV_OBJ_FLAG_SCROLLABLE);
    text(t_ov, &hx_ox24, C_ACC, 20, 14, "Notification tones");
    text(t_ov, &hx_f14, C_DIM, 20, 50, "Pick an event on the left, then tap a tone to hear it and use it.");
    button(t_ov, 862, 14, 140, 48, "Close", [](lv_event_t *) { lv_dropdown_close(t_wave); hw_sound_stop(); lv_obj_add_flag(t_ov, LV_OBJ_FLAG_HIDDEN); }, NULL, false);

    for (int e = 0; e < TE_COUNT; e++) {
        lv_obj_t *b = lv_button_create(t_ov);
        lv_obj_set_pos(b, 20, 80 + e * 76); lv_obj_set_size(b, 300, 66);
        lv_obj_set_style_radius(b, RAD, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_border_width(b, 1, 0);
        text(b, &hx_f18, C_TEXT, 4, 2, tone_event_name(e));
        t_evsub[e] = text(b, &hx_f14, C_DIM, 4, 28, "");
        lv_obj_add_event_cb(b, event_cb, LV_EVENT_CLICKED, (void *)(intptr_t)e);
        t_ev[e] = b;
    }
    lv_obj_t *s = box(t_ov, 20, 318, 300, 262, C_CARD);
    hud_label(s, 0, 0, "SOUND");
    text(s, &hx_f14, C_DIM, 0, 30, "Waveform");
    t_wave = lv_dropdown_create(s); lv_obj_set_pos(t_wave, 0, 50); lv_obj_set_size(t_wave, 260, 48);
    lv_dropdown_set_options(t_wave, "Soft (sine)\nBright (square)\nMellow (triangle)");
    lv_obj_set_style_text_font(t_wave, &hx_f18, 0);
    lv_obj_t *dl = lv_dropdown_get_list(t_wave); lv_obj_set_style_text_font(dl, &hx_f18, 0); lv_obj_set_style_text_line_space(dl, 24, 0);
    lv_obj_add_event_cb(t_wave, [](lv_event_t *) { tone_set_wave((uint8_t)lv_dropdown_get_selected(t_wave)); tone_event(t_event); }, LV_EVENT_VALUE_CHANGED, NULL);
    text(s, &hx_f14, C_DIM, 0, 116, "Volume");
    t_vol = lv_slider_create(s); lv_obj_set_pos(t_vol, 4, 146); lv_obj_set_size(t_vol, 250, 12);
    lv_slider_set_range(t_vol, 5, 100); lv_obj_set_ext_click_area(t_vol, 20);
    lv_obj_add_event_cb(t_vol, [](lv_event_t *) { tone_set_vol((uint8_t)lv_slider_get_value(t_vol)); tone_event(t_event); }, LV_EVENT_RELEASED, NULL);
    text(s, &hx_f14, C_MUTE, 0, 180, "The Message chime switch in Settings\nturns every tone off.");

    t_list = lv_list_create(t_ov);
    lv_obj_set_pos(t_list, 340, 80); lv_obj_set_size(t_list, 330, 500);
    lv_obj_set_style_bg_color(t_list, C_CARD, 0); lv_obj_set_style_border_color(t_list, C_LINE, 0); lv_obj_set_style_radius(t_list, RAD, 0);

    lv_obj_t *r = box(t_ov, 690, 80, 314, 500, C_CARD);
    hud_label(r, 0, 0, "TONE");
    t_sel_name = text(r, &hx_f24, C_TEXT, 0, 28, "");
    t_sel_note = text(r, &hx_f14, C_DIM, 0, 66, ""); lv_obj_set_width(t_sel_note, 280); lv_label_set_long_mode(t_sel_note, LV_LABEL_LONG_MODE_WRAP);
    button(r, 0, 110, 136, 52, LV_SYMBOL_PLAY " Play", [](lv_event_t *) { if (t_pick != TONE_OFF && t_pick >= 0) tone_play_id(t_pick); }, NULL, false);
    t_edit_b = button(r, 146, 110, 136, 52, LV_SYMBOL_EDIT " Edit", [](lv_event_t *) { e_open(t_pick - TONE_USER0); }, NULL, false);
    t_del_b = button(r, 0, 172, 282, 52, LV_SYMBOL_TRASH " Delete", [](lv_event_t *) {
        confirm_danger("Delete this tone?", "Events using it go back to their default tone.", "Delete", del_do); }, NULL, false);
    button(r, 0, 400, 282, 56, LV_SYMBOL_PLUS " New tone", [](lv_event_t *) {
        if (tone_user_used() >= TONE_USER_MAX) { toast("All 8 of your tone slots are used. Delete one first."); return; }
        e_open(-1); }, NULL, true);
    lv_obj_add_flag(t_ov, LV_OBJ_FLAG_HIDDEN);
    e_build(scr);
}
