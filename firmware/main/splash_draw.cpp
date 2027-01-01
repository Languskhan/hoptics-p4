// The start-up splash's pictures. The scenes are laid out on Hoptics Zero's 320 x 170 screen and drawn at this one's
// size: U pixels to a unit, and TOP units of extra room above. Each picture has two parts: its light (glows, skies, aurora),
// worked out every G pixels with room above full brightness, as in HDR, then blended smoothly in between; and its sharp
// shapes, drawn over that. Only blocks that changed are drawn again.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "splash_draw.h"
#include "splash_text.h"

namespace {
constexpr int W = SPLASH_W, H = SPLASH_H, CELL = 2, COLS = W / CELL;        // the waterfall is drawn in cells of 2 x 2 pixels
constexpr float U = W / 320.f, TOP = (H / U - 170) / 2, PI = 3.14159265f;
struct Col { int r, g, b; };                                                // in the screen's own steps, 0..31, 0..63, 0..31, and 8 bits below the point
constexpr int FULL = 31 << 8, FULL_G = 63 << 8;
struct Px { uint16_t r, g, b; };
constexpr Col hex(uint32_t c) { return { (int)(c >> 16 & 255) * FULL / 255, (int)(c >> 8 & 255) * FULL_G / 255, (int)(c & 255) * FULL / 255 }; }
constexpr Col BG = hex(0x000000), CYAN = hex(0x00E5FF), GREEN = hex(0x00FF94), VIOLET = hex(0xA24DFF), BLUE = hex(0x2E7BFF), PINK = hex(0xFF2FA8), AMBER = hex(0xFFAE2B),
              TEXT = hex(0xFFFFFF), MUTED = hex(0x9DB2C6), LINE = hex(0x1B2838), WHITE = hex(0xFFFFFF), GREY = hex(0x6D7F8F);
constexpr uint8_t DITHER[16] = { 0, 128, 32, 160, 192, 64, 224, 96, 48, 176, 16, 144, 240, 112, 208, 80 };   // no bands in the soft light
inline uint32_t pack(uint32_t r, uint32_t g, uint32_t b, uint32_t d) { return ((r + d) & 0x1F00) << 3 | ((g + d) >> 3 & 0x7E0) | (b + d) >> 8; }   // d: 0..240
constexpr int SEEN = 32;                                                    // a change smaller than this can't be seen: two steps of the dither
struct Pt { float x, y; };
constexpr int G = SPLASH_BAND, GW = W / G + 1, GH = H / G + 1, BLOCKS = W / G;   // the light: worked out every G pixels, blended in between
struct Light { float r, g, b; };
constexpr int FALL = 180;
enum { LIGHT, FLAT, PICTURE, DRAWN };
struct Mem {
    Px px[W * SPLASH_BAND];
    int y0, y1;                                                             // the band being drawn
    uint8_t lit[BLOCKS]; Px flat[BLOCKS];                                   // what its blocks hold: only light, one colour, a picture in px, or it is on the screen already
    uint8_t was[GH][BLOCKS]; Px shown[GH][BLOCKS];                          // what they held in the last frame, and the colour of the flat ones
    bool moved[GH][GW];                                                     // the light that changed in this frame
    uint16_t *out;
    uint8_t lift[GH][GW]; uint32_t heat[256];                               // the waterfall's glow, in steps of its colours; its colours, two pixels each
    float haze[GH][GW][2]; bool hazed;
    int which; bool all;                                                    // all: nothing on the screen yet, draw every block
    Light light[GH][GW]; int node[GH][GW][3];
    float halo[GH][GW]; int halo_of;                                        // the soft light around the name
    float fall[COLS], hills[3][W], peak[3], high[3][BLOCKS], low[3][BLOCKS];
    uint8_t air[FALL][COLS], name[FALL][COLS]; int line[FALL];              // the waterfall's lines, as heard
    bool ready;
};
Mem *M;

float clamp1(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
float seg(float t, float a, float b) { return clamp1((t - a) / (b - a)); }
float ease(float x) { return 1 - (1 - x) * (1 - x) * (1 - x); }
float smooth(float x) { return x * x * (3 - 2 * x); }
float frac(float x) { return x - floorf(x); }
int imax(int a, int b) { return a > b ? a : b; }
int imin(int a, int b) { return a < b ? a : b; }
Col mix(Col a, Col b, float f) { int k = (int)(f * 256); return { a.r + (((b.r - a.r) * k) >> 8), a.g + (((b.g - a.g) * k) >> 8), a.b + (((b.b - a.b) * k) >> 8) }; }
float sx(float x) { return x * U; }
float sy(float y) { return (y + TOP) * U; }

inline void blend(Px &p, Col c, float a) {
    int k = a >= 1 ? 256 : (int)(a * 256);
    if (k <= 0) return;
    p.r = (uint16_t)(p.r + (((c.r - p.r) * k) >> 8)); p.g = (uint16_t)(p.g + (((c.g - p.g) * k) >> 8)); p.b = (uint16_t)(p.b + (((c.b - p.b) * k) >> 8));
}
// the light across a block, in steps of 2 x 2 pixels: f(row, column, colour)
template <class F> inline void across(int b, F f) {
    const int *a = M->node[M->y0 / G][b], *e = a + 3, *c = M->node[M->y0 / G + 1][b], *d = c + 3;
    int l[3], r[3], dl[3], dr[3];
    for (int i = 0; i < 3; i++) { dl[i] = (c[i] - a[i]) / (G / 2); dr[i] = (d[i] - e[i]) / (G / 2); l[i] = a[i]; r[i] = e[i]; }
    for (int v = 0; v < G; v += 2) {
        int p0 = l[0], p1 = l[1], p2 = l[2];
        const int s0 = (r[0] - p0) / (G / 2), s1 = (r[1] - p1) / (G / 2), s2 = (r[2] - p2) / (G / 2);
        for (int x = 0; x < G; x += 2) { f(v, x, p0, p1, p2); p0 += s0; p1 += s1; p2 += s2; }
        for (int i = 0; i < 3; i++) { l[i] += dl[i]; r[i] += dr[i]; }
    }
}
// puts a block's light into px, before something sharp is drawn over it
void expand(int b) {
    Px *o = M->px + b * G;
    if (M->lit[b] == FLAT) { for (int v = 0; v < G; v++) for (int x = 0; x < G; x++) o[v * W + x] = M->flat[b]; }
    else across(b, [=](int v, int x, int r, int g, int bl) { Px *p = o + v * W + x; p[0] = p[1] = p[W] = p[W + 1] = { (uint16_t)r, (uint16_t)g, (uint16_t)bl }; });
    M->lit[b] = PICTURE;
}
inline void need(int x0, int x1) { if (x1 > x0) for (int b = imax(0, x0 / G); b <= imin(BLOCKS - 1, (x1 - 1) / G); b++) if (M->lit[b] != PICTURE) expand(b); }
inline Px *row(int y) { return M->px + (y - M->y0) * W; }
inline void blend(Px &p, Col c, int k) {                                   // k: 0..256
    p.r = (uint16_t)(p.r + (((c.r - p.r) * k) >> 8)); p.g = (uint16_t)(p.g + (((c.g - p.g) * k) >> 8)); p.b = (uint16_t)(p.b + (((c.b - p.b) * k) >> 8));
}
inline Px px(Col c) { return { (uint16_t)c.r, (uint16_t)c.g, (uint16_t)c.b }; }

// f(distance squared, dx, dy) covers each pixel of this band between r0 and r1 from the point, down to down below it (pixels)
template <class F> void around(float cx, float cy, float r0, float r1, float down, F f) {
    int ya = imax(M->y0, (int)(cy - r1)), yb = imin(M->y1, (int)(cy + down) + 1);
    for (int y = ya; y < yb; y++) {
        float dy = y + .5f - cy, d2 = r1 * r1 - dy * dy;
        if (d2 <= 0) continue;
        float out = sqrtf(d2), in2 = r0 > 0 ? r0 * r0 - dy * dy : 0, in = in2 > 0 ? sqrtf(in2) : 0;
        int xa = imax(0, (int)(cx - out)), xb = imin(W, (int)(cx + out) + 1), ha = (int)(cx - in) + 1, hb = (int)(cx + in);   // ha..hb: the hole
        Px *p = row(y);
        if (in > 1) { need(xa, ha); need(hb, xb); } else need(xa, xb);
        for (int x = xa; x < xb; x++) {
            if (in > 1 && x >= ha && x < hb) { x = hb - 1; continue; }
            float dx = x + .5f - cx;
            f(p[x], dx * dx + dy * dy, dx, dy);
        }
    }
}
// a point of light: white-hot in the middle
void dot(float x, float y, float r, Col c, float hot = 0, float a = 1) {
    if (r <= 0) return;
    x = sx(x); y = sy(y); r *= U;
    around(x, y, 0, r + 1, r + 1, [=](Px &p, float d2, float, float) { const float d = sqrtf(d2); blend(p, hot > 0 ? mix(c, WHITE, hot * clamp1(1.25f - d / r)) : c, a * clamp1(r + .5f - d)); });
}
void ring(float x, float y, float r, float w, Col c, float a) {
    if (a <= .004f) return;
    r *= U; w *= U / 2;
    const float r2 = r * r, n = .5f / r;                                    // (d2 - r2) / 2r: the distance to the ring, near it
    around(sx(x), sy(y), r - w - 1, r + w + 1, r + w + 1, [=](Px &p, float d2, float, float) { blend(p, c, a * clamp1(w + .5f - fabsf(d2 - r2) * n)); });
}
void line(float x0, float y0, float x1, float y1, float w, Col c, float a) {
    if (a <= 0) return;
    x0 = sx(x0); x1 = sx(x1); y0 = sy(y0); y1 = sy(y1); w *= U / 2;
    const float m = w + 1, dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy, lo = fminf(x0, x1) - m, hi = fmaxf(x0, x1) + m;
    int ya = imax(M->y0, (int)(fminf(y0, y1) - m)), yb = imin(M->y1, (int)(fmaxf(y0, y1) + m) + 1);
    if (ya >= yb) return;
    const bool flat = fabsf(dy) < .01f;
    const float slope = flat ? 0 : dx / dy, len = sqrtf(len2), n = len > 0 ? 1 / len : 0, half = flat ? 0 : m * len / fabsf(dy);   // how wide the line is along a row
    for (int y = ya; y < yb; y++) {
        float uy = y + .5f - y0, mid = x0 + uy * slope;
        int xa = imax(0, (int)(flat ? lo : fmaxf(lo, mid - half - 1))), xb = imin(W, (int)(flat ? hi : fminf(hi, mid + half + 1)) + 1);
        Px *p = row(y);
        need(xa, xb);
        float ux = xa + .5f - x0, off = (ux * dy - uy * dx) * n, at = (ux * dx + uy * dy) * n;      // across it, along it
        for (int x = xa; x < xb; x++, ux += 1, off += dy * n, at += dx * n) {
            float d = fabsf(off);
            if (at < 0) d = sqrtf(ux * ux + uy * uy); else if (at > len) d = sqrtf((ux - dx) * (ux - dx) + (uy - dy) * (uy - dy));
            if (d < w + .5f) blend(p[x], c, a * fminf(1, w + .5f - d));
        }
    }
}
// part of a circle, round at the ends, its colour from a to b along the way; core: how white its middle is
void arc(float x, float y, float r, float from, float to, float w, Col a, Col b, float op, float core = 0) {
    r *= U; w *= U / 2;
    const Pt e0 = { r * cosf(from), r * sinf(from) }, e1 = { r * cosf(to), r * sinf(to) }, mid = { cosf((from + to) / 2), sinf((from + to) / 2) };
    const float half = (to - from) / 2, edge = cosf(half) * r, r2 = r * r, n = .5f / r, across = .25f / r;
    const bool round = half >= PI;
    around(sx(x), sy(y), r - w - 1, r + w + 1, half < PI / 2 ? fmaxf(e0.y, e1.y) + w + 1 : r + w + 1, [=](Px &p, float d2, float dx, float dy) {
        float off = fabsf(d2 - r2) * n;
        if (!round && dx * mid.x + dy * mid.y < edge) {
            const float ax = dx - e0.x, ay = dy - e0.y, bx = dx - e1.x, by = dy - e1.y, k = fminf(ax * ax + ay * ay, bx * bx + by * by);
            if (k > (w + 1) * (w + 1)) return;
            off = sqrtf(k);
        }
        Col c = mix(a, b, clamp1((dx - dy) * across + .5f));
        if (core > 0 && off < w * .45f) c = mix(c, WHITE, core * clamp1(w * .45f - off));
        blend(p, c, op * clamp1(w + .5f - off));
    });
}
inline int cover(const splash_text_t &s, int x, int y) { int b = s.px[(y * s.w + x) >> 1]; return x & 1 ? b & 15 : b >> 4; }   // 0..15
void text(const splash_text_t &s, float pen, int base, Col c, float a) {    // pixels
    if (a <= 0) return;
    const int k = (int)(a * 4370);                                          // 15 * k / 256 = 256 * a
    int x0 = (int)lroundf(pen) + s.dx, y0 = base + s.dy;
    if (y0 >= M->y1 || y0 + s.h <= M->y0) return;
    need(imax(0, x0), imin(W, x0 + s.w));
    for (int y = imax(M->y0, y0); y < imin(M->y1, y0 + s.h); y++)
        for (int x = imax(0, -x0) & ~1; x < imin(s.w, W - x0); x += 2) {
            const int b = s.px[((y - y0) * s.w + x) >> 1];
            if (!b) continue;
            Px *p = row(y) + x0 + x;
            blend(p[0], c, (b >> 4) * k >> 8); blend(p[1], c, (b & 15) * k >> 8);
        }
}
void middle(const splash_text_t &s, float base, Col c, float a) { text(s, (W - s.adv) / 2, (int)lroundf(sy(base)), c, a); }

// ---- light, in units; reach: how far it carries
template <class F> void nodes(float x0, float y0, float x1, float y1, F f) {  // pixels
    for (int j = imax(0, (int)ceilf(y0 / G)); j <= imin(GH - 1, (int)floorf(y1 / G)); j++)
        for (int i = imax(0, (int)ceilf(x0 / G)); i <= imin(GW - 1, (int)floorf(x1 / G)); i++) f(M->light[j][i], (float)(i * G), (float)(j * G));
}
inline void add(Light &l, Col c, float a) { const float k = a / FULL; l.r += c.r * k; l.g += c.g * (a / FULL_G); l.b += c.b * k; }
void glow(float x, float y, float reach, Col c, float a) {
    if (a <= 0) return;
    x = sx(x); y = sy(y); reach *= U; const float k = 1 / (reach * reach);
    nodes(x - reach, y - reach, x + reach, y + reach, [=](Light &l, float px, float py) { const float q = 1 - ((px - x) * (px - x) + (py - y) * (py - y)) * k; if (q > 0) add(l, c, a * q * q * q); });
}
void haze(float x0, float y0, float x1, float y1, float a, float b) {        // two wide clouds of colour. Their shape is kept: it never changes
    if (!M->hazed) {
        M->hazed = true;
        for (int j = 0; j < GH; j++) for (int i = 0; i < GW; i++) for (int k = 0; k < 2; k++) {
            const float dx = i * G / U - (k ? x1 : x0), dy = j * G / U - TOP - (k ? y1 : y0), q = clamp1(1 - (dx * dx + dy * dy) / (150 * 150));
            M->haze[j][i][k] = q * q * q;
        }
    }
    for (int j = 0; j < GH; j++) for (int i = 0; i < GW; i++) { add(M->light[j][i], BLUE, a * M->haze[j][i][0]); add(M->light[j][i], PINK, b * M->haze[j][i][1]); }
}
void glow_ring(float x, float y, float r, float reach, Col c, float a, float from = 0, float to = 7) {
    if (a <= .004f) return;
    x = sx(x); y = sy(y); r *= U; reach *= U;
    const float mid = (from + to) / 2, half = (to - from) / 2;
    const float in = r > reach ? (r - reach) * (r - reach) : 0, out = (r + reach) * (r + reach);
    nodes(x - r - reach, y - r - reach, x + r + reach, y + r + reach, [=](Light &l, float px, float py) {
        const float dx = px - x, dy = py - y, d2 = dx * dx + dy * dy;
        if (d2 <= in || d2 >= out) return;
        const float d = sqrtf(d2), q = (d - r) / reach;
        float k = (1 - q * q) * (1 - q * q);
        if (half < 3.2f) { float o = atan2f(dy, dx) - mid; o = fabsf(o - 2 * PI * roundf(o / (2 * PI))) - half; if (o > 0) k *= clamp1(1 - o * d / reach); }
        add(l, c, a * k);
    });
}
void glow_line(float x0, float y0, float x1, float y1, float reach, Col c, float a) {
    if (a <= 0) return;
    x0 = sx(x0); x1 = sx(x1); y0 = sy(y0); y1 = sy(y1); reach *= U;
    const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy + .01f;
    nodes(fminf(x0, x1) - reach, fminf(y0, y1) - reach, fmaxf(x0, x1) + reach, fmaxf(y0, y1) + reach, [=](Light &l, float px, float py) {
        const float ux = px - x0, uy = py - y0, k = clamp1((ux * dx + uy * dy) / len2), ex = ux - k * dx, ey = uy - k * dy, q = (ex * ex + ey * ey) / (reach * reach);
        if (q < 1) add(l, c, a * (1 - q) * (1 - q));
    });
}
constexpr float GAP = 1.5f * U, SPACE = 8 * U;
constexpr int kLetters = (int)(sizeof kWord / sizeof *kWord);
float word_left(void) { float w = SPACE - GAP; for (const auto &g : kWord) w += g.adv + GAP; return (W - w) / 2; }
void halo_add(const splash_text_t &s, float pen, int base) {
    for (int y = 0; y < s.h; y += 2) for (int x = 0; x < s.w; x += 2) {
        const int i = ((int)pen + s.dx + x + G / 2) / G, j = (base + s.dy + y + G / 2) / G;
        if (i >= 0 && i < GW && j >= 0 && j < GH) M->halo[j][i] += cover(s, x, y) * (4.f / (15 * G * G));
    }
}
void halo_make(int key) {                                                   // the name's shape, blurred. key: its baseline, or 0 for the waterfall's
    if (M->halo_of == key + 1) return;
    memset(M->halo, 0, sizeof M->halo); M->halo_of = key + 1;
    if (key) { float x = word_left(); for (int i = 0; i < kLetters; i++) { if (i == 7) x += SPACE; halo_add(kWord[i], x, key); x += kWord[i].adv + GAP; } }
    else halo_add(kBig, (float)((W - kBig.w) / 2), H / 2);
    float tmp[GW > GH ? GW : GH];
    for (int pass = 0; pass < 3; pass++) {
        for (int j = 0; j < GH; j++) { for (int i = 0; i < GW; i++) { float v = 0; for (int k = -2; k <= 2; k++) v += M->halo[j][imin(GW - 1, imax(0, i + k))]; tmp[i] = v / 5; } memcpy(M->halo[j], tmp, sizeof M->halo[j]); }
        for (int i = 0; i < GW; i++) { for (int j = 0; j < GH; j++) { float v = 0; for (int k = -2; k <= 2; k++) v += M->halo[imin(GH - 1, imax(0, j + k))][i]; tmp[j] = v / 5; } for (int j = 0; j < GH; j++) M->halo[j][i] = tmp[j]; }
    }
}
void word_glow(float base, float t, float t0, Col a, Col b) {
    if (t <= t0) return;
    halo_make((int)lroundf(sy(base)));
    const float left = word_left(), span = W - 2 * left;
    for (int i = 0; i < GW; i++) {
        const float at = (i * G - left) / span, p = seg(t, t0 + at * .6f, t0 + at * .6f + .6f), flash = 1 + 1.4f * (1 - seg(t, t0 + at * .6f + .2f, t0 + at * .6f + 1.4f));
        if (p > 0) for (int j = 0; j < GH; j++) if (M->halo[j][i] > .004f) add(M->light[j][i], mix(a, b, smooth(seg(at, .68f, .78f))), M->halo[j][i] * p * flash);
    }
}
// Light past full turns white, as on a camera. Changes too small to see are left out, so the block needn't be drawn again
void expose(void) {
    for (int j = 0; j < GH; j++) for (int i = 0; i < GW; i++) {
        const Light &l = M->light[j][i];
        const float m = fmaxf(l.r, fmaxf(l.g, l.b)), over = m > .8f ? (m - .8f) * .35f : 0, v[3] = { l.r + over, l.g + over, l.b + over };
        int *o = M->node[j][i], n[3]; bool moved = M->all;
        for (int k = 0; k < 3; k++) {
            const float e = v[k] - .7f;
            n[k] = (int)((e < 0 ? v[k] : .7f + .3f * e / (e + .3f)) * (k == 1 ? FULL_G : FULL));
            moved |= n[k] - o[k] > SEEN || o[k] - n[k] > SEEN;
        }
        if (moved) memcpy(o, n, sizeof n);
        M->moved[j][i] = moved;
    }
}
void sky(Col top, Col bottom) { for (int j = 0; j < GH; j++) for (auto &l : M->light[j]) { l = {}; add(l, mix(top, bottom, (float)j / (GH - 1)), 1); } }
void bar_glow(float bar) { glow_line(90, 158.5f, 90 + bar * 140, 158.5f, 9, CYAN, .3f); glow(90 + bar * 140, 158.5f, 16, PINK, .7f); }

// HOPTICS P4, a letter at a time from t0
void word(float base, float t, float t0) {
    float x = word_left();
    for (int i = 0; i < kLetters; i++) {
        const float p = ease(seg(t, t0 + i * .07f, t0 + i * .07f + .5f));
        if (i == 7) x += SPACE;
        text(kWord[i], x, (int)lroundf(sy(base + (1 - p) * 9)), i >= 7 ? CYAN : TEXT, p);
        x += kWord[i].adv + GAP;
    }
}
void foot(float t, float bar, float tag_base, float tag_at) {
    if (tag_base > 0) middle(kTag, tag_base, MUTED, seg(t, tag_at, tag_at + .7f));
    const float a = seg(t, .4f, .9f);
    middle(kStarting, 149, MUTED, a);
    const int x0 = (int)sx(90), x1 = (int)sx(230), full = x0 + (int)(bar * (x1 - x0));
    for (int y = imax(M->y0, (int)sy(157)); y < imin(M->y1, (int)sy(160)); y++) {
        need(x0, x1);
        for (int x = x0; x < x1; x++) blend(row(y)[x], x < full ? mix(CYAN, PINK, (float)(x - x0) / (x1 - x0)) : LINE, a);
    }
}
uint32_t bits(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; return x ^ x >> 16; }
float noise(int x, int n) { return (bits((uint32_t)x * 131u + (uint32_t)n * 7919u) & 0xFFFF) / 65536.f; }

// 0: the logo the other Hoptics boards start with, sending
const Col ARCS[3] = { CYAN, GREEN, VIOLET };
struct Arc { float p, beat; };
Arc arc_at(int i, float t) { return { ease(seg(t, .8f + i * .45f, 1.5f + i * .45f)), .6f + .4f * fmaxf(0, sinf(t * 4 - i * 1.1f)) }; }
Col wave(float q) { return q < .4f ? mix(CYAN, BLUE, q * 2.5f) : mix(BLUE, PINK, (q - .4f) * 1.6f); }
void signal_light(float t, float bar) {
    sky(hex(0x00020A), hex(0x02040E));
    const float x = 160, y = 58, in = seg(t, 0, 1.5f);
    haze(70, 20, 262, 120, .26f * in, .22f * in);
    for (int i = 0; i < 4; i++) { const float q = frac(t * .45f + i / 4.f); glow_ring(x, y, 10 + q * 190, 14, wave(q), .42f * (1 - q) * seg(t, .4f, 1.2f)); }
    for (int i = 0; i < 3; i++) { const Arc a = arc_at(i, t); if (a.p > 0) glow_ring(x, y, 19.f + i * 13, 7.5f, ARCS[i], .62f * a.p * a.beat, -PI / 2 - .87f * a.p, -PI / 2 + .87f * a.p); }
    const float on = ease(seg(t, 0, .6f)), beat = .75f + .25f * sinf(t * 4);
    glow(x, y, 75, BLUE, .4f * on * beat); glow(x, y, 24, CYAN, .8f * on * beat);
    word_glow(104, t, 2.2f, BLUE, CYAN);
    bar_glow(bar);
}
void signal_(float t, float bar) {
    const float x = 160, y = 58;
    for (int i = 0; i < 4; i++) { const float q = frac(t * .45f + i / 4.f); ring(x, y, 10 + q * 190, 1.2f, mix(wave(q), WHITE, .25f), .6f * (1 - q) * seg(t, .4f, 1.2f)); }
    for (int i = 0; i < 3; i++) {
        const Arc a = arc_at(i, t); const float h = .87f * a.p;
        if (a.p <= 0) continue;
        arc(x, y, 19.f + i * 13, -PI / 2 - h, -PI / 2 + h, 4, ARCS[i], ARCS[i], a.p * (.5f + .5f * a.beat), (a.beat - .5f) * 1.5f);
    }
    dot(x, y, 8 * ease(seg(t, 0, .6f)), CYAN, 1);
    word(104, t, 2.2f);
    foot(t, bar, 124, 3.6f);
}

// 1: a message hops across the mesh, lands, and draws the Hoptics badge
const Pt NODES[] = { {14, 132}, {52, 104}, {88, 132}, {104, 76}, {60, 42},  {22, 66},  {132, 24}, {160, 48}, {204, 22}, {222, 74},
                     {262, 46}, {300, 20}, {304, 72}, {270, 108}, {232, 130}, {296, 140}, {24, 18},  {186, 118}, {132, 118} };
constexpr int kNodes = sizeof NODES / sizeof *NODES;
const int HOPS[] = { 0, 1, 5, 4, 3, 7 };
constexpr int kHops = sizeof HOPS / sizeof *HOPS;
const Col DOTS[4] = { CYAN, GREEN, VIOLET, BLUE };
Col dot_col(int i) { return i % 5 == 2 ? PINK : i % 5 == 4 ? AMBER : DOTS[i % 4]; }
Pt leg(int i, float f) { const Pt &a = NODES[HOPS[i]], &b = NODES[HOPS[i + 1]]; return { a.x + (b.x - a.x) * smooth(f), a.y + (b.y - a.y) * smooth(f) }; }
int hop_of(int i) { for (int j = 0; j < kHops; j++) if (HOPS[j] == i) return j; return -1; }
struct Hop { float done, dim, k; };
Hop hop_at(float t) { const float d = seg(t, 4, 4.7f); return { d, 1 - .72f * d, seg(t, 1, 4) * (kHops - 1) }; }

void badge(float x, float y, float r, float p) {
    const float round = ease(seg(p, 0, .5f)), k = seg(p, .4f, 1) * 3;
    if (round > 0) arc(x, y, r, -PI / 2, -PI / 2 + 2 * PI * round, 3, CYAN, VIOLET, 1);
    if (k <= 0) return;
    const Pt q[4] = { {x - .58f * r, y + .3f * r}, {x - .2f * r, y - .22f * r}, {x + .12f * r, y + .12f * r}, {x + .52f * r, y - .42f * r} };
    const Col col[4] = { CYAN, GREEN, BLUE, VIOLET };
    for (int i = 0; i < 3; i++) {
        const float f = clamp1(k - i);
        if (f > 0) line(q[i].x, q[i].y, q[i].x + (q[i + 1].x - q[i].x) * f, q[i].y + (q[i + 1].y - q[i].y) * f, 3, mix(CYAN, VIOLET, (i + .5f) / 3), 1);
    }
    for (int i = 0; i < 4; i++) if (k >= i) dot(q[i].x, q[i].y, r * .13f, col[i], .8f);
}
void hop_light(float t, float bar) {
    sky(hex(0x00040C), hex(0x020A12));
    const Hop h = hop_at(t);
    haze(60, 110, 270, 40, .2f * seg(t, 0, 1.5f), .2f * seg(t, .5f, 2));
    for (int i = 0; i + 1 < kHops; i++) {
        const float f = clamp1(h.k - i);
        if (f <= 0) continue;
        const Pt &a = NODES[HOPS[i]], p = leg(i, f);
        glow_line(a.x, a.y, p.x, p.y, 11, CYAN, .5f * (1 - .8f * h.done));
        if (f < 1) { glow(p.x, p.y, 38, CYAN, .9f); glow(p.x, p.y, 16, WHITE, .9f); }
    }
    for (int i = 0; i < kNodes; i++) {
        if (i == HOPS[kHops - 1] && h.done > 0) continue;
        const int hop = hop_of(i); const bool on = hop >= 0 && t > 1 && h.k >= hop;
        const float p = ease(seg(t, NODES[i].x / 420, .5f + NODES[i].x / 420)), q = on ? seg(h.k, hop, hop + .9f) : 1;
        glow(NODES[i].x, NODES[i].y, on ? 24 : 17, on ? CYAN : dot_col(i), (on ? .9f : .7f) * p * h.dim);
        if (q < 1) glow_ring(NODES[i].x, NODES[i].y, 4 + q * 30, 9, CYAN, .8f * (1 - q));
    }
    if (t > 4) {                                                            // it lands
        const float q = seg(t, 4, 5.2f), r = ease(seg(t, 4, 4.7f));
        glow(160, 45, 130, CYAN, 1.3f * (1 - q) * (1 - q));
        glow_ring(160, 45, 27 + q * 150, 22, PINK, .8f * (1 - q));
        glow_ring(160, 45, 27, 14, CYAN, .45f * r, PI / 2, 3 * PI / 2); glow_ring(160, 45, 27, 14, VIOLET, .7f * r, -PI / 2, PI / 2);
    }
    word_glow(105, t, 4.9f, BLUE, CYAN);
    bar_glow(bar);
}
void first_hop(float t, float bar) {
    const Hop h = hop_at(t);
    const float top = M->y0 / U - TOP - 1, bottom = M->y1 / U - TOP + 1;
    for (int i = 0; i < kNodes; i++)
        for (int j = i + 1; j < kNodes; j++) {
            const Pt &a = NODES[i], &b = NODES[j];
            if (fmaxf(a.y, b.y) < top || fminf(a.y, b.y) > bottom) continue;
            if ((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) < 63 * 63)
                line(a.x, a.y, b.x, b.y, 1, mix(dot_col(i), dot_col(j), .5f), .5f * h.dim * seg(t, .3f + a.x / 420, .9f + a.x / 420));
        }
    for (int i = 0; i + 1 < kHops; i++) {
        const float f = clamp1(h.k - i);
        if (f <= 0) continue;
        const Pt &a = NODES[HOPS[i]], p = leg(i, f);
        line(a.x, a.y, p.x, p.y, 2, mix(CYAN, WHITE, .35f * (1 - h.done)), 1 - .75f * h.done);
        if (f < 1) dot(p.x, p.y, 3.4f, WHITE);
    }
    for (int i = 0; i < kNodes; i++) {
        if (i == HOPS[kHops - 1] && h.done > 0) continue;                   // the badge takes its place
        const int hop = hop_of(i); const bool on = hop >= 0 && t > 1 && h.k >= hop;
        const float p = ease(seg(t, NODES[i].x / 420, .5f + NODES[i].x / 420)), q = on ? seg(h.k, hop, hop + .9f) : 1;
        dot(NODES[i].x, NODES[i].y, (on ? 4 : 2.6f) * p, on ? CYAN : dot_col(i), on ? 1 : .6f, h.dim);
        if (q < 1) ring(NODES[i].x, NODES[i].y, 4 + q * 30, 1.5f, CYAN, .9f * (1 - q));
    }
    if (t > 4) badge(160, 45, 27, seg(t, 4, 5.4f));
    word(105, t, 4.9f);
    foot(t, bar, 125, 6);
}

// 2: the name comes in on a radio waterfall. In cells: LPU lines to a unit
constexpr float LPU = U / CELL;
constexpr int kFall = (int)(107 * LPU) & ~(G / CELL - 1), kNameAt = (int)(60 * LPU), kFallTop = (int)((30 + TOP) * U) & ~(G - 1);
static_assert(kFall <= FALL && kFallTop % G == 0 && CELL == 2);
int fall_now(float t) { const float s = seg(t, 0, 5); return (int)((-20 + s * (2 - s) * 152) * LPU); }   // the newest line: fast at first, then it settles
float fall_calm(float t) { return 1 - .35f * seg(t, 4.6f, 6); }
int hear(int n) {                                                           // line n, worked out the first time it is asked for
    const int at = ((n % FALL) + FALL) % FALL;
    if (M->line[at] == n + 100000) return at;
    M->line[at] = n + 100000;
    const float l = n / LPU, chirp = l > 18 && l < 44 ? 95 + fmodf((l - 18) * 6, 130) : -99;
    const bool key = ((int)floorf(l / 8) % 3) != 0;
    const int r = kBig.h - 1 - (n - kNameAt);
    for (int cx = 0; cx < COLS; cx++) {
        const float x = cx / LPU;
        float v = .1f + .17f * noise(cx, n) + M->fall[cx];
        if (fabsf(x - 52) < 1.6f) v += .3f;                                 // two carriers, one of them keyed
        if (key && fabsf(x - 268) < 1.6f) v += .36f;
        if (fabsf(x - chirp) < 3) v += .55f;
        const int c = cx - (COLS - kBig.w) / 2;
        M->air[at][cx] = (uint8_t)(clamp1(v) * 255);
        M->name[at][cx] = r >= 0 && r < kBig.h && c >= 0 && c < kBig.w ? (uint8_t)(cover(kBig, c, r) / 15.f * (.8f + .1f * noise(cx, n + 5000)) * 255) : 0;
    }
    return at;
}
int heard(int at, int x, int calm) { return imin(255, (M->air[at][x] * calm >> 8) + M->name[at][x]); }
void fall_light(float t, float bar) {
    sky(hex(0x000000), hex(0x00020A));
    const int now = fall_now(t); const float bot = 30 + kFall / LPU;
    glow_line(0, 27, 320, 27, 16, CYAN, .18f);
    glow_line(52, bot, 52, bot + 1, 9, PINK, .3f * fall_calm(t));
    // the name's own light, moving down with it. Its bitmap is in cells, twice as big on the screen
    halo_make(0);
    const float mid = kFallTop + (now - kNameAt - kBig.h / 2.f) * CELL;     // its middle, pixels
    for (int i = 0; i < GW; i++) for (int j = 0; j < GH; j++) { const float q = (i * G / U - 52) / 12; M->lift[j][i] = (uint8_t)(fabsf(q) < 1 ? 60 * (1 - q * q) * fall_calm(t) : 0); }
    for (int j = kFallTop / G; j < GH; j++) for (int i = 0; i < GW; i++) {
        const float hy = (H / 2 + kBig.dy + kBig.h / 2.f + (j * G - mid) / CELL) / G, hx = (W / 2 + (i * G - W / 2) / (float)CELL) / G;
        const int a = (int)floorf(hy), b = (int)hx;
        if (a < 0 || a >= GH - 1 || b >= GW - 1) continue;
        const float u = hx - b, v = hy - a, k = (M->halo[a][b] * (1 - u) + M->halo[a][b + 1] * u) * (1 - v) + (M->halo[a + 1][b] * (1 - u) + M->halo[a + 1][b + 1] * u) * v;
        M->lift[j][i] = (uint8_t)imin(120, M->lift[j][i] + (int)(130 * k));
    }
    bar_glow(bar);
}
void waterfall(float t, float bar) {
    const int now = fall_now(t), calm = (int)(256 * fall_calm(t));
    for (int y = M->y0; y < M->y1; y += CELL) {
        const int l = (y - kFallTop) / CELL;
        if (y < kFallTop || l >= kFall) continue;
        const int at = hear(now - l), v = y - M->y0;
        const uint8_t *air = M->air[at], *name = M->name[at], *g = M->lift[M->y0 / G], *h = M->lift[M->y0 / G + 1];
        uint32_t *o = (uint32_t *)(M->out + v * W);
        for (int b = 0; b < BLOCKS; b++) {
            int p = (g[b] * (G - v) + h[b] * v) * 32; const int s = ((g[b + 1] * (G - v) + h[b + 1] * v) * 32 - p) / (G / CELL);
            for (int i = 0; i < G / CELL; i++, p += s) { const int q = (*air++ * calm >> 8) + *name++ + (p >> 8); *o = o[W / 2] = M->heat[q > 255 ? 255 : q]; o++; }
        }
        memset(M->lit, DRAWN, sizeof M->lit);
    }
    if (M->y0 < kFallTop) {                                                 // the newest line again, as a spectrum
        float ax = 0, ay = 0;
        const int at = hear(now);
        for (int x = 0; x < COLS; x += 3) {
            const float vx = x / LPU, v = heard(at, x, calm) / 255.f, vy = 30 - 3 - fminf(24, (v + .12f * noise(x, 9000 + (int)(t * 20))) * 22);
            if (x) line(ax, ay, vx, vy, .9f, mix(CYAN, WHITE, clamp1(v * 1.5f - .3f)), 1);
            ax = vx; ay = vy;
        }
    }
    foot(t, bar, 0, 0);
}

// 3: repeaters answer each other along a ridge as the aurora fades into dawn
const Pt PEAKS[] = { {36, 92}, {112, 70}, {206, 82}, {286, 62} };
float dawn_at(float t) { return smooth(seg(t, 1, 7.5f)); }
void hill(int n, Col c, Col rim, float shine) {
    const Px v = px(c);
    const float *top = M->hills[n];
    constexpr int RIM = 14;
    if (M->peak[n] >= M->y1) return;
    Col edge[RIM];
    for (int i = 0; i < RIM; i++) { const float k = 1 - (float)i / RIM; edge[i] = mix(c, rim, shine * k * k); }
    for (int b = 0; b < BLOCKS; b++) {
        if (M->high[n][b] >= M->y1) continue;
        if (M->low[n][b] + 14 <= M->y0) { M->lit[b] = FLAT; M->flat[b] = v; continue; }
        const int x0 = b * G;
        need(x0, x0 + G);
        for (int x = x0; x < x0 + G; x++) {
            int k = (int)((M->y0 + 1 - top[x]) * 256);
            for (Px *p = row(M->y0) + x, *e = p + G * W; p < e; p += W, k += 256) if (k >= RIM * 256) *p = v; else if (k > 0) blend(*p, edge[k >> 8], imin(k, 256));
        }
    }
}
void ridge_light(float t, float) {
    const float dawn = dawn_at(t);
    const Col a = mix(hex(0x000108), hex(0x1A1290), dawn), b = mix(hex(0x020A20), hex(0xD0208C), dawn), c = mix(hex(0x043048), hex(0xFF8A10), dawn);
    for (int j = 0; j < GH; j++) { const float v = j * G / U - TOP; const Col s = v < 72 ? mix(a, b, smooth(clamp1((v + TOP) / (72 + TOP)))) : mix(b, c, smooth(seg(v, 72, 112))); for (auto &l : M->light[j]) { l = {}; add(l, s, 1); } }
    glow(159, 102, 130, AMBER, .55f * dawn); glow(159, 102, 46, hex(0xFFD060), .8f * dawn * dawn);   // the sun, still behind the ridge
    static const Col VC[3] = { GREEN, CYAN, VIOLET }, VT[3] = { CYAN, BLUE, PINK };
    static const float VY[3] = { 52, 62, 42 }, VF[3] = { .021f, .017f, .025f };
    const float va = .8f * (1 - dawn * .9f);
    for (int i = 0; i < GW; i++) for (int k = 0; k < 3; k++) {              // the aurora: bright along its foot, in rays above it
        const float x = i * G / U, foot_y = VY[k] + 10 * sinf(x * VF[k] + t * .7f + k * 2), ray = .55f + .45f * sinf(x * .22f + 2 * sinf(x * .05f + t * .9f + k) + t * (k - 1)), tall = 34 + 20 * ray;
        for (int j = 0; j < GH; j++) {
            const float d = foot_y - (j * G / U - TOP);
            if (d < -6) break;
            if (d < tall) { const float q = d / tall; add(M->light[j][i], mix(VC[k], VT[k], clamp1(q * 1.3f)), va * ray * (d < 0 ? 1 + d / 6 : (1 - q) * (1 - q))); }
        }
    }
    for (int i = 0; i < 4; i++) if (t > 1 + i * .7f) { const float f = 1 - seg(t, 1 + i * .7f, 1.8f + i * .7f); glow(PEAKS[i].x, PEAKS[i].y - 7, 15 + 22 * f, CYAN, (.6f + .6f * f)); }
    word_glow(34, t, 3.6f, PINK, CYAN);
}
void ridgeline(float t, float bar) {
    const float dawn = dawn_at(t);
    if (dawn < 1) for (int i = 0; i < 60; i++) if (const float y = noise(i, 2) * 84 - TOP; sy(y) > M->y0 - 4 && sy(y) < M->y1 + 4) dot(noise(i, 1) * 320, y, .35f + .35f * noise(i, 3), WHITE, 0, (1 - dawn) * (.3f + .7f * fabsf(sinf(t * 1.5f + i))));   // stars
    const Col rim = mix(hex(0x1FA890), hex(0xFFB060), dawn);
    hill(0, mix(hex(0x051826), hex(0x8A1E78), dawn), rim, .55f);
    hill(1, mix(hex(0x030C16), hex(0x2C0C50), dawn), rim, .8f);
    hill(2, BG, rim, .15f);
    for (int i = 0; i < 4; i++) {
        const Pt &p = PEAKS[i];
        const bool on = t > 1 + i * .7f;
        line(p.x, p.y + 10, p.x, p.y - 6, 1.5f, on ? TEXT : GREY, 1);
        dot(p.x, p.y - 7, 2.8f, on ? CYAN : GREY, on ? 1 : 0);
        const float f = i < 3 ? smooth(seg(t, 1.1f + i * .7f, 1.7f + i * .7f)) : 0;
        if (f > 0) {                                                        // the message in the air, dashed
            const Pt &q = PEAKS[i + 1];
            float lx = p.x, ly = p.y - 7;
            for (int k = 1; k <= 32 && k / 32.f <= f; k++) {
                const float s = k / 32.f, x = p.x + (q.x - p.x) * s, y = p.y - 7 + (q.y - p.y) * s - 22 * sinf(s * PI);
                if (k % 2) line(lx, ly, x, y, 1.4f, mix(CYAN, WHITE, .4f), 1);
                lx = x; ly = y;
            }
        }
        const float w = frac(t * .8f + i * .3f);
        if (on) ring(p.x, p.y - 7, 3 + w * 16, 1.2f, CYAN, .8f * (1 - w));
    }
    word(34, t, 3.6f);
    foot(t, bar, 0, 0);
}

void once(void) {                                                           // shapes that never change
    const Col p[6] = { hex(0x00000C), hex(0x16128C), hex(0x7A1FD8), hex(0xFF2FA8), hex(0xFFC24A), WHITE };
    for (int i = 0; i < 256; i++) { const float f = i / 255.f * 4.999f; const Col c = mix(p[(int)f], p[(int)f + 1], f - (int)f); M->heat[i] = pack(c.r, c.g, c.b, 128) * 0x10001u; }
    for (int x = 0; x < COLS; x++) M->fall[x] = .05f * sinf(x / LPU * .04f);
    for (int i = 0; i < W; i++) {
        const float x = i / U;
        M->hills[0][i] = sy(78 + 9 * sinf(x * .03f + 1) + 5 * sinf(x * .071f));
        float v = 122;
        for (const Pt &q : PEAKS) v = fminf(v, q.y + 8 + fabsf(x - q.x) * .62f + 2.5f * sinf(x * .4f));
        M->hills[1][i] = sy(v);
        M->hills[2][i] = sy(134 + 5 * sinf(x * .035f) + 3 * sinf(x * .09f));
    }
    for (int n = 0; n < 3; n++) M->peak[n] = H;
    for (int n = 0; n < 3; n++) for (int b = 0; b < BLOCKS; b++) {
        M->high[n][b] = H;
        for (int x = b * G; x < (b + 1) * G; x++) { M->high[n][b] = fminf(M->high[n][b], M->hills[n][x]); M->low[n][b] = fmaxf(M->low[n][b], M->hills[n][x]); }
        M->peak[n] = fminf(M->peak[n], M->high[n][b]);
    }
    M->all = M->ready = true;
}
// A block of light alone, straight to the screen. Red and blue go through the sums together in one word, each with 5 bits
// below the point, green in another: they sit where a 565 pixel wants them, 16 bits up, and none goes below 0 or past its top
struct Two { uint32_t rb, g; };
inline Two two(int r, int g, int b) { return { (uint32_t)r * (1u << 22) + (uint32_t)b * (1u << 11), (uint32_t)g * (1u << 16) }; }   // (b may be negative: a step)
inline uint32_t high565(Two c, uint32_t d) { return ((c.rb + d * (1u << 22 | 1u << 11)) & 0xF81F0000) | ((c.g + (d << 16)) & 0x07E00000); }
void light_block(int j, int b, uint16_t *out) {
    const int *a = M->node[j][b], *e = a + 3, *c = M->node[j + 1][b], *f = c + 3;
    int l[3], r[3], dl[3], dr[3];
    for (int i = 0; i < 3; i++) { l[i] = a[i] >> 3; r[i] = e[i] >> 3; dl[i] = ((c[i] >> 3) - l[i]) / (G / 2); dr[i] = ((f[i] >> 3) - r[i]) / (G / 2); }
    for (int v = 0; v < G; v += 2) {
        constexpr int N = G / 2;
        const Two s = two((r[0] - l[0]) / N, (r[1] - l[1]) / N, (r[2] - l[2]) / N);
        Two w = two(l[0], l[1], l[2]);
        uint32_t *o = (uint32_t *)(out + v * W);
        const auto cells = [&](uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3) { o[0] = high565(w, d0) >> 16 | high565(w, d1); o[W / 2] = high565(w, d2) >> 16 | high565(w, d3); o++; w.rb += s.rb; w.g += s.g; };
        for (int x = 0; x < G; x += 4) if (v & 2) { cells(6, 22, 2, 18); cells(30, 14, 26, 10); } else { cells(0, 16, 24, 8); cells(4, 20, 28, 12); }   // DITHER / 8
        for (int i = 0; i < 3; i++) { l[i] += dl[i]; r[i] += dr[i]; }
    }
}
bool same(Px a, Px b) { return abs(a.r - b.r) < SEEN && abs(a.g - b.g) < SEEN && abs(a.b - b.b) < SEEN; }
bool band_done(void) {                                                      // false: nothing in it changed
    const int j = M->y0 / G; bool any = false;
    for (int b = 0; b < BLOCKS; b++) {
        const uint8_t lit = M->lit[b], was = M->was[j][b];
        M->was[j][b] = lit;
        if (lit == LIGHT) {
            const bool moved = M->moved[j][b] | M->moved[j][b + 1] | M->moved[j + 1][b] | M->moved[j + 1][b + 1];
            if (was == LIGHT && !moved) continue;
        }
        if (lit == FLAT && was == FLAT && !M->all && same(M->flat[b], M->shown[j][b])) continue;
        any = true;
        uint16_t *o = M->out + b * G;
        if (lit == LIGHT) light_block(j, b, o);
        else if (lit == FLAT) {
            const Px c = M->shown[j][b] = M->flat[b];
            for (int v = 0; v < G; v++) {
                const uint8_t *d = DITHER + (v & 3) * 4; uint32_t *q = (uint32_t *)(o + v * W);
                q[0] = q[2] = pack(c.r, c.g, c.b, d[0]) | pack(c.r, c.g, c.b, d[1]) << 16; q[1] = q[3] = pack(c.r, c.g, c.b, d[2]) | pack(c.r, c.g, c.b, d[3]) << 16;
            }
        } else if (lit == PICTURE) for (int v = 0; v < G; v++) {
            const Px *p = M->px + v * W + b * G; const uint8_t *d = DITHER + (v & 3) * 4; uint32_t *q = (uint32_t *)(o + v * W);
            const uint32_t d0 = d[0], d1 = d[1], d2 = d[2], d3 = d[3];
            for (int x = 0; x < G; x += 4, p += 4) { *q++ = pack(p[0].r, p[0].g, p[0].b, d0) | pack(p[1].r, p[1].g, p[1].b, d1) << 16; *q++ = pack(p[2].r, p[2].g, p[2].b, d2) | pack(p[3].r, p[3].g, p[3].b, d3) << 16; }
        }
    }
    return any;
}
}   // namespace

size_t splash_mem(void) { return sizeof(Mem); }
void splash_frame(int which, float t, float bar, uint16_t *fb, void *mem, void (*band)(uint16_t *, size_t)) {
    M = (Mem *)mem;
    if (!M->ready) once();
    which = which > 0 && which < SPLASHES ? which : 0;
    M->all = M->all || which != M->which;
    if (which != M->which) M->hazed = false;
    M->which = which;
    t = t > 0 ? fminf(t, 3600) : 0;                                         // (not a number: 0)
    bar = bar > 0 ? fminf(bar, 1) : 0;
    switch (which) {
    case 1: hop_light(t, bar); break;
    case 2: fall_light(t, bar); break;
    case 3: ridge_light(t, bar); break;
    default: signal_light(t, bar); break;
    }
    expose();
    for (M->y0 = 0; M->y0 < H; M->y0 = M->y1) {
        M->y1 = M->y0 + SPLASH_BAND;
        memset(M->lit, LIGHT, sizeof M->lit);
        M->out = fb + M->y0 * W;
        switch (which) {
        case 1: first_hop(t, bar); break;
        case 2: waterfall(t, bar); break;
        case 3: ridgeline(t, bar); break;
        default: signal_(t, bar); break;
        }
        if (band_done() && band) band(M->out, (size_t)W * SPLASH_BAND * 2);
    }
    M->all = false;
}
