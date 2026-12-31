// Colour themes and the generated HUD background (see theme.h).
#include <string.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"
#include "driver/jpeg_decode.h"
#include "theme.h"
#include "src/themes/lv_theme_private.h"   // LVGL 9.2+: lv_theme_t is opaque; the child theme below copies one

#define N_THEMES ((int)TH_COUNT)
static int s_cur;

extern "C" const hx_theme_t *hx_th(void) { return &THEMES[s_cur]; }
extern "C" int hx_theme_count(void) { return N_THEMES; }
extern "C" const hx_theme_t *hx_theme_at(int i) { return (i >= 0 && i < N_THEMES) ? &THEMES[i] : &THEMES[0]; }
extern "C" int hx_theme_saved(void) {
    nvs_handle_t h; uint8_t v = 0, old = 0; bool have = false, have_old = false;
    if (nvs_open("hxui", NVS_READONLY, &h) == ESP_OK) {
        have = nvs_get_u8(h, "theme2", &v) == ESP_OK; have_old = nvs_get_u8(h, "theme", &old) == ESP_OK;
        nvs_close(h);
    }
    return hx_theme_from(have, v, have_old, old);
}
extern "C" void hx_theme_save(int i) {
    if (i < 0 || i >= N_THEMES) return;
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, "theme2", (uint8_t)i); nvs_commit(h); nvs_close(h); }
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
// The themes' pictures: 640x368 JPEGs (themes/, made by tools/make_theme_art.py), decoded on the P4's JPEG hardware once at boot.
#define ART(n) extern const uint8_t n##_a[] asm("_binary_" #n "_jpg_start"), n##_z[] asm("_binary_" #n "_jpg_end");
ART(th_8bit) ART(th_containment) ART(th_terminal) ART(th_rainbow) ART(th_waifu) ART(th_fieldops) ART(th_bunker) ART(th_bluffman) ART(th_amber) ART(th_dracula) ART(th_waterfall)
#define AW 640
#define AH 368
const uint8_t *hx_theme_art(int i, size_t *n) {   // a theme's picture (also for the web dashboard), or NULL
    static const struct { const uint8_t *a, *z; } PIC[TH_COUNT] = {
        {}, {}, {th_8bit_a, th_8bit_z}, {th_containment_a, th_containment_z}, {th_terminal_a, th_terminal_z}, {th_rainbow_a, th_rainbow_z},
        {th_waifu_a, th_waifu_z}, {th_fieldops_a, th_fieldops_z}, {th_bunker_a, th_bunker_z}, {th_bluffman_a, th_bluffman_z}, {},
        {th_amber_a, th_amber_z}, {th_dracula_a, th_dracula_z}, {th_waterfall_a, th_waterfall_z}, {}};
    if (i < 0 || i >= TH_COUNT || !PIC[i].a) return NULL;
    *n = (size_t)(PIC[i].z - PIC[i].a);
    return PIC[i].a;
}
static bool paint_art(uint16_t *px) {
    size_t n = 0;
    const uint8_t *jpg = hx_theme_art(s_cur, &n);
    if (!jpg) return false;
    jpeg_decoder_handle_t dec = NULL; jpeg_decode_engine_cfg_t ec = {}; ec.timeout_ms = 200;
    if (jpeg_new_decoder_engine(&ec, &dec) != ESP_OK) return false;
    jpeg_decode_memory_alloc_cfg_t ic = {}, oc = {}; ic.buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER; oc.buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER;
    size_t in_n = 0, out_n = 0; uint32_t got = 0;
    uint8_t *in = (uint8_t *)jpeg_alloc_decoder_mem(n, &ic, &in_n), *out = (uint8_t *)jpeg_alloc_decoder_mem(AW * AH * 3, &oc, &out_n);
    jpeg_decode_picture_info_t pi = {};
    jpeg_decode_cfg_t dc = {}; dc.output_format = JPEG_DECODE_OUT_FORMAT_RGB888; dc.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_RGB;
    bool ok = in && out && jpeg_decoder_get_info(jpg, (uint32_t)n, &pi) == ESP_OK && pi.width == AW && pi.height == AH;
    if (ok) {
        memcpy(in, jpg, n);
        ok = jpeg_decoder_process(dec, &dc, in, (uint32_t)n, out, (uint32_t)out_n, &got) == ESP_OK && got >= AW * AH * 3;
    }
    if (ok) {                                            // smoothly up to the screen, a quarter of the way to the theme's background (light: half, dark words sit right on it)
        const int keep = hx_th()->light ? 2 : 3;
        const uint32_t bg = hx_th()->bg; const int B[3] = {(int)(bg >> 16) & 255, (int)(bg >> 8) & 255, (int)bg & 255};
        static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};   // no bands in 16-bit colour
        for (int y = 0; y < 600; y++) {
            const int v = y * (AH - 1) * 256 / 599, y0 = v >> 8, fy = v & 255; const uint8_t *r0 = out + (size_t)y0 * AW * 3, *r1 = y0 + 1 < AH ? r0 + AW * 3 : r0;
            for (int x = 0; x < 1024; x++) {
                const int u = x * (AW - 1) * 256 / 1023, x0 = u >> 8, fx = u & 255, a = x0 * 3, b = x0 + 1 < AW ? a + 3 : a, t = bayer[y & 3][x & 3];
                int m[3];
                for (int k = 0; k < 3; k++)
                    m[k] = ((((r0[a + k] * (256 - fx) + r0[b + k] * fx) * (256 - fy) + (r1[a + k] * (256 - fx) + r1[b + k] * fx) * fy) >> 16) * keep + B[k] * (4 - keep)) / 4;
                const int R = (m[0] * 2 + t) >> 4, G = (m[1] * 4 + t) >> 4, Bl = (m[2] * 2 + t) >> 4;
                px[y * 1024 + x] = (uint16_t)((R > 31 ? 31 : R) << 11 | (G > 63 ? 63 : G) << 5 | (Bl > 31 ? 31 : Bl));
            }
        }
    }
    free(in); free(out); jpeg_del_decoder_engine(dec);
    return ok;
}
static void paint_grid(uint16_t *px);
static lv_image_dsc_t s_bg_dsc;
extern "C" void hx_theme_paint_bg(lv_obj_t *scr) {
    const hx_theme_t *t = hx_th();
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    if (!t->grid && (s_cur == TH_PLAIN || s_cur == TH_NIGHTRED || s_cur == TH_EPAPER)) return;    // no picture
    const size_t sz = 1024 * 600 * 2;
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < sz + 4 * 1024 * 1024) { ESP_LOGW("THEME", "PSRAM short, plain background"); return; }
    uint16_t *px = (uint16_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
    if (!px) return;
    if (t->grid) paint_grid(px);
    else if (!paint_art(px)) { heap_caps_free(px); return; }                  // no picture: the plain background
    memset(&s_bg_dsc, 0, sizeof s_bg_dsc);
    s_bg_dsc.header.magic = LV_IMAGE_HEADER_MAGIC; s_bg_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_bg_dsc.header.w = 1024; s_bg_dsc.header.h = 600; s_bg_dsc.header.stride = 1024 * 2;
    s_bg_dsc.data_size = sz; s_bg_dsc.data = (const uint8_t *)px;
    lv_obj_t *img = lv_image_create(scr);
    lv_image_set_src(img, &s_bg_dsc); lv_obj_set_pos(img, 0, 0);
    lv_obj_remove_flag(img, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_move_to_index(img, 0);
}

static void paint_grid(uint16_t *px) {
    const hx_theme_t *t = hx_th();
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
    lv_theme_t *base = lv_theme_default_init(disp, acc, lv_color_hex(t->warn), !t->light, font);

    lv_style_init(&st_txt); lv_style_set_text_color(&st_txt, tx);
    lv_style_init(&st_sb); lv_style_set_bg_color(&st_sb, ln); lv_style_set_bg_opa(&st_sb, LV_OPA_COVER);
    lv_style_set_width(&st_sb, 4); lv_style_set_radius(&st_sb, 2);
    lv_style_init(&st_btn); lv_style_set_bg_color(&st_btn, card); lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
    lv_style_set_border_width(&st_btn, 1); lv_style_set_border_color(&st_btn, ln); lv_style_set_radius(&st_btn, 6);
    lv_style_set_shadow_width(&st_btn, 0); lv_style_set_text_color(&st_btn, tx);
    lv_style_init(&st_btn_pr); lv_style_set_bg_color(&st_btn_pr, acc_tint); lv_style_set_border_color(&st_btn_pr, acc);
    lv_style_init(&st_kb); lv_style_set_bg_color(&st_kb, rail); lv_style_set_bg_opa(&st_kb, LV_OPA_COVER);
    lv_style_set_border_width(&st_kb, 1); lv_style_set_border_side(&st_kb, LV_BORDER_SIDE_TOP); lv_style_set_border_color(&st_kb, acc);
    lv_style_set_radius(&st_kb, 0); lv_style_set_pad_all(&st_kb, 8); lv_style_set_pad_gap(&st_kb, 6);
    lv_style_init(&st_kb_key); lv_style_set_bg_color(&st_kb_key, card); lv_style_set_bg_opa(&st_kb_key, LV_OPA_COVER);
    lv_style_set_text_color(&st_kb_key, tx); lv_style_set_border_width(&st_kb_key, 1); lv_style_set_border_color(&st_kb_key, ln);
    lv_style_set_radius(&st_kb_key, 6); lv_style_set_shadow_width(&st_kb_key, 0); lv_style_set_text_font(&st_kb_key, key_font);
    lv_style_init(&st_kb_key_pr); lv_style_set_bg_color(&st_kb_key_pr, acc); lv_style_set_text_color(&st_kb_key_pr, on);
    lv_style_init(&st_kb_key_ck); lv_style_set_bg_color(&st_kb_key_ck, lv_color_mix(ln, card, 128)); lv_style_set_text_color(&st_kb_key_ck, acc);
    lv_style_init(&st_mb); lv_style_set_bg_color(&st_mb, card); lv_style_set_bg_opa(&st_mb, LV_OPA_COVER);
    lv_style_set_border_width(&st_mb, 1); lv_style_set_border_color(&st_mb, acc); lv_style_set_radius(&st_mb, 6);
    lv_style_set_shadow_width(&st_mb, 0); lv_style_set_text_color(&st_mb, tx); lv_style_set_pad_all(&st_mb, 8);
    lv_style_init(&st_mb_back); lv_style_set_bg_color(&st_mb_back, lv_color_black()); lv_style_set_bg_opa(&st_mb_back, LV_OPA_60);
    lv_style_init(&st_track); lv_style_set_bg_color(&st_track, t->light ? lv_color_mix(mute, card, 110) : ln); lv_style_set_bg_opa(&st_track, LV_OPA_COVER);
    lv_style_init(&st_acc_bg); lv_style_set_bg_color(&st_acc_bg, acc); lv_style_set_bg_opa(&st_acc_bg, LV_OPA_COVER);
    lv_style_init(&st_knob); lv_style_set_bg_color(&st_knob, t->light ? card : tx); lv_style_set_bg_opa(&st_knob, LV_OPA_COVER); lv_style_set_shadow_width(&st_knob, 0);
    lv_style_init(&st_list); lv_style_set_bg_color(&st_list, card); lv_style_set_bg_opa(&st_list, LV_OPA_COVER);
    lv_style_set_border_width(&st_list, 1); lv_style_set_border_color(&st_list, ln); lv_style_set_radius(&st_list, 6);
    lv_style_set_text_color(&st_list, tx);
    lv_style_init(&st_list_btn); lv_style_set_bg_color(&st_list_btn, card); lv_style_set_bg_opa(&st_list_btn, LV_OPA_COVER);
    lv_style_set_text_color(&st_list_btn, tx); lv_style_set_border_width(&st_list_btn, 1); lv_style_set_border_side(&st_list_btn, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_border_color(&st_list_btn, ln); lv_style_set_radius(&st_list_btn, 0);
    lv_style_init(&st_list_txt); lv_style_set_bg_color(&st_list_txt, rail); lv_style_set_text_color(&st_list_txt, dim);
    lv_style_init(&st_ta); lv_style_set_bg_color(&st_ta, bg); lv_style_set_bg_opa(&st_ta, LV_OPA_COVER);
    lv_style_set_border_width(&st_ta, 1); lv_style_set_border_color(&st_ta, ln); lv_style_set_radius(&st_ta, 6); lv_style_set_text_color(&st_ta, tx);
    lv_style_init(&st_ta_focus); lv_style_set_border_color(&st_ta_focus, acc);
    lv_style_init(&st_ta_cursor); lv_style_set_border_color(&st_ta_cursor, acc);
    lv_style_init(&st_ta_ph); lv_style_set_text_color(&st_ta_ph, mute);
    lv_style_init(&st_dd_sel); lv_style_set_bg_color(&st_dd_sel, acc); lv_style_set_text_color(&st_dd_sel, on);

    s_lvth = *base;
    lv_theme_set_parent(&s_lvth, base);
    lv_theme_set_apply_cb(&s_lvth, lvth_apply);
    lv_display_set_theme(disp, &s_lvth);
}
