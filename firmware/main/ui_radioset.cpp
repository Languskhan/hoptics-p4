// Radio settings pop-up: pick a MeshCore preset or enter checked custom values, then apply (retunes in place).
#include "ui_int.h"

static lv_obj_t *o_ov, *o_list, *o_freq, *o_bw, *o_sf, *o_cr, *o_band, *o_tx, *o_txv, *o_ph, *o_note, *o_now;
static lv_obj_t *o_row[HX_PRESET_N + 1];
static int o_sel;                       // preset index, or HX_PRESET_N for Custom
static bool o_filling;                  // writing the fields ourselves: don't flip to Custom

static lv_obj_t *mk_dd(lv_obj_t *p, int x, int y, int w, const char *opts) {
    lv_obj_t *d = lv_dropdown_create(p); lv_obj_set_pos(d, x, y); lv_obj_set_size(d, w, 48);
    lv_dropdown_set_options(d, opts);
    lv_obj_set_style_text_font(d, &hx_f18, 0);
    lv_obj_t *l = lv_dropdown_get_list(d);                   // rows at least 44 px tall to tap
    lv_obj_set_style_text_font(l, &hx_f18, 0); lv_obj_set_style_text_line_space(l, 24, 0); lv_obj_set_style_max_height(l, 330, 0);
    return d;
}
static int bw_index(float bw) { for (int i = 0; i < HX_BW_N; i++) if (fabsf(HX_BWS[i] - bw) < 0.01f) return i; return 0; }

// fields -> settings (false: frequency isn't a number)
static bool read_fields(hx_radio_cfg_t *c) {
    memset(c, 0, sizeof *c);
    const char *t = lv_textarea_get_text(o_freq); char *end = NULL;
    double f = t ? strtod(t, &end) : 0;
    if (!t || end == t || *end) return false;
    c->ver = HX_RADIO_VER;
    c->freq = (float)f;
    c->bw = HX_BWS[lv_dropdown_get_selected(o_bw) % HX_BW_N];
    c->sf = (uint8_t)(7 + lv_dropdown_get_selected(o_sf));
    c->cr = (uint8_t)(5 + lv_dropdown_get_selected(o_cr));
    c->band = (uint8_t)lv_dropdown_get_selected(o_band);
    c->tx = (int8_t)lv_slider_get_value(o_tx);
    c->path_hash = (uint8_t)(1 + lv_dropdown_get_selected(o_ph));
    c->preset = o_sel < HX_PRESET_N ? (uint8_t)o_sel : HX_PRESET_CUSTOM;
    return true;
}
static void marks(void) {
    for (int i = 0; i <= HX_PRESET_N; i++) {
        bool on = i == o_sel;
        lv_obj_set_style_bg_color(o_row[i], on ? lv_color_mix(C_ACC, C_CARD, 70) : C_CARD, 0);
        lv_obj_set_style_text_color(o_row[i], on ? C_TEXT : C_DIM, 0);
    }
}
static void check_note(void) {
    hx_radio_cfg_t c; char err[96];
    if (!read_fields(&c)) { text_color_if(o_note, C_WARN); set_text_if(o_note, "Type the frequency in MHz, like 910.525"); return; }
    if (!hx_radio_check(&c, err, sizeof err)) { text_color_if(o_note, C_WARN); set_text_if(o_note, err); return; }
    hx_radio_cfg_t now; hx_radio_get(&now);
    char b[160];
    if (c.band == RB_EU868) snprintf(b, sizeof b, "868 MHz needs an 868 MHz radio module and antenna. The usual CrowPanel LoRa module is 915 MHz.");
    else if (!hx_radio_same_air(&c, &now)) snprintf(b, sizeof b, "Frequency, bandwidth and SF must match your local mesh, or you will hear nobody.");
    else snprintf(b, sizeof b, "Same channel as now. Coding rate, TX power and path hash size don't need to match the mesh.");
    text_color_if(o_note, c.band == RB_EU868 ? C_WARN : C_MUTE); set_text_if(o_note, b);
}
static void fill(const hx_radio_cfg_t &c) {
    o_filling = true;
    char f[16]; snprintf(f, sizeof f, "%.3f", (double)c.freq); lv_textarea_set_text(o_freq, f);
    lv_dropdown_set_selected(o_bw, (uint32_t)bw_index(c.bw));
    lv_dropdown_set_selected(o_sf, (uint32_t)(c.sf >= 7 && c.sf <= 12 ? c.sf - 7 : 2));
    lv_dropdown_set_selected(o_cr, (uint32_t)(c.cr >= 5 && c.cr <= 8 ? c.cr - 5 : 0));
    lv_dropdown_set_selected(o_band, (uint32_t)(c.band < HX_BAND_N ? c.band : 0));
    lv_slider_set_value(o_tx, c.tx, LV_ANIM_OFF);
    char t[16]; snprintf(t, sizeof t, "%d dBm", c.tx); lv_label_set_text(o_txv, t);
    lv_dropdown_set_selected(o_ph, (uint32_t)(c.path_hash >= 1 && c.path_hash <= 3 ? c.path_hash - 1 : 1));
    o_filling = false;
    check_note();
}
static void pick_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i > HX_PRESET_N) return;
    o_sel = i; marks();
    if (i == HX_PRESET_N) { check_note(); return; }                   // Custom: keep the fields as they are
    hx_radio_cfg_t c; if (!read_fields(&c)) { hx_radio_get(&c); }
    hx_radio_cfg_t p = hx_radio_from_preset(i, c.tx, c.path_hash);   // TX power and path hash size are yours
    if (p.tx < HX_TX_MIN || p.tx > HX_TX_MAX) p.tx = HX_TX_MAX;
    if (p.path_hash < 1 || p.path_hash > 3) p.path_hash = 2;
    fill(p);
}
// A change to an air setting turns the choice into Custom, unless it lands exactly on a preset.
static void field_cb(lv_event_t *e) {
    if (o_filling) return;
    lv_obj_t *t = (lv_obj_t *)lv_event_get_target(e);
    if (t == o_tx) { char b[16]; snprintf(b, sizeof b, "%d dBm", (int)lv_slider_get_value(o_tx)); lv_label_set_text(o_txv, b); check_note(); return; }
    if (t != o_cr && t != o_ph) {
        hx_radio_cfg_t c;
        int m = read_fields(&c) ? hx_radio_match(c.freq, c.bw, c.sf) : -1;
        o_sel = m >= 0 && (o_sel == m || o_sel == HX_PRESET_N) ? m : HX_PRESET_N;
        if (m >= 0 && t != o_band) { o_filling = true; lv_dropdown_set_selected(o_band, HX_PRESETS[m].band); o_filling = false; }
        marks();
    }
    check_note();
}
static void close_ov(void) {
    kb_hide();
    lv_dropdown_close(o_bw); lv_dropdown_close(o_sf); lv_dropdown_close(o_cr); lv_dropdown_close(o_band); lv_dropdown_close(o_ph);
    lv_obj_add_flag(o_ov, LV_OBJ_FLAG_HIDDEN);
}
static hx_radio_cfg_t o_want;
static void apply_do(void) {
    char err[96];
    if (!hx_radio_set(&o_want, err, sizeof err)) { toast(err); return; }
    close_ov();
    toast("Retuning the radio. Settings are saved.");
}
static void apply_cb(lv_event_t *) {
    char err[96];
    if (!read_fields(&o_want)) { toast("Type the frequency in MHz, like 910.525"); return; }
    if (!hx_radio_check(&o_want, err, sizeof err)) { toast(err); return; }
    hx_radio_cfg_t now; hx_radio_get(&now);
    if (!memcmp(&now, &o_want, sizeof now)) { close_ov(); toast("No change"); return; }
    char t[200];
    snprintf(t, sizeof t, "%s: %.3f MHz, %.1f kHz, SF%u, CR 4/%u, %d dBm, %u-byte path hash.\n\nNodes on other settings won't hear this console.",
             o_want.preset < HX_PRESET_N ? HX_PRESETS[o_want.preset].name : "Custom", (double)o_want.freq, (double)o_want.bw,
             o_want.sf, o_want.cr, o_want.tx, o_want.path_hash);
    confirm("Change radio settings?", t, "Apply", apply_do);
}

void radioset_open(void) {
    hx_radio_cfg_t c; hx_radio_get(&c);
    o_sel = c.preset < HX_PRESET_N ? c.preset : HX_PRESET_N;
    marks(); fill(c);
    char b[96]; snprintf(b, sizeof b, "In use: %s, %.3f MHz", c.preset < HX_PRESET_N ? HX_PRESETS[c.preset].name : "Custom", (double)c.freq);
    set_text_if(o_now, b);
    lv_obj_remove_flag(o_ov, LV_OBJ_FLAG_HIDDEN); lv_obj_move_to_index(o_ov, -1);
    if (o_sel < HX_PRESET_N) lv_obj_scroll_to_view(o_row[o_sel], LV_ANIM_OFF);
}

void radioset_build(lv_obj_t *scr) {
    o_ov = lv_obj_create(scr);
    lv_obj_set_size(o_ov, 1024, 600); lv_obj_set_pos(o_ov, 0, 0);
    lv_obj_set_style_bg_color(o_ov, C_BG, 0); lv_obj_set_style_border_width(o_ov, 0, 0); lv_obj_set_style_radius(o_ov, 0, 0);
    lv_obj_remove_flag(o_ov, LV_OBJ_FLAG_SCROLLABLE);
    text(o_ov, &hx_ox24, C_ACC, 20, 14, "Radio settings");
    o_now = text(o_ov, &hx_f16, C_DIM, 20, 50, "");
    button(o_ov, 862, 14, 140, 48, "Close", [](lv_event_t *) { close_ov(); }, NULL, false);

    o_list = lv_list_create(o_ov);
    lv_obj_set_pos(o_list, 20, 80); lv_obj_set_size(o_list, 360, 500);
    lv_obj_set_style_bg_color(o_list, C_CARD, 0); lv_obj_set_style_border_color(o_list, C_LINE, 0); lv_obj_set_style_radius(o_list, RAD, 0);
    for (int i = 0; i <= HX_PRESET_N; i++) {
        lv_obj_t *b = lv_list_add_button(o_list, NULL, i < HX_PRESET_N ? HX_PRESETS[i].name : "Custom");
        lv_obj_set_style_text_font(b, &hx_f18, 0); lv_obj_set_style_min_height(b, 48, 0);
        lv_obj_add_event_cb(b, pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        o_row[i] = b;
    }

    lv_obj_t *r = box(o_ov, 396, 80, 608, 500, C_CARD);
    hud_label(r, 0, 0, "MUST MATCH THE MESH");
    text(r, &hx_f14, C_DIM, 0, 30, "Frequency, MHz");
    o_freq = field(r, 0, 50, 180, "910.525", 10);
    lv_textarea_set_accepted_chars(o_freq, "0123456789.");
    lv_obj_add_event_cb(o_freq, field_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(o_freq, [](lv_event_t *) { kb_hide(); }, LV_EVENT_READY, NULL);
    text(r, &hx_f14, C_DIM, 196, 30, "Bandwidth, kHz");
    o_bw = mk_dd(r, 196, 50, 170, "62.5\n125\n250\n500");
    text(r, &hx_f14, C_DIM, 382, 30, "Spreading factor");
    o_sf = mk_dd(r, 382, 50, 190, "SF7\nSF8\nSF9\nSF10\nSF11\nSF12");
    text(r, &hx_f14, C_DIM, 0, 112, "Band (legal limits checked against it)");
    o_band = mk_dd(r, 0, 132, 366, "US 902-928 MHz\nEU 863-870 MHz\nAU 915-928 MHz\nNZ 915-928 MHz\nVN 920-923 MHz");

    hud_label(r, 0, 202, "YOURS ONLY (NEED NOT MATCH)");
    text(r, &hx_f14, C_DIM, 0, 232, "Coding rate");
    o_cr = mk_dd(r, 0, 252, 170, "4/5\n4/6\n4/7\n4/8");
    text(r, &hx_f14, C_DIM, 196, 232, "Path hash size");
    o_ph = mk_dd(r, 196, 252, 170, "1 byte\n2 bytes\n3 bytes");
    text(r, &hx_f14, C_DIM, 0, 318, "TX power");
    o_txv = text(r, &hx_f16, C_TEXT, 480, 316, "");
    o_tx = lv_slider_create(r); lv_obj_set_pos(o_tx, 110, 324); lv_obj_set_size(o_tx, 350, 12);
    lv_slider_set_range(o_tx, HX_TX_MIN, HX_TX_MAX); lv_obj_set_ext_click_area(o_tx, 20);

    lv_obj_t *dd[] = { o_bw, o_sf, o_band, o_cr, o_ph };
    for (lv_obj_t *d : dd) lv_obj_add_event_cb(d, field_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(o_tx, field_cb, LV_EVENT_VALUE_CHANGED, NULL);

    o_note = text(r, &hx_f14, C_MUTE, 0, 360, "");
    lv_obj_set_width(o_note, 572); lv_label_set_long_mode(o_note, LV_LABEL_LONG_MODE_WRAP);
    button(r, 392, 412, 180, 52, "Apply", apply_cb, NULL, true);
    lv_obj_add_flag(o_ov, LV_OBJ_FLAG_HIDDEN);
}
