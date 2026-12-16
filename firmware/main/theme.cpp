// Colour themes and the generated HUD background (see theme.h).
#include <string.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"
#include "theme.h"

static const hx_theme_t THEMES[] = {
    // name           bg        rail      card      line      text      dim       mute      soft      faint
    //                acc       ok        good      warn      bad       mine      on_acc    opa  grid  hud
    {"Hoptics HUD",   0x050B13, 0x03080E, 0x0C1C2B, 0x1B3A52, 0xE6F4FF, 0x8FA6BB, 0x6A8196, 0xBFD6E6, 0x3D5366,
                      0x43D9FF, 0x8FA6BB, 0x3DFFA8, 0xFFB23D, 0xFF4D6A, 0x0C3A52, 0x04121C, 200, true,  true},
    {"Night red",     0x080202, 0x050101, 0x1A0707, 0x3A1414, 0xFFB3A8, 0xB0706A, 0x8A5650, 0xD99890, 0x5A2E2A,
                      0xFF4433, 0xB0706A, 0xFF8866, 0xFFAA44, 0xFF2222, 0x3A0F0B, 0x140302, 210, true,  true},
    {"Phosphor",      0x020A05, 0x010603, 0x081A0F, 0x16402A, 0xD8FFE6, 0x7FB894, 0x5F927A, 0xB4E8C6, 0x2E5A40,
                      0x3DFF8C, 0x7FB894, 0x9DFF3D, 0xFFD23D, 0xFF5A5A, 0x0A3A20, 0x021208, 200, true,  true},
    {"Amber ops",     0x0B0803, 0x070502, 0x1C150A, 0x3F3018, 0xFFEFD6, 0xBFA582, 0x947E5F, 0xE6D2B0, 0x5C4B30,
                      0xFFB23D, 0xBFA582, 0x9BE36B, 0xFF8A3D, 0xFF4D4D, 0x3F2A0A, 0x1A0F02, 200, true,  true},
    {"Classic",       0x15181C, 0x101316, 0x1F2328, 0x2E343B, 0xE8EAED, 0xA0A8B2, 0x8A939D, 0xC3C9D0, 0x5A636D,
                      0x5CC8F0, 0xA0A8B2, 0x7FE3A5, 0xF2A93B, 0xF0616D, 0x0E3A4A, 0x15181C, 255, false, false},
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
static lv_image_dsc_t s_bg_dsc;
extern "C" void hx_theme_paint_bg(lv_obj_t *scr) {
    const hx_theme_t *t = hx_th();
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    if (!t->grid) return;
    const size_t sz = 1024 * 600 * 2;
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < sz + 4 * 1024 * 1024) { ESP_LOGW("THEME", "PSRAM short, plain background"); return; }
    uint16_t *px = (uint16_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
    if (!px) return;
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

    memset(&s_bg_dsc, 0, sizeof s_bg_dsc);
    s_bg_dsc.header.magic = LV_IMAGE_HEADER_MAGIC; s_bg_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_bg_dsc.header.w = 1024; s_bg_dsc.header.h = 600; s_bg_dsc.header.stride = 1024 * 2;
    s_bg_dsc.data_size = sz; s_bg_dsc.data = (const uint8_t *)px;
    lv_obj_t *img = lv_image_create(scr);
    lv_image_set_src(img, &s_bg_dsc); lv_obj_set_pos(img, 0, 0);
    lv_obj_clear_flag(img, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_move_background(img);
}

extern "C" void hx_hud_corners(lv_obj_t *card) {
    const hx_theme_t *t = hx_th();
    if (!t->hud) return;
    static const lv_point_precise_t tl[3] = {{0, 14}, {0, 0}, {14, 0}}, br[3] = {{14, 0}, {14, 14}, {0, 14}};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *l = lv_line_create(card);
        lv_line_set_points(l, i ? br : tl, 3);
        lv_obj_set_style_line_color(l, lv_color_hex(t->acc), 0); lv_obj_set_style_line_width(l, 2, 0);
        lv_obj_set_style_line_opa(l, LV_OPA_80, 0);
        lv_obj_add_flag(l, (lv_obj_flag_t)(LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_FLOATING));
        lv_obj_clear_flag(l, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
        lv_obj_set_size(l, 16, 16);
        // corners sit on the card's outer edge (cards use padding, so offset by minus the padding)
        lv_obj_align(l, i ? LV_ALIGN_BOTTOM_RIGHT : LV_ALIGN_TOP_LEFT, 0, 0);
        lv_obj_set_style_translate_x(l, i ? lv_obj_get_style_pad_right(card, 0) + 1 : -lv_obj_get_style_pad_left(card, 0) - 1, 0);
        lv_obj_set_style_translate_y(l, i ? lv_obj_get_style_pad_bottom(card, 0) + 1 : -lv_obj_get_style_pad_top(card, 0) - 1, 0);
    }
}
