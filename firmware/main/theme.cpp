// Colour themes and the generated HUD background (see theme.h).
#include <string.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"
#include "theme.h"
#include "driver/jpeg_decode.h"
#include "src/themes/lv_theme_private.h"   // LVGL 9.2+: lv_theme_t is opaque; the child theme below copies one

static const hx_theme_t THEMES[] = {
    // name           bg        rail      card      line      text      dim       mute      soft      faint
    //                acc       ok        good      warn      bad       mine      on_acc    opa  grid  hud   night
    //                art  radius  chrome_opa  acc2
    // Contrast (WCAG, on the card as drawn over the background): text >= 8:1, dim >= 5:1, mute >= 4.5:1,
    // on_acc on acc >= 5:1. Night red keeps every colour red/orange (no white, blue or green) for dark-adapted eyes;
    // its good / warn / bad step down in lightness as well as hue (pale amber 13.7:1, orange 7:1, red 5.2:1 on the
    // card) so they stay apart when the hue differences are small.
    {"Hoptics HUD",   0x050B13, 0x03080E, 0x0C1C2B, 0x1B3A52, 0xE6F4FF, 0x8FA6BB, 0x7790A6, 0xBFD6E6, 0x3D5366,
                      0x43D9FF, 0x8FA6BB, 0x3DFFA8, 0xFFB23D, 0xFF4D6A, 0x0C3A52, 0x04121C, 200, true,  true,  false, 0, 6, 255, 0},
    {"Night red",     0x080202, 0x050101, 0x1A0707, 0x3A1414, 0xFF8F80, 0xD06E62, 0xB06056, 0xEA8474, 0x5A2420,
                      0xFF4433, 0xD06E62, 0xFFD27A, 0xF07A1E, 0xFF2A2A, 0x3A0F0B, 0x140302, 210, true,  true,  true, 0, 6, 255, 0},
    {"Phosphor",      0x020A05, 0x010603, 0x081A0F, 0x16402A, 0xD8FFE6, 0x7FB894, 0x5F927A, 0xB4E8C6, 0x2E5A40,
                      0x3DFF8C, 0x7FB894, 0x9DFF3D, 0xFFD23D, 0xFF5A5A, 0x0A3A20, 0x021208, 200, true,  true,  false, 0, 6, 255, 0},
    {"Amber ops",     0x0B0803, 0x070502, 0x1C150A, 0x3F3018, 0xFFEFD6, 0xBFA582, 0x947E5F, 0xE6D2B0, 0x5C4B30,
                      0xFFB23D, 0xBFA582, 0x9BE36B, 0xFF8A3D, 0xFF4D4D, 0x3F2A0A, 0x1A0F02, 200, true,  true,  false, 0, 6, 255, 0},
    {"Classic",       0x15181C, 0x101316, 0x1F2328, 0x2E343B, 0xE8EAED, 0xA0A8B2, 0x8A939D, 0xC3C9D0, 0x5A636D,
                      0x5CC8F0, 0xA0A8B2, 0x7FE3A5, 0xF2A93B, 0xF0616D, 0x0E3A4A, 0x15181C, 255, false, false, false, 0, 6, 255, 0},
    // Rich themes: a background picture with glass cards over it (translucent fill, rounder corners, a see-through
    // rail and top bar) and primary buttons that fade between two accents. The card colours are chosen so text
    // keeps the same contrast targets over the darkest and the brightest part of each picture.
    {"Holo Terrain",  0x03060D, 0x050A18, 0x0C1634, 0x2A3F7A, 0xEAF6FF, 0xA9BDE6, 0x8DA2CF, 0xC6D6F5, 0x3A4C80,
                      0x5CF2FF, 0xA9BDE6, 0x3DFFA8, 0xFFB13B, 0xFF5C7A, 0x15386A, 0x031022, 150, false, false, false,
                      HX_ART_HOLO, 14, 170, 0x8A7BFF},
    {"Aurora Glass",  0x07061A, 0x0C0A26, 0x1A1748, 0x4C4794, 0xFFFFFF, 0xCFCBF2, 0xB3AEE0, 0xE2DFFA, 0x544E96,
                      0x6FF2DA, 0xCFCBF2, 0x7CF2A8, 0xFFD166, 0xFF7A96, 0x26306A, 0x06201C, 150, false, false, false,
                      HX_ART_AURORA, 18, 170, 0xB79CFF},
    {"Orbital",       0x000208, 0x020818, 0x091633, 0x22407A, 0xE8F1FF, 0xA8BCDD, 0x8BA1C6, 0xCAD8F0, 0x30477A,
                      0x7FB8FF, 0xA8BCDD, 0x6FE3A5, 0xFFD166, 0xFF6B7A, 0x14305E, 0x020A1C, 160, false, false, false,
                      HX_ART_ORBITAL, 12, 180, 0x9C8CFF},
    {"Dot Matrix",    0x0A0A0A, 0x0A0A0A, 0x151515, 0x2C2C2C, 0xF2F2EE, 0xB0B0AA, 0x96968F, 0xD6D6D0, 0x3C3C3C,
                      0xFF3B30, 0xB0B0AA, 0x7FE3A5, 0xFFB13B, 0xFF7A70, 0x3A1512, 0x0A0A0A, 235, false, false, false,
                      HX_ART_DOTS, 22, 235, 0},
};
#define N_THEMES ((int)(sizeof THEMES / sizeof THEMES[0]))
static int s_cur;

extern "C" const hx_theme_t *hx_th(void) { return &THEMES[s_cur]; }
extern "C" int hx_theme_count(void) { return N_THEMES; }
extern "C" const hx_theme_t *hx_theme_at(int i) { return (i >= 0 && i < N_THEMES) ? &THEMES[i] : &THEMES[0]; }
extern "C" int hx_theme_saved(void) {
    nvs_handle_t h; uint8_t v = 0;
    if (nvs_open("hxui", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, "theme", &v); nvs_close(h); }
    return v < N_THEMES ? v : 0;                         // never trust a stored index
}
extern "C" void hx_theme_save(int i) {
    if (i < 0 || i >= N_THEMES) return;
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, "theme", (uint8_t)i); nvs_commit(h); nvs_close(h); }
}
extern "C" void hx_theme_load(void) { s_cur = hx_theme_saved(); }

// ---------------- background ----------------
static inline uint16_t rgb565(uint32_t c) { return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F)); }
static inline uint32_t mix(uint32_t a, uint32_t b, float t) {     // a -> b by t (0..1), per channel
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    uint32_t r = 0;
    for (int s = 0; s < 24; s += 8) { float x = ((a >> s) & 255) * (1 - t) + ((b >> s) & 255) * t; r |= ((uint32_t)(x + 0.5f) & 255) << s; }
    return r;
}
static void plot(uint16_t *px, int x, int y, uint32_t base, uint32_t col, float a) {
    if ((unsigned)x >= 1024 || (unsigned)y >= 600) return;
    (void)base; uint16_t o = px[y * 1024 + x];
    // unpack the current pixel, blend toward col
    uint32_t cur = ((uint32_t)(o & 0xF800) << 8) | ((uint32_t)(o & 0x07E0) << 5) | ((uint32_t)(o & 0x001F) << 3);
    px[y * 1024 + x] = rgb565(mix(cur, col, a));
}
static void line(uint16_t *px, float x0, float y0, float x1, float y1, uint32_t col, float a) {
    float dx = x1 - x0, dy = y1 - y0; int n = (int)(fabsf(dx) > fabsf(dy) ? fabsf(dx) : fabsf(dy)) + 1;
    for (int i = 0; i <= n; i++) plot(px, (int)(x0 + dx * i / n + 0.5f), (int)(y0 + dy * i / n + 0.5f), 0, col, a);
}
// Background pictures: baseline 4:4:4 JPEGs, exactly 1024x600, built into the firmware (EMBED_FILES main/art).
extern const uint8_t art_holo_s[] asm("_binary_holo_jpg_start");       extern const uint8_t art_holo_e[] asm("_binary_holo_jpg_end");
extern const uint8_t art_aurora_s[] asm("_binary_aurora_jpg_start");   extern const uint8_t art_aurora_e[] asm("_binary_aurora_jpg_end");
extern const uint8_t art_orbital_s[] asm("_binary_orbital_jpg_start"); extern const uint8_t art_orbital_e[] asm("_binary_orbital_jpg_end");
extern const uint8_t art_dots_s[] asm("_binary_dots_jpg_start");       extern const uint8_t art_dots_e[] asm("_binary_dots_jpg_end");
// Decode the theme's picture into px (RGB565). Runs once at boot; the decoder engine and its two buffers (about
// 1.9 MB of PSRAM in all) are released before returning, so nothing stays allocated but the picture itself.
static bool decode_art(int art, uint16_t *px) {
    const uint8_t *b = NULL, *e = NULL;
    switch (art) {
    case HX_ART_HOLO: b = art_holo_s; e = art_holo_e; break;
    case HX_ART_AURORA: b = art_aurora_s; e = art_aurora_e; break;
    case HX_ART_ORBITAL: b = art_orbital_s; e = art_orbital_e; break;
    case HX_ART_DOTS: b = art_dots_s; e = art_dots_e; break;
    default: return false;
    }
    size_t n = (size_t)(e - b);
    if (n < 4 || n > 512 * 1024 || b[0] != 0xFF || b[1] != 0xD8) return false;
    jpeg_decode_picture_info_t pi = {};
    if (jpeg_decoder_get_info(b, (uint32_t)n, &pi) != ESP_OK || pi.width != 1024 || pi.height != 600) return false;
    jpeg_decoder_handle_t dec = NULL;
    jpeg_decode_engine_cfg_t ec = {}; ec.timeout_ms = 1000;
    if (jpeg_new_decoder_engine(&ec, &dec) != ESP_OK) return false;
    jpeg_decode_memory_alloc_cfg_t ic = {}; ic.buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER;
    jpeg_decode_memory_alloc_cfg_t oc = {}; oc.buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER;
    size_t in_n = 0, out_n = 0;
    uint8_t *in = (uint8_t *)jpeg_alloc_decoder_mem(n, &ic, &in_n);
    uint8_t *out = (uint8_t *)jpeg_alloc_decoder_mem(1024 * 600 * 3, &oc, &out_n);
    bool ok = false; uint32_t got = 0;
    if (in && out && in_n >= n && out_n >= 1024 * 600 * 3) {
        memcpy(in, b, n);
        jpeg_decode_cfg_t dc = {}; dc.output_format = JPEG_DECODE_OUT_FORMAT_RGB888; dc.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_RGB;
        if (jpeg_decoder_process(dec, &dc, in, (uint32_t)n, out, (uint32_t)out_n, &got) == ESP_OK && got >= 1024 * 600 * 3) {
            for (int i = 0; i < 1024 * 600; i++) {
                const uint8_t *p = out + 3 * i;
                px[i] = (uint16_t)(((p[0] & 0xF8) << 8) | ((p[1] & 0xFC) << 3) | (p[2] >> 3));
            }
            ok = true;
        }
    }
    if (in) heap_caps_free(in);
    if (out) heap_caps_free(out);
    jpeg_del_decoder_engine(dec);
    if (!ok) ESP_LOGW("THEME", "background picture didn't decode, plain background");
    return ok;
}
// The generated background of the classic themes: a glow, a hex grid and a few mesh links.
static void paint_grid(const hx_theme_t *t, uint16_t *px) {
    // radial glow toward the upper right, fading to the theme background at the edges
    uint32_t glow = mix(t->bg, t->acc, 0.10f), edge = mix(t->bg, 0x000000, 0.35f);
    for (int y = 0; y < 600; y++)
        for (int x = 0; x < 1024; x++) {
            float d = sqrtf((x - 700.f) * (x - 700.f) * 0.6f + (y - 170.f) * (y - 170.f)) / 700.f;
            px[y * 1024 + x] = rgb565(d < 0.5f ? mix(glow, t->bg, d / 0.5f) : mix(t->bg, edge, (d - 0.5f) / 0.7f));
        }
    // hex grid, brighter near the glow
    const float R = 22.f, W = R * 1.7320508f;
    for (int gy = -1; gy < 20; gy++)
        for (int gx = -1; gx < 32; gx++) {
            float cx = gx * W + ((gy & 1) ? W / 2 : 0), cy = gy * R * 1.5f;
            float d = sqrtf((cx - 720) * (cx - 720) + (cy - 180) * (cy - 180));
            float a = 0.16f - d / 4200.f; if (a < 0.045f) a = 0.045f;
            for (int k = 0; k < 6; k++) {
                float a0 = (float)M_PI / 3 * k + (float)M_PI / 6, a1 = a0 + (float)M_PI / 3;
                line(px, cx + R * cosf(a0), cy + R * sinf(a0), cx + R * cosf(a1), cy + R * sinf(a1), t->acc, a);
            }
        }
    // a few faint mesh links and nodes (fixed pseudo-random layout so every boot looks the same)
    uint32_t s = 7; float pt[26][2];
    for (int i = 0; i < 26; i++) { s = s * 1103515245u + 12345u; pt[i][0] = 120 + (s >> 16) % 900; s = s * 1103515245u + 12345u; pt[i][1] = 60 + (s >> 16) % 540; }
    for (int i = 0; i < 26; i++) for (int j = i + 1; j < 26; j++) {
        float dx = pt[i][0] - pt[j][0], dy = pt[i][1] - pt[j][1];
        if (dx * dx + dy * dy < 150 * 150) line(px, pt[i][0], pt[i][1], pt[j][0], pt[j][1], t->acc, 0.10f);
    }
    for (int i = 0; i < 26; i++) for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) plot(px, (int)pt[i][0] + dx, (int)pt[i][1] + dy, 0, t->acc, 0.30f);
}
static lv_image_dsc_t s_bg_dsc;
extern "C" void hx_theme_paint_bg(lv_obj_t *scr) {
    const hx_theme_t *t = hx_th();
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    if (!t->grid && !t->art) return;
    const size_t sz = 1024 * 600 * 2;
    // a picture also needs room for the decoder's buffers for a moment (about 1.9 MB)
    size_t need = sz + 4 * 1024 * 1024 + (t->art ? 2 * 1024 * 1024 : 0);
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < need) { ESP_LOGW("THEME", "PSRAM short, plain background"); return; }
    uint16_t *px = (uint16_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
    if (!px) return;
    if (t->art) { if (!decode_art(t->art, px)) { heap_caps_free(px); return; } }
    else paint_grid(t, px);

    memset(&s_bg_dsc, 0, sizeof s_bg_dsc);
    s_bg_dsc.header.magic = LV_IMAGE_HEADER_MAGIC; s_bg_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_bg_dsc.header.w = 1024; s_bg_dsc.header.h = 600; s_bg_dsc.header.stride = 1024 * 2;
    s_bg_dsc.data_size = sz; s_bg_dsc.data = (const uint8_t *)px;
    lv_obj_t *img = lv_image_create(scr);
    lv_image_set_src(img, &s_bg_dsc); lv_obj_set_pos(img, 0, 0);
    lv_obj_remove_flag(img, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_move_to_index(img, 0);
}

// HUD corner brackets: drawn by the card itself after its children (two rectangles per corner), so there are no
// extra objects, no child-index shifts and no dependence on the card's padding. Cheap: four small fills per redraw.
static void corners_draw(lv_event_t *e) {
    lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a; lv_obj_get_coords(o, &a);
    if (lv_area_get_width(&a) < 40 || lv_area_get_height(&a) < 30) return;
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(hx_th()->acc); d.bg_opa = LV_OPA_90; d.radius = 0;
    const int L = 14, T = 2;
    lv_area_t r[4] = {
        {a.x1, a.y1, a.x1 + L - 1, a.y1 + T - 1}, {a.x1, a.y1, a.x1 + T - 1, a.y1 + L - 1},              // top left
        {a.x2 - L + 1, a.y2 - T + 1, a.x2, a.y2}, {a.x2 - T + 1, a.y2 - L + 1, a.x2, a.y2},              // bottom right
    };
    for (int i = 0; i < 4; i++) lv_draw_rect(layer, &d, &r[i]);
}
extern "C" void hx_hud_corners(lv_obj_t *card) {
    if (!card || !hx_th()->hud) return;
    for (uint32_t i = 0; i < lv_obj_get_event_count(card); i++)            // only once per card
        if (lv_event_dsc_get_cb(lv_obj_get_event_dsc(card, i)) == corners_draw) return;
    lv_obj_add_event_cb(card, corners_draw, LV_EVENT_DRAW_POST, NULL);
}

// ---------------- LVGL's own widgets in the palette ----------------
// A child theme on top of LVGL's default theme: every keyboard, message box, switch, slider, list, text field,
// drop-down and plain button created after this gets the palette, with shared styles (no per-object cost).
static lv_theme_t s_lvth;
static lv_style_t st_txt, st_sb, st_btn, st_btn_pr, st_kb, st_kb_key, st_kb_key_pr, st_kb_key_ck, st_mb, st_mb_back,
                  st_track, st_acc_bg, st_knob, st_list, st_list_btn, st_list_txt, st_ta, st_ta_focus, st_ta_cursor,
                  st_ta_ph, st_dd_sel;
static void lvth_apply(lv_theme_t *, lv_obj_t *o) {
    // Labels keep inheriting their colour from the parent, and get no scrollbar style: a label's measured size is its
    // whole text, so a fixed-size label cut with "..." or CLIP counts as overflowing and would draw a scrollbar.
    // (Flags can't be changed here: the theme is applied before the constructor sets them.)
    if (lv_obj_check_type(o, &lv_label_class)) return;
    lv_obj_add_style(o, &st_txt, 0);
    lv_obj_add_style(o, &st_sb, LV_PART_SCROLLBAR);
    if (lv_obj_check_type(o, &lv_button_class) || lv_obj_check_type(o, &lv_msgbox_footer_button_class) ||
        lv_obj_check_type(o, &lv_msgbox_header_button_class)) {
        lv_obj_add_style(o, &st_btn, 0); lv_obj_add_style(o, &st_btn_pr, LV_STATE_PRESSED);
    } else if (lv_obj_check_type(o, &lv_keyboard_class)) {
        lv_obj_add_style(o, &st_kb, 0);
        lv_obj_add_style(o, &st_kb_key, LV_PART_ITEMS);
        lv_obj_add_style(o, &st_kb_key_pr, (lv_style_selector_t)LV_PART_ITEMS | LV_STATE_PRESSED);
        lv_obj_add_style(o, &st_kb_key_ck, (lv_style_selector_t)LV_PART_ITEMS | LV_STATE_CHECKED);
    } else if (lv_obj_check_type(o, &lv_msgbox_class)) {
        lv_obj_add_style(o, &st_mb, 0);
    } else if (lv_obj_check_type(o, &lv_msgbox_backdrop_class)) {
        lv_obj_add_style(o, &st_mb_back, 0);
    } else if (lv_obj_check_type(o, &lv_switch_class)) {
        lv_obj_add_style(o, &st_track, 0); lv_obj_add_style(o, &st_track, LV_PART_INDICATOR);
        lv_obj_add_style(o, &st_acc_bg, (lv_style_selector_t)LV_PART_INDICATOR | LV_STATE_CHECKED);
        lv_obj_add_style(o, &st_knob, LV_PART_KNOB);
    } else if (lv_obj_check_type(o, &lv_slider_class)) {
        lv_obj_add_style(o, &st_track, 0); lv_obj_add_style(o, &st_acc_bg, LV_PART_INDICATOR);
        lv_obj_add_style(o, &st_acc_bg, LV_PART_KNOB);
    } else if (lv_obj_check_type(o, &lv_list_class) || lv_obj_check_type(o, &lv_dropdownlist_class)) {
        lv_obj_add_style(o, &st_list, 0);
        lv_obj_add_style(o, &st_dd_sel, (lv_style_selector_t)LV_PART_SELECTED | LV_STATE_CHECKED);
    } else if (lv_obj_check_type(o, &lv_list_button_class)) {
        lv_obj_add_style(o, &st_list_btn, 0); lv_obj_add_style(o, &st_btn_pr, LV_STATE_PRESSED);
    } else if (lv_obj_check_type(o, &lv_list_text_class)) {
        lv_obj_add_style(o, &st_list_txt, 0);
    } else if (lv_obj_check_type(o, &lv_textarea_class) || lv_obj_check_type(o, &lv_dropdown_class)) {
        lv_obj_add_style(o, &st_ta, 0); lv_obj_add_style(o, &st_ta_focus, LV_STATE_FOCUSED);
        lv_obj_add_style(o, &st_ta_cursor, (lv_style_selector_t)LV_PART_CURSOR | LV_STATE_FOCUSED);
        lv_obj_add_style(o, &st_ta_ph, LV_PART_TEXTAREA_PLACEHOLDER);
    }
}
extern "C" void hx_theme_lvgl(const lv_font_t *font, const lv_font_t *key_font) {
    const hx_theme_t *t = hx_th();
    lv_color_t bg = lv_color_hex(t->bg), rail = lv_color_hex(t->rail), card = lv_color_hex(t->card), ln = lv_color_hex(t->line),
               tx = lv_color_hex(t->text), dim = lv_color_hex(t->dim), mute = lv_color_hex(t->mute), acc = lv_color_hex(t->acc),
               on = lv_color_hex(t->on_acc);
    lv_color_t acc_tint = lv_color_mix(acc, card, 64);             // about 25 % accent over the card colour
    lv_display_t *disp = lv_display_get_default();
    if (!disp) return;
    lv_theme_t *base = lv_theme_default_init(disp, acc, lv_color_hex(t->warn), true, font);   // dark mode: no button shadows
    const int32_t R = t->radius;

    lv_style_init(&st_txt); lv_style_set_text_color(&st_txt, tx);
    lv_style_init(&st_sb); lv_style_set_bg_color(&st_sb, ln); lv_style_set_bg_opa(&st_sb, LV_OPA_COVER);
    lv_style_set_width(&st_sb, 4); lv_style_set_radius(&st_sb, 2);
    lv_style_init(&st_btn); lv_style_set_bg_color(&st_btn, card); lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
    lv_style_set_border_width(&st_btn, 1); lv_style_set_border_color(&st_btn, ln); lv_style_set_radius(&st_btn, R);
    lv_style_set_shadow_width(&st_btn, 0); lv_style_set_text_color(&st_btn, tx);
    lv_style_init(&st_btn_pr); lv_style_set_bg_color(&st_btn_pr, acc_tint); lv_style_set_border_color(&st_btn_pr, acc);
    lv_style_init(&st_kb); lv_style_set_bg_color(&st_kb, rail); lv_style_set_bg_opa(&st_kb, LV_OPA_COVER);
    lv_style_set_border_width(&st_kb, 1); lv_style_set_border_side(&st_kb, LV_BORDER_SIDE_TOP); lv_style_set_border_color(&st_kb, acc);
    lv_style_set_radius(&st_kb, 0); lv_style_set_pad_all(&st_kb, 8); lv_style_set_pad_gap(&st_kb, 6);
    lv_style_init(&st_kb_key); lv_style_set_bg_color(&st_kb_key, card); lv_style_set_bg_opa(&st_kb_key, LV_OPA_COVER);
    lv_style_set_text_color(&st_kb_key, tx); lv_style_set_border_width(&st_kb_key, 1); lv_style_set_border_color(&st_kb_key, ln);
    lv_style_set_radius(&st_kb_key, R); lv_style_set_shadow_width(&st_kb_key, 0); lv_style_set_text_font(&st_kb_key, key_font);
    lv_style_init(&st_kb_key_pr); lv_style_set_bg_color(&st_kb_key_pr, acc); lv_style_set_text_color(&st_kb_key_pr, on);
    lv_style_init(&st_kb_key_ck); lv_style_set_bg_color(&st_kb_key_ck, lv_color_mix(ln, card, 128)); lv_style_set_text_color(&st_kb_key_ck, acc);
    lv_style_init(&st_mb); lv_style_set_bg_color(&st_mb, card); lv_style_set_bg_opa(&st_mb, LV_OPA_COVER);
    lv_style_set_border_width(&st_mb, 1); lv_style_set_border_color(&st_mb, acc); lv_style_set_radius(&st_mb, R);
    lv_style_set_shadow_width(&st_mb, 0); lv_style_set_text_color(&st_mb, tx); lv_style_set_pad_all(&st_mb, 8);
    lv_style_init(&st_mb_back); lv_style_set_bg_color(&st_mb_back, lv_color_black()); lv_style_set_bg_opa(&st_mb_back, LV_OPA_60);
    lv_style_init(&st_track); lv_style_set_bg_color(&st_track, ln); lv_style_set_bg_opa(&st_track, LV_OPA_COVER);
    lv_style_init(&st_acc_bg); lv_style_set_bg_color(&st_acc_bg, acc); lv_style_set_bg_opa(&st_acc_bg, LV_OPA_COVER);
    lv_style_init(&st_knob); lv_style_set_bg_color(&st_knob, tx); lv_style_set_bg_opa(&st_knob, LV_OPA_COVER); lv_style_set_shadow_width(&st_knob, 0);
    lv_style_init(&st_list); lv_style_set_bg_color(&st_list, card); lv_style_set_bg_opa(&st_list, LV_OPA_COVER);
    lv_style_set_border_width(&st_list, 1); lv_style_set_border_color(&st_list, ln); lv_style_set_radius(&st_list, R);
    lv_style_set_text_color(&st_list, tx);
    lv_style_init(&st_list_btn); lv_style_set_bg_color(&st_list_btn, card); lv_style_set_bg_opa(&st_list_btn, LV_OPA_COVER);
    lv_style_set_text_color(&st_list_btn, tx); lv_style_set_border_width(&st_list_btn, 1); lv_style_set_border_side(&st_list_btn, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_border_color(&st_list_btn, ln); lv_style_set_radius(&st_list_btn, 0);
    lv_style_init(&st_list_txt); lv_style_set_bg_color(&st_list_txt, rail); lv_style_set_text_color(&st_list_txt, dim);
    lv_style_init(&st_ta); lv_style_set_bg_color(&st_ta, bg); lv_style_set_bg_opa(&st_ta, LV_OPA_COVER);
    lv_style_set_border_width(&st_ta, 1); lv_style_set_border_color(&st_ta, ln); lv_style_set_radius(&st_ta, R); lv_style_set_text_color(&st_ta, tx);
    lv_style_init(&st_ta_focus); lv_style_set_border_color(&st_ta_focus, acc);
    lv_style_init(&st_ta_cursor); lv_style_set_border_color(&st_ta_cursor, acc);
    lv_style_init(&st_ta_ph); lv_style_set_text_color(&st_ta_ph, mute);
    lv_style_init(&st_dd_sel); lv_style_set_bg_color(&st_dd_sel, acc); lv_style_set_text_color(&st_dd_sel, on);

    s_lvth = *base;
    lv_theme_set_parent(&s_lvth, base);
    lv_theme_set_apply_cb(&s_lvth, lvth_apply);
    lv_display_set_theme(disp, &s_lvth);
}
