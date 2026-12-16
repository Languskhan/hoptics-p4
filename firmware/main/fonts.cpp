// Text font chain: Montserrat -> check/cross marks -> extra glyphs -> emoji.
// Emoji: Noto Emoji (Apache-2.0, see fonts/LICENSE.noto-emoji), 20 px RGB565A8, embedded in the app (tools/gen_emoji.py).
#include <string.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "fonts.h"

LV_FONT_DECLARE(hx_extra_14) LV_FONT_DECLARE(hx_extra_16) LV_FONT_DECLARE(hx_extra_18)
LV_FONT_DECLARE(hx_extra_20) LV_FONT_DECLARE(hx_extra_24) LV_FONT_DECLARE(hx_extra_36)
extern const uint8_t emoji_start[] asm("_binary_emoji20_bin_start");
extern const uint8_t emoji_end[] asm("_binary_emoji20_bin_end");

lv_font_t hx_f14, hx_f16, hx_f18, hx_f20, hx_f24, hx_f36;
LV_FONT_DECLARE(hx_ox_14) LV_FONT_DECLARE(hx_ox_18) LV_FONT_DECLARE(hx_ox_24) LV_FONT_DECLARE(hx_ox_32)
LV_FONT_DECLARE(hx_mono_12) LV_FONT_DECLARE(hx_mono_14) LV_FONT_DECLARE(hx_mono_16)
lv_font_t hx_ox14, hx_ox18, hx_ox24, hx_ox32, hx_mono12, hx_mono14, hx_mono16;
static lv_font_t s_extra[6], s_marks[6];
static const uint8_t *s_cp;          // codepoints, u32 LE, sorted
static uint32_t s_n;
static uint16_t s_sz;
static lv_image_dsc_t *s_dsc;

static uint32_t cp_at(uint32_t i) { const uint8_t *p = s_cp + 4 * i; return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static const void *emoji_cb(const lv_font_t *, uint32_t u, uint32_t, int32_t *ofs_y, void *) {
    if (u < 0x203C) return NULL;
    uint32_t lo = 0, hi = s_n;
    while (lo < hi) { uint32_t m = (lo + hi) / 2, c = cp_at(m); if (c == u) { *ofs_y = -3; return &s_dsc[m]; } if (c < u) lo = m + 1; else hi = m; }
    return NULL;
}

// Check and ballot marks (in names and messages from the air) are drawn with Montserrat's tick / cross symbols, so
// they take the text colour in every theme instead of a grey emoji bitmap (unreadable on Night red).
// Invisible code points that ride along with emoji in names (variation selectors such as U+FE0F, zero-width joiners,
// tag characters, keycap and skin-tone modifiers): no font here has them, so LVGL drew a box after the emoji. They
// get an empty, zero-width glyph instead.
static bool invisible(uint32_t u) {
    return (u >= 0x200B && u <= 0x200F) || (u >= 0x2060 && u <= 0x2064) || (u >= 0xFE00 && u <= 0xFE0F) || u == 0xFEFF ||
           u == 0x20E3 || (u >= 0x1F3FB && u <= 0x1F3FF) || (u >= 0xE0000 && u <= 0xE007F) || (u >= 0xE0100 && u <= 0xE01EF);
}
static bool marks_dsc(const lv_font_t *f, lv_font_glyph_dsc_t *d, uint32_t u, uint32_t) {
    if (invisible(u)) {
        lv_memzero(d, sizeof *d); d->format = LV_FONT_GLYPH_FORMAT_NONE; d->resolved_font = f;
        return true;
    }
    if (u == 0x2713 || u == 0x2714) u = 0xF00C;                       // LV_SYMBOL_OK
    else if (u == 0x2716 || u == 0x2717 || u == 0x2718) u = 0xF00D;   // LV_SYMBOL_CLOSE
    else return false;
    return lv_font_get_glyph_dsc_fmt_txt(f, d, u, 0);
}

static lv_font_t *emoji_font(void) {
    size_t len = (size_t)(emoji_end - emoji_start);
    if (len < 12 || memcmp(emoji_start, "HXEM", 4)) return NULL;
    uint32_t n = emoji_start[4] | emoji_start[5] << 8 | emoji_start[6] << 16 | (uint32_t)emoji_start[7] << 24;
    uint16_t sz = emoji_start[8] | emoji_start[9] << 8;
    size_t img = (size_t)sz * sz * 3;
    if (!n || n > 4000 || sz < 8 || sz > 64 || 12 + (size_t)n * (4 + img) > len) return NULL;   // never trust sizes
    s_dsc = (lv_image_dsc_t *)heap_caps_calloc(n, sizeof(lv_image_dsc_t), MALLOC_CAP_SPIRAM);
    if (!s_dsc) return NULL;
    s_n = n; s_sz = sz; s_cp = emoji_start + 12;
    const uint8_t *px = s_cp + 4 * n;
    for (uint32_t i = 0; i < n; i++) {
        lv_image_dsc_t *d = &s_dsc[i];
        d->header.magic = LV_IMAGE_HEADER_MAGIC; d->header.cf = LV_COLOR_FORMAT_RGB565A8;
        d->header.w = sz; d->header.h = sz; d->header.stride = sz * 2;
        d->data_size = img; d->data = px + i * img;
    }
    return lv_imgfont_create(sz, emoji_cb, NULL);
}

extern "C" void hx_fonts_init(void) {
    lv_font_t *em = emoji_font();
    if (!em) ESP_LOGW("FONT", "emoji pack missing or damaged");
    const lv_font_t *base[6] = {&lv_font_montserrat_14, &lv_font_montserrat_16, &lv_font_montserrat_18, &lv_font_montserrat_20, &lv_font_montserrat_24, &lv_font_montserrat_36};
    const lv_font_t *extra[6] = {&hx_extra_14, &hx_extra_16, &hx_extra_18, &hx_extra_20, &hx_extra_24, &hx_extra_36};
    lv_font_t *out[6] = {&hx_f14, &hx_f16, &hx_f18, &hx_f20, &hx_f24, &hx_f36};
    for (int i = 0; i < 6; i++) {
        s_extra[i] = *extra[i]; s_extra[i].fallback = em;
        s_marks[i] = *base[i]; s_marks[i].get_glyph_dsc = marks_dsc; s_marks[i].fallback = &s_extra[i];
        *out[i] = *base[i]; out[i]->fallback = &s_marks[i];
    }
    // HUD fonts fall back to the nearest Montserrat chain (which carries symbols, accents and emoji)
    const lv_font_t *hb[7] = {&hx_ox_14, &hx_ox_18, &hx_ox_24, &hx_ox_32, &hx_mono_12, &hx_mono_14, &hx_mono_16};
    lv_font_t *ho[7] = {&hx_ox14, &hx_ox18, &hx_ox24, &hx_ox32, &hx_mono12, &hx_mono14, &hx_mono16};
    lv_font_t *fb[7] = {&hx_f14, &hx_f18, &hx_f24, &hx_f36, &hx_f14, &hx_f14, &hx_f16};
    for (int i = 0; i < 7; i++) { *ho[i] = *hb[i]; ho[i]->fallback = fb[i]; }
}
