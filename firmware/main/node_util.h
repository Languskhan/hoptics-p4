// Node helpers with no MeshCore / ESP-IDF dependencies, so the host tests can check them (test/host_test.cpp).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// "Fancy text" letters (math bold/script/double-struck..., small caps, a few look-alikes) have no glyph in
// any font we carry, so show them as the plain letter they imitate. Returns 0 if cp is not one of them.
static inline char fold_cp(uint32_t cp) {
    if (cp >= 0x1D400 && cp <= 0x1D6A3) { uint32_t k = (cp - 0x1D400) % 52; return (char)(k < 26 ? 'A' + k : 'a' + k - 26); }
    if (cp >= 0x1D7CE && cp <= 0x1D7FF) return (char)('0' + (cp - 0x1D7CE) % 10);
    if (cp >= 0xFF01 && cp <= 0xFF5E) return (char)(cp - 0xFF01 + 0x21);          // full-width ASCII
    static const struct { uint32_t cp; char c; } T[] = {
        {0x1D00,'A'},{0x0299,'B'},{0x1D04,'C'},{0x1D05,'D'},{0x1D07,'E'},{0xA730,'F'},{0x0262,'G'},{0x029C,'H'},{0x026A,'I'},
        {0x1D0A,'J'},{0x1D0B,'K'},{0x029F,'L'},{0x1D0D,'M'},{0x0274,'N'},{0x1D0F,'O'},{0x1D18,'P'},{0x0280,'R'},{0xA731,'S'},
        {0x1D1B,'T'},{0x1D1C,'U'},{0x1D20,'V'},{0x1D21,'W'},{0x028F,'Y'},{0x1D22,'Z'},{0x019D,'N'},{0x0272,'n'}};
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) if (T[i].cp == cp) return T[i].c;
    return 0;
}
static inline void clean_text(char *dst, size_t cap, const char *src) {
    // Keep only valid UTF-8 (overlong, surrogate and out-of-range forms dropped), drop control chars,
    // and drop invisible emoji joiners/modifiers the font can't draw (ZWJ, variation selectors, skin tones,
    // keycap). A sequence that would not fit whole is cut, so the result is always valid UTF-8.
    size_t o = 0;
    const unsigned char *s = (const unsigned char *)src;
    for (size_t i = 0; s && s[i] && o + 1 < cap;) {
        unsigned char c = s[i];
        if (c < 0x80) {
            if (c >= 0x20 && c != 0x7F) dst[o++] = (char)c; else if (c == '\n' || c == '\t') dst[o++] = ' ';
            i++; continue;
        }
        int n = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        uint32_t cp = n == 2 ? c & 0x1F : n == 3 ? c & 0x0F : c & 0x07;
        bool ok = n != 0;
        for (int k = 1; ok && k < n; k++) { if ((s[i + k] & 0xC0) != 0x80) ok = false; else cp = cp << 6 | (s[i + k] & 0x3F); }
        if (ok && ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))) ok = false;
        if (!ok) { i++; continue; }                             // skip one bad byte and resync
        bool hide = cp == 0x200D || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0x1F3FB && cp <= 0x1F3FF) || cp == 0x20E3 ||
                    (cp >= 0x200B && cp <= 0x200F) || (cp >= 0xE0020 && cp <= 0xE007F);
        char f = hide ? 0 : fold_cp(cp);
        if (f) dst[o++] = f;
        else if (!hide) { if (o + n >= cap) break; memcpy(dst + o, s + i, n); o += n; }
        i += n;
    }
    dst[o] = 0;
}

// User chat sends (channel messages, DMs, resends), limited on the mesh task whatever the UI did: at least
// HX_CHAT_GAP_MS between two, and at most HX_CHAT_MAX in any HX_CHAT_WINDOW_MS. t[] holds the last sends' ms clock
// (0 = unused); ms clocks are never 0 here (callers use 1 for 0).
#define HX_CHAT_GAP_MS 1000u
#define HX_CHAT_MAX 10
#define HX_CHAT_WINDOW_MS 60000u
typedef struct { uint32_t t[HX_CHAT_MAX]; uint8_t i; uint32_t last; } hx_chat_rl_t;
static inline uint32_t hx_chat_wait(const hx_chat_rl_t *r, uint32_t now) {   // ms still to wait, 0 = may send
    uint32_t w = 0;
    if (r->last && now - r->last < HX_CHAT_GAP_MS) w = HX_CHAT_GAP_MS - (now - r->last);
    uint32_t oldest = r->t[r->i];                                  // the slot the next send overwrites = the oldest
    if (oldest && now - oldest < HX_CHAT_WINDOW_MS && HX_CHAT_WINDOW_MS - (now - oldest) > w) w = HX_CHAT_WINDOW_MS - (now - oldest);
    return w;
}
static inline void hx_chat_note(hx_chat_rl_t *r, uint32_t now) {
    if (!now) now = 1;
    r->t[r->i] = now; r->i = (uint8_t)((r->i + 1) % HX_CHAT_MAX); r->last = now;
}
