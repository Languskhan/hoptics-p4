// The start-up splash's pictures. The scenes are laid out on Hoptics Zero's 320 x 170 screen and drawn at this one's
// size: U pixels to a unit, and TOP units of extra room above.
#include <math.h>
#include <string.h>
#include "splash_draw.h"
#include "splash_text.h"

namespace {
constexpr int W = SPLASH_W, H = SPLASH_H, CELL = 2, COLS = W / CELL;        // the waterfall is drawn in cells of 2 x 2 pixels
constexpr float U = W / 320.f, TOP = (H / U - 170) / 2, PI = 3.14159265f;
struct Col { int r, g, b; };                                                // 8.8 fixed point
struct Px { uint16_t r, g, b; };
constexpr Col hex(uint32_t c) { return { (int)(c >> 16 & 255) << 8, (int)(c >> 8 & 255) << 8, (int)(c & 255) << 8 }; }
constexpr Col BG = hex(0x0A0F14), CYAN = hex(0x22D3EE), GREEN = hex(0x34D399), VIOLET = hex(0xA78BFA), BLUE = hex(0x5B8DEF),
              TEXT = hex(0xE6EDF3), MUTED = hex(0x8695A5), LINE = hex(0x243141), WHITE = hex(0xFFFFFF), GREY = hex(0x6D7F8F);
struct Pt { float x, y; };
struct Mem {
    Px px[W * SPLASH_BAND];
    int y0, y1;                                                             // the band being drawn
    float fall[COLS], veil[3][W], far[W], near[W], front[W];                // worked out once a frame, or once
    Col heat[256];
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
inline Px *row(int y) { return M->px + (y - M->y0) * W; }
inline Px px(Col c) { return { (uint16_t)c.r, (uint16_t)c.g, (uint16_t)c.b }; }

// f(distance, dx, dy) covers each pixel of this band between r0 and r1 from the point (pixels)
template <class F> void around(float cx, float cy, float r0, float r1, F f) {
    int ya = imax(M->y0, (int)(cy - r1)), yb = imin(M->y1, (int)(cy + r1) + 1);
    for (int y = ya; y < yb; y++) {
        float dy = y + .5f - cy, d2 = r1 * r1 - dy * dy;
        if (d2 <= 0) continue;
        float out = sqrtf(d2), in2 = r0 > 0 ? r0 * r0 - dy * dy : 0, in = in2 > 0 ? sqrtf(in2) : 0;
        int xa = imax(0, (int)(cx - out)), xb = imin(W, (int)(cx + out) + 1), ha = (int)(cx - in) + 1, hb = (int)(cx + in);   // ha..hb: the hole
        Px *p = row(y);
        for (int x = xa; x < xb; x++) {
            if (in > 1 && x >= ha && x < hb) { x = hb - 1; continue; }
            float dx = x + .5f - cx;
            f(p[x], sqrtf(dx * dx + dy * dy), dx, dy);
        }
    }
}
void dot(float x, float y, float r, Col c, float glow = 0, float a = 1) {
    if (r <= 0) return;
    x = sx(x); y = sy(y); r *= U;
    if (glow > 0) around(x, y, 0, r * 4, [=](Px &p, float d, float, float) { blend(p, c, .55f * glow * a * (1 - d / (r * 4))); });
    around(x, y, 0, r + 1, [=](Px &p, float d, float, float) { blend(p, c, a * clamp1(r + .5f - d)); });
}
void ring(float x, float y, float r, float w, Col c, float a) {
    if (a <= .004f) return;
    r *= U; w *= U / 2;
    around(sx(x), sy(y), r - w - 1, r + w + 1, [=](Px &p, float d, float, float) { blend(p, c, a * clamp1(w + .5f - fabsf(d - r))); });
}
void line(float x0, float y0, float x1, float y1, float w, Col c, float a) {
    if (a <= 0) return;
    x0 = sx(x0); x1 = sx(x1); y0 = sy(y0); y1 = sy(y1); w *= U / 2;
    const float m = w + 1, dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy, lo = fminf(x0, x1) - m, hi = fmaxf(x0, x1) + m;
    int ya = imax(M->y0, (int)(fminf(y0, y1) - m)), yb = imin(M->y1, (int)(fmaxf(y0, y1) + m) + 1);
    if (ya >= yb) return;
    const bool flat = fabsf(dy) < .01f;
    const float slope = flat ? 0 : dx / dy, half = flat ? 0 : m * sqrtf(len2) / fabsf(dy);   // how wide the line is along a row
    for (int y = ya; y < yb; y++) {
        float uy = y + .5f - y0, mid = x0 + uy * slope;
        int xa = imax(0, (int)(flat ? lo : fmaxf(lo, mid - half - 1))), xb = imin(W, (int)(flat ? hi : fminf(hi, mid + half + 1)) + 1);
        Px *p = row(y);
        for (int x = xa; x < xb; x++) {
            float ux = x + .5f - x0, k = len2 > 0 ? clamp1((ux * dx + uy * dy) / len2) : 0, ex = ux - k * dx, ey = uy - k * dy;
            blend(p[x], c, a * clamp1(w + .5f - sqrtf(ex * ex + ey * ey)));
        }
    }
}
// part of a circle, round at the ends, its colour from a to b along the way
void arc(float x, float y, float r, float from, float to, float w, Col a, Col b, float op) {
    r *= U; w *= U / 2;
    const Pt e0 = { r * cosf(from), r * sinf(from) }, e1 = { r * cosf(to), r * sinf(to) };
    around(sx(x), sy(y), r - w - 1, r + w + 1, [=](Px &p, float d, float dx, float dy) {
        float q = frac((atan2f(dy, dx) - from) / (2 * PI)) * 2 * PI, off = fabsf(d - r);
        if (q > to - from) {
            float ax = dx - e0.x, ay = dy - e0.y, bx = dx - e1.x, by = dy - e1.y;
            off = sqrtf(fminf(ax * ax + ay * ay, bx * bx + by * by));
        }
        blend(p, mix(a, b, clamp1((dx - dy) / (4 * r) + .5f)), op * clamp1(w + .5f - off));
    });
}
inline int cover(const splash_text_t &s, int x, int y) { int b = s.px[(y * s.w + x) >> 1]; return x & 1 ? b & 15 : b >> 4; }   // 0..15
void text(const splash_text_t &s, float pen, int base, Col c, float a) {    // pixels
    if (a <= 0) return;
    int x0 = (int)lroundf(pen) + s.dx, y0 = base + s.dy;
    for (int y = imax(M->y0, y0); y < imin(M->y1, y0 + s.h); y++)
        for (int x = imax(0, -x0); x < imin(s.w, W - x0); x++) blend(row(y)[x0 + x], c, a * cover(s, x, y - y0) / 15.f);
}
void middle(const splash_text_t &s, float base, Col c, float a) { text(s, (W - s.adv) / 2, (int)lroundf(sy(base)), c, a); }

// HOPTICS P4, a letter at a time from t0
void word(float base, float t, float t0) {
    constexpr int n = (int)(sizeof kWord / sizeof *kWord);
    constexpr float GAP = 1.5f * U, SPACE = 8 * U;
    float width = SPACE - GAP;
    for (const auto &g : kWord) width += g.adv + GAP;
    float x = (W - width) / 2;
    for (int i = 0; i < n; i++) {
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
    for (int y = imax(M->y0, (int)sy(157)); y < imin(M->y1, (int)sy(160)); y++)
        for (int x = x0; x < x1; x++) blend(row(y)[x], x < full ? CYAN : LINE, a);
}
void fill(int y, Col c) { Px *p = row(y), v = px(c); for (int x = 0; x < W; x++) p[x] = v; }
void ground(Col top, Col bottom) { for (int y = M->y0; y < M->y1; y++) fill(y, mix(top, bottom, (float)y / H)); }
uint32_t bits(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; return x ^ x >> 16; }
float noise(int x, int n) { return (bits((uint32_t)x * 131u + (uint32_t)n * 7919u) & 0xFFFF) / 65536.f; }

// 0: the logo the other Hoptics boards start with, sending
void signal_(float t, float bar) {
    ground(BG, hex(0x121B25));
    const float x = 160, y = 58;
    for (int i = 0; i < 4; i++) {
        const float q = frac(t * .45f + i / 4.f);
        ring(x, y, 10 + q * 190, 1.5f, CYAN, .16f * (1 - q) * seg(t, .4f, 1.2f));
    }
    const Col col[3] = { CYAN, GREEN, VIOLET };
    for (int i = 0; i < 3; i++) {
        const float p = ease(seg(t, .8f + i * .45f, 1.5f + i * .45f)), beat = .6f + .4f * fmaxf(0, sinf(t * 4 - i * 1.1f));
        if (p > 0) arc(x, y, 19.f + i * 13, -PI / 2 - .87f * p, -PI / 2 + .87f * p, 4, col[i], col[i], p * beat);
    }
    dot(x, y, 8 * ease(seg(t, 0, .6f)), CYAN, .7f + .3f * sinf(t * 4));
    word(104, t, 2.2f);
    foot(t, bar, 124, 3.6f);
}

// 1: a message hops across the mesh, lands, and draws the Hoptics badge
const Pt NODES[] = { {14, 132}, {52, 104}, {88, 132}, {104, 76}, {60, 42},  {22, 66},  {132, 24}, {160, 48}, {204, 22}, {222, 74},
                     {262, 46}, {300, 20}, {304, 72}, {270, 108}, {232, 130}, {296, 140}, {24, 18},  {186, 118}, {132, 118} };
constexpr int kNodes = sizeof NODES / sizeof *NODES;
const int HOPS[] = { 0, 1, 5, 4, 3, 7 };
constexpr int kHops = sizeof HOPS / sizeof *HOPS;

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
    for (int i = 0; i < 4; i++) if (k >= i) dot(q[i].x, q[i].y, r * .13f, col[i]);
}
void first_hop(float t, float bar) {
    ground(hex(0x081018), hex(0x0D1A22));
    const float done = seg(t, 4, 4.7f), dim = 1 - .72f * done;
    for (int i = 0; i < kNodes; i++)
        for (int j = i + 1; j < kNodes; j++) {
            const Pt &a = NODES[i], &b = NODES[j];
            if ((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) < 63 * 63)
                line(a.x, a.y, b.x, b.y, 1, hex(0x4F7F93), .5f * dim * seg(t, .3f + a.x / 420, .9f + a.x / 420));
        }
    const float k = seg(t, 1, 4) * (kHops - 1);
    for (int i = 0; i + 1 < kHops; i++) {
        const float f = clamp1(k - i);
        if (f <= 0) continue;
        const Pt &a = NODES[HOPS[i]], &b = NODES[HOPS[i + 1]];
        const float x = a.x + (b.x - a.x) * smooth(f), y = a.y + (b.y - a.y) * smooth(f);
        line(a.x, a.y, x, y, 2, CYAN, .9f * (1 - .75f * done));
        if (f < 1) dot(x, y, 3, WHITE, 1);
    }
    const Col col[4] = { CYAN, GREEN, VIOLET, BLUE };
    for (int i = 0; i < kNodes; i++) {
        if (i == HOPS[kHops - 1] && done > 0) continue;                     // the badge takes its place
        int hop = -1;
        for (int j = 0; j < kHops; j++) if (HOPS[j] == i) hop = j;
        const bool on = hop >= 0 && t > 1 && k >= hop;
        const float p = ease(seg(t, NODES[i].x / 420, .5f + NODES[i].x / 420));
        dot(NODES[i].x, NODES[i].y, (on ? 4 : 2.6f) * p, on ? CYAN : col[i % 4], on ? 1 : .5f, dim);
        const float q = on ? seg(k, hop, hop + .9f) : 1;
        if (q < 1) ring(NODES[i].x, NODES[i].y, 4 + q * 18, 1.5f, CYAN, .7f * (1 - q));
    }
    if (t > 4) badge(160, 45, 27, seg(t, 4, 5.4f));
    word(105, t, 4.9f);
    foot(t, bar, 125, 6);
}

// 2: the name comes in on a radio waterfall. In cells: LPU lines to a unit
constexpr float LPU = U / CELL;
constexpr int kFall = (int)(107 * LPU), kNameAt = (int)(60 * LPU), kFallTop = (int)((30 + TOP) * U) & ~(CELL - 1);
float heard(int cx, int n, float calm) {
    const float x = cx / LPU, l = n / LPU;
    float v = .1f + .17f * noise(cx, n) + M->fall[cx];
    if (fabsf(x - 52) < 1.6f) v += .3f;                                     // two carriers, one of them keyed
    if (fabsf(x - 268) < 1.6f && ((int)floorf(l / 8) % 3)) v += .36f;
    if (l > 18 && l < 44 && fabsf(x - 95 - fmodf((l - 18) * 6, 130)) < 3) v += .55f;   // a chirp
    v *= 1 - .6f * calm;
    const int r = kBig.h - 1 - (n - kNameAt), c = cx - (COLS - kBig.w) / 2;
    if (r >= 0 && r < kBig.h && c >= 0 && c < kBig.w) v += cover(kBig, c, r) / 15.f * (.72f + .2f * noise(cx, n + 5000) * (1 - calm));
    return clamp1(v);
}
void waterfall(float t, float bar) {
    const float s = seg(t, 0, 5), calm = seg(t, 4.6f, 6);
    const int now = (int)((-20 + s * (2 - s) * 152) * LPU);                 // the newest line: fast at first, then it settles
    for (int y = M->y0; y < M->y1; y += CELL) {
        const int l = (y - kFallTop) / CELL;
        if (y < kFallTop || l >= kFall) { for (int i = 0; i < CELL; i++) fill(y + i, hex(0x080D14)); continue; }
        Px *p = row(y);
        for (int x = 0; x < COLS; x++) p[x * 2] = p[x * 2 + 1] = px(M->heat[(int)(heard(x, now - l, calm) * 255)]);
        memcpy(p + W, p, W * sizeof *p);
    }
    if (M->y0 < kFallTop) {                                                 // the newest line again, as a spectrum
        float ax = 0, ay = 0;
        for (int x = 0; x < COLS; x += 3) {
            const float vx = x / LPU, vy = 30 - 3 - fminf(24, (heard(x, now, calm) + .12f * noise(x, 9000 + (int)(t * 20))) * 22);
            if (x) line(ax, ay, vx, vy, .8f, GREEN, 1);
            ax = vx; ay = vy;
        }
    }
    foot(t, bar, 0, 0);
}

// 3: repeaters answer each other along a ridge as the aurora fades into dawn
const Pt PEAKS[] = { {36, 92}, {112, 70}, {206, 82}, {286, 62} };
void hill(const float *top, Col c) {
    for (int y = M->y0; y < M->y1; y++) {
        Px *p = row(y), v = px(c);
        for (int x = 0; x < W; x++) { const float k = y + 1 - top[x]; if (k >= 1) p[x] = v; else if (k > 0) blend(p[x], c, k); }
    }
}
void ridgeline(float t, float bar) {
    const float dawn = smooth(seg(t, 1, 7.5f));
    const Col a = mix(hex(0x060A18), hex(0x182654), dawn), b = mix(hex(0x0A1828), hex(0x7A5496), dawn), c = mix(hex(0x0C2834), hex(0xFFA070), dawn);
    for (int y = M->y0; y < M->y1; y++) { const float v = y / U - TOP; fill(y, v < 72 ? mix(a, b, clamp1((v + TOP) / (72 + TOP))) : mix(b, c, seg(v, 72, 120))); }
    for (int i = 0; i < 46; i++) dot(noise(i, 1) * 320, noise(i, 2) * 74 - TOP, .45f, WHITE, 0, (1 - dawn) * (.3f + .6f * fabsf(sinf(t * 1.5f + i))));   // stars
    static const Col VC[3] = { GREEN, CYAN, VIOLET };
    const float va = .3f * (1 - dawn * .85f);
    for (int i = 0; i < 3; i++)
        for (int y = M->y0; y < M->y1; y++) {
            if (y > sy(30 + 9 + 34)) break;
            Px *p = row(y);
            for (int x = 0; x < W; x++) { const float d = y - M->veil[i][x]; if (d >= 0 && d < 34 * U) blend(p[x], VC[i], va * fminf(1, d / 4) * (1 - d / (34 * U))); }
        }
    hill(M->far, mix(hex(0x0C1E2C), hex(0x7E5482), dawn));
    hill(M->near, mix(hex(0x09141E), hex(0x30284E), dawn));
    hill(M->front, BG);
    for (int i = 0; i < 4; i++) {
        const Pt &p = PEAKS[i];
        const bool on = t > 1 + i * .7f;
        line(p.x, p.y + 10, p.x, p.y - 6, 1.5f, on ? TEXT : GREY, 1);
        dot(p.x, p.y - 7, 2.4f, on ? CYAN : GREY, on ? 1 : 0);
        const float f = i < 3 ? smooth(seg(t, 1.1f + i * .7f, 1.7f + i * .7f)) : 0;
        if (f > 0) {                                                        // the message in the air, dashed
            const Pt &q = PEAKS[i + 1];
            float lx = p.x, ly = p.y - 7;
            for (int k = 1; k <= 32 && k / 32.f <= f; k++) {
                const float s = k / 32.f, x = p.x + (q.x - p.x) * s, y = p.y - 7 + (q.y - p.y) * s - 22 * sinf(s * PI);
                if (k % 2) line(lx, ly, x, y, 1, CYAN, .85f);
                lx = x; ly = y;
            }
        }
        const float w = frac(t * .8f + i * .3f);
        if (on) ring(p.x, p.y - 7, 3 + w * 14, 1, CYAN, .5f * (1 - w));
    }
    word(34, t, 3.6f);
    foot(t, bar, 0, 0);
}

void once(void) {                                                           // shapes that never change
    const Col p[6] = { hex(0x040818), hex(0x0E225C), hex(0x146E96), CYAN, hex(0xC8FAF0), WHITE };
    for (int i = 0; i < 256; i++) { const float f = i / 255.f * 4.999f; M->heat[i] = mix(p[(int)f], p[(int)f + 1], f - (int)f); }
    for (int x = 0; x < COLS; x++) M->fall[x] = .05f * sinf(x / LPU * .04f);
    for (int i = 0; i < W; i++) {
        const float x = i / U;
        M->far[i] = sy(78 + 9 * sinf(x * .03f + 1) + 5 * sinf(x * .071f));
        float v = 122;
        for (const Pt &q : PEAKS) v = fminf(v, q.y + 8 + fabsf(x - q.x) * .62f + 2.5f * sinf(x * .4f));
        M->near[i] = sy(v);
        M->front[i] = sy(134 + 5 * sinf(x * .035f) + 3 * sinf(x * .09f));
    }
    M->ready = true;
}
void to565(uint16_t *out) {
    static const uint8_t order[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };   // dithered: no bands in the skies
    for (int y = M->y0; y < M->y1; y++) {
        const Px *p = row(y); const uint8_t *o = order + (y & 3) * 4;
        for (int x = 0; x < W; x++) {
            const uint32_t d = o[x & 3] * 16u;                              // 7968 / 65536 = 31 / 255, 16192 / 65536 = 63 / 255
            *out++ = (uint16_t)((((p[x].r * 7968u) >> 16) + d) >> 8 << 11 | (((p[x].g * 16192u) >> 16) + d) >> 8 << 5 | (((p[x].b * 7968u) >> 16) + d) >> 8);
        }
    }
}
}   // namespace

size_t splash_mem(void) { return sizeof(Mem); }
void splash_frame(int which, float t, float bar, uint16_t *fb, void *mem, void (*band)(uint16_t *, size_t)) {
    M = (Mem *)mem;
    if (!M->ready) once();
    t = t > 0 ? fminf(t, 3600) : 0;                                         // (not a number: 0)
    bar = bar > 0 ? fminf(bar, 1) : 0;
    if (which == 3) {
        static const float VY[3] = { 20, 30, 12 }, VF[3] = { .021f, .017f, .025f };
        for (int i = 0; i < 3; i++) for (int x = 0; x < W; x++) M->veil[i][x] = sy(VY[i] + 9 * sinf(x / U * VF[i] + t * .7f + i * 2));
    }
    for (M->y0 = 0; M->y0 < H; M->y0 = M->y1) {
        M->y1 = M->y0 + SPLASH_BAND;
        switch (which) {
        case 1: first_hop(t, bar); break;
        case 2: waterfall(t, bar); break;
        case 3: ridgeline(t, bar); break;
        default: signal_(t, bar); break;
        }
        uint16_t *out = fb + M->y0 * W;
        to565(out);
        if (band) band(out, (size_t)W * SPLASH_BAND * 2);
    }
}
