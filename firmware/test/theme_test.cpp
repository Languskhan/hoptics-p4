// The themes (main/theme_list.h): the contrast rules written there, for every theme, and what a saved pick turns into.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../main/theme_web.h"

static int bad;
#define CHECK(x, ...) do { if (!(x)) { bad++; printf("FAIL " __VA_ARGS__); printf("  (%s)\n", #x); } } while (0)
static double chan(uint32_t v) { double x = (v & 255) / 255.0; return x <= 0.03928 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4); }
static double lum(uint32_t c) { return 0.2126 * chan(c >> 16) + 0.7152 * chan(c >> 8) + 0.0722 * chan(c); }
static double con(uint32_t a, uint32_t b) { double x = lum(a), y = lum(b); return x > y ? (x + 0.05) / (y + 0.05) : (y + 0.05) / (x + 0.05); }

int main(int argc, char **argv) {
    static char js[HX_THEME_JS_MAX];
    const int len = hx_theme_js(js, sizeof js, 0x7FFC & ~(1u << TH_NIGHTRED | 1u << TH_EPAPER));   // every theme with a picture (theme.cpp PIC)
    if (argc > 1 && !strcmp(argv[1], "--js")) { fputs(js, stdout); return len < 0; }     // for tools/sim/powerweb_dash_mock.py
    static const char *NAMES[TH_COUNT] = {"Hoptics", "Plain", "8-Bit", "Containment", "Terminal", "Rainbow", "Waifu", "Field Ops", "Bunker", "Bluffman",
                                          "Night red", "Amber CRT", "Dracula", "Waterfall", "E-paper"};
    for (int i = 0; i < TH_COUNT; i++) {
        const hx_theme_t &t = THEMES[i];
        CHECK(!strcmp(t.name, NAMES[i]), "row %d is %s", i, t.name);
        CHECK(con(t.text, t.card) >= 8, "%s text %.2f", t.name, con(t.text, t.card));
        CHECK(con(t.dim, t.card) >= 5, "%s dim %.2f", t.name, con(t.dim, t.card));
        CHECK(con(t.mute, t.card) >= (t.night ? 4.3 : 4.49), "%s mute %.2f", t.name, con(t.mute, t.card));
        CHECK(con(t.on_acc, t.acc) >= 5, "%s on_acc %.2f", t.name, con(t.on_acc, t.acc));
        CHECK(con(t.text, t.mine) >= 6, "%s mine %.2f", t.name, con(t.text, t.mine));
        const uint32_t st[] = {t.acc, t.good, t.warn, t.bad};
        for (uint32_t c : st) CHECK(con(c, t.card) >= 4.49, "%s %06X on the card %.2f", t.name, (unsigned)c, con(c, t.card));
        CHECK(t.light == (lum(t.bg) > lum(t.text)), "%s light flag", t.name);
        CHECK(t.night == (i == TH_NIGHTRED), "%s night flag", t.name);
    }
    // the dashboard's list: whole, a row a theme, nothing that could end a string, and never past a small buffer
    CHECK(len > 0 && len == (int)strlen(js) && !strcmp(js + len - 5, "\"]];\n"), "theme.js %d", len);
    int rows = 0;
    for (const char *p = js; (p = strstr(p, "[\"")); p++) rows++;
    CHECK(rows == TH_COUNT, "theme.js rows %d", rows);
    for (int i = 0; i < TH_COUNT; i++) CHECK(!strpbrk(THEMES[i].name, "\"\\<"), "name %d", i);
    for (int cap = 1; cap <= len; cap++) {
        char *b = new char[cap];   // its own block, so the sanitizer sees a write past it
        CHECK(hx_theme_js(b, cap, 0) == -1, "cap %d", cap);
        delete[] b;
    }
    // what is saved: "theme2" wins, an old number maps once, anything out of range is Hoptics
    static const int WAS[] = {TH_HOPTICS, TH_NIGHTRED, TH_TERMINAL, TH_AMBER, TH_PLAIN, TH_DRACULA};
    for (int v = 0; v < 256; v++) {
        CHECK(hx_theme_from(true, (uint8_t)v, true, 1) == (v < TH_COUNT ? v : TH_HOPTICS), "theme2 %d", v);
        CHECK(hx_theme_from(false, 0, true, (uint8_t)v) == (v < 6 ? WAS[v] : TH_HOPTICS), "old theme %d", v);
    }
    CHECK(hx_theme_from(false, 9, false, 9) == TH_HOPTICS, "nothing saved");
    puts(bad ? "theme_test FAILED" : "theme_test ok");
    return bad != 0;
}
