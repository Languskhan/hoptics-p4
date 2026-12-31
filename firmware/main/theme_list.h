// The themes: the same list, in the same order, as on every Hoptics device (hoptics-mc hoptics/ui/hx_themes.h). No LVGL
// here, so the host test (test/theme_test.cpp) checks every colour.
#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    const char *name;
    uint32_t bg, rail, card, line, text, dim, mute, soft, faint;
    uint32_t acc, ok, good, warn, bad, mine, on_acc;
    uint8_t card_opa;      // card fill opacity over the background (LV_OPA_*); 255 = solid
    bool grid;             // draw the hex-grid / mesh background
    bool hud;              // HUD details: corner brackets, Oxanium headings, glow accents
    bool night;            // night vision: map tiles drawn in red and map markers in the palette (nothing bright)
    bool light;            // dark words on a light ground
} hx_theme_t;

enum { TH_HOPTICS, TH_PLAIN, TH_8BIT, TH_CONTAINMENT, TH_TERMINAL, TH_RAINBOW, TH_WAIFU, TH_FIELDOPS, TH_BUNKER, TH_BLUFFMAN,
       TH_NIGHTRED, TH_AMBER, TH_DRACULA, TH_WATERFALL, TH_EPAPER, TH_COUNT };

// The pick is kept as "theme2". "theme" is the older list's number: read once, when there is no "theme2" yet.
static inline int hx_theme_from(bool have, uint8_t saved, bool have_old, uint8_t old) {
    static const uint8_t WAS[] = {TH_HOPTICS, TH_NIGHTRED, TH_TERMINAL, TH_AMBER, TH_PLAIN, TH_DRACULA};  // HUD, Night red, Phosphor, Amber ops, Classic, Violet
    if (have) return saved < TH_COUNT ? saved : (int)TH_HOPTICS;                                              // never trust a stored index
    return have_old && old < sizeof WAS ? WAS[old] : (int)TH_HOPTICS;
}

static const hx_theme_t THEMES[] = {
    // name           bg        rail      card      line      text      dim       mute      soft      faint
    //                acc       ok        good      warn      bad       mine      on_acc    opa  grid  hud   night light
    // Contrast (WCAG, on the card): text >= 8:1, dim >= 5:1, mute >= 4.5:1 (Night red 4.3), on_acc on acc >= 5:1, text on mine >= 6:1.
    // Night red keeps every colour red/orange (no white, blue or green) for dark-adapted eyes; its good / warn / bad step
    // down in lightness as well as hue (pale amber 13.7:1, orange 7:1, red 5.2:1 on the card) so they stay apart when the
    // hue differences are small. The others are Hoptics-MC's colours, moved only as far as these rules need.
    {"Hoptics",       0x050B13, 0x03080E, 0x0C1C2B, 0x1B3A52, 0xE6F4FF, 0x8FA6BB, 0x7790A6, 0xBFD6E6, 0x3D5366,
                      0x43D9FF, 0x8FA6BB, 0x3DFFA8, 0xFFB23D, 0xFF4D6A, 0x0C3A52, 0x04121C, 200, true, true, false, false},
    {"Plain",         0x050B13, 0x03080E, 0x0C1C2B, 0x1B3A52, 0xE6F4FF, 0x8FA6BB, 0x7790A6, 0xBFD6E6, 0x3D5366,
                      0x43D9FF, 0x8FA6BB, 0x3DFFA8, 0xFFB23D, 0xFF4D6A, 0x0C3A52, 0x04121C, 200, false, true, false, false},
    {"8-Bit",         0xAEBE62, 0x9DAE54, 0xBCCB74, 0x4E6632, 0x1B2D16, 0x284020, 0x2C4422, 0x21361B, 0x425A2C,
                      0x223A1B, 0x284020, 0x2A4420, 0x36502A, 0x14240F, 0x9DAF63, 0xC6D480, 235, false, false, false, true},
    {"Containment",   0x0B0C0E, 0x111215, 0x17191D, 0x4A1218, 0xF2F3F5, 0xA9ADB5, 0x858A93, 0xD1D4D8, 0x716169,
                      0xFF3A47, 0xA9ADB5, 0xE6E8EB, 0xFFB3B8, 0xFF2433, 0x64161F, 0x0B0C0E, 224, false, true, false, false},
    {"Terminal",      0x010503, 0x020A05, 0x04110A, 0x0E5A2C, 0x7DFFA8, 0x3FC873, 0x2F9A58, 0x61E690, 0x1A703B,
                      0x00FF66, 0x3FC873, 0x9CFF57, 0xE8FF5A, 0xFF4D6A, 0x09391D, 0x010503, 217, false, true, false, false},
    {"Rainbow",       0xEAF7FF, 0xFFFFFF, 0xFFFFFF, 0xE3D3FF, 0x2B1B4D, 0x5A4A80, 0x74669A, 0x403064, 0x9C8DBE,
                      0xC2188F, 0x5A4A80, 0x0B893E, 0xB85A00, 0xD81E3A, 0xDFD4F8, 0xFFFFFF, 235, false, false, false, true},
    {"Waifu",         0xF7E3F4, 0xFFF2FA, 0xFFF8FD, 0xE9A9D2, 0x47295A, 0x6E4A84, 0x755089, 0x59386D, 0xB380B0,
                      0xC03A86, 0x6E4A84, 0x2F8071, 0xAC601D, 0xD12B52, 0xEDB1D3, 0xFFFFFF, 230, false, false, false, true},
    {"Field Ops",     0x1A1E13, 0x14180E, 0x272D1C, 0x59603C, 0xE9E3C6, 0xB3AE8A, 0x969273, 0xD1CBAB, 0x737653,
                      0xE3C75A, 0xB3AE8A, 0x9CC46A, 0xF0A03C, 0xF26A3D, 0x363D22, 0x1A1E13, 224, false, true, false, false},
    {"Bunker",        0x04170A, 0x031107, 0x06210F, 0x1C7A3E, 0x52F58C, 0x38C06A, 0x2C9A54, 0x46DD7D, 0x228546,
                      0x6BFFA0, 0x38C06A, 0x52F58C, 0x9CFFC0, 0xC6FFD9, 0x0C391C, 0x04170A, 217, false, true, false, false},
    {"Bluffman",      0x050A1C, 0x081028, 0x0D1736, 0x24386E, 0xF2F4FF, 0xA3B1D6, 0x7F8FBA, 0xCED6ED, 0x526495,
                      0xFFD21F, 0xA3B1D6, 0x3DDC84, 0xFF9F2E, 0xFF5A5A, 0x691C30, 0x0A0F14, 236, false, true, false, false},
    {"Night red",     0x080202, 0x050101, 0x1A0707, 0x3A1414, 0xFF8F80, 0xD06E62, 0xB06056, 0xEA8474, 0x5A2420,
                      0xFF4433, 0xD06E62, 0xFFD27A, 0xF07A1E, 0xFF2A2A, 0x3A0F0B, 0x140302, 210, false, true, true, false},
    {"Amber CRT",     0x050400, 0x0A0800, 0x120E02, 0x5A4410, 0xFFC24A, 0xC99428, 0xA67E24, 0xE7AD3B, 0x785A18,
                      0xFFB000, 0xC99428, 0xE8DC6A, 0xFFD166, 0xFF7A48, 0x3E2B01, 0x000000, 224, false, true, false, false},
    {"Dracula",       0x282A36, 0x21222C, 0x343746, 0x565A75, 0xF8F8F2, 0xBEC4E2, 0xA3ABD0, 0xDEE1EB, 0x7A7F9F,
                      0xBD93F9, 0xBEC4E2, 0x50FA7B, 0xFFB86C, 0xFF8080, 0x59418F, 0x21222C, 230, false, true, false, false},
    {"Waterfall",     0x02030F, 0x050820, 0x0A1036, 0x2A3A8C, 0xEAF2FF, 0xA9B8E6, 0x8A9AD0, 0xCDD8F4, 0x4D5DA5,
                      0xFFD23F, 0xA9B8E6, 0x2EE6A8, 0xFFA62B, 0xFF6A5C, 0x173B95, 0x02030F, 224, false, true, false, false},
    {"E-paper",       0xF4F4EF, 0xFFFFFF, 0xFFFFFF, 0x1A1A1A, 0x000000, 0x2B2B2B, 0x474747, 0x131313, 0x2A2A2A,
                      0x000000, 0x2B2B2B, 0x14532D, 0x6B3F00, 0x9B1C1C, 0xA3A3A3, 0xFFFFFF, 255, false, false, false, true},
};
static_assert(sizeof THEMES / sizeof THEMES[0] == TH_COUNT, "one row a theme");
