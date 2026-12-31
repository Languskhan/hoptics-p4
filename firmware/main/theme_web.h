// The web dashboard's theme list, written from theme_list.h so the page and the screen can't drift apart. Plain C++, so
// the host test (test/theme_test.cpp) checks what is sent.
#pragma once
#include <stdio.h>
#include "theme_list.h"
#define HX_THEME_JS_MAX 4096
// const HXT=[[name, light, has a picture, "bg card line text dim mute soft acc good warn bad on_acc"], ...];  pics: bit i = theme i has one.
// Returns the length, or -1 if it doesn't fit.
static inline int hx_theme_js(char *out, size_t cap, uint32_t pics) {
    size_t n = 0;
    for (int i = 0; i < TH_COUNT; i++) {
        const hx_theme_t &t = THEMES[i];
        const uint32_t c[] = {t.bg, t.card, t.line, t.text, t.dim, t.mute, t.soft, t.acc, t.good, t.warn, t.bad, t.on_acc};
        int w = snprintf(out + n, cap - n, "%s[\"%s\",%d,%d,\"", i ? "," : "const HXT=[", t.name, t.light, (int)(pics >> i & 1));
        if (w < 0 || (size_t)w >= cap - n) return -1;
        n += w;
        for (uint32_t v : c) {
            w = snprintf(out + n, cap - n, "#%06x ", (unsigned)(v & 0xFFFFFF));
            if (w < 0 || (size_t)w >= cap - n) return -1;
            n += w;
        }
        w = snprintf(out + n - 1, cap - n + 1, "\"]%s", i == TH_COUNT - 1 ? "];\n" : "");   // over the last space
        if (w < 0 || (size_t)w >= cap - n + 1) return -1;
        n += w - 1;
    }
    return (int)n;
}
