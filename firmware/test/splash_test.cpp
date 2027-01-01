// Host tests (ASan/UBSan) of the start-up splash (main/splash_draw.cpp): every picture, at any time, good or not, is drawn
// without a fault, it moves, and it ends complete. With a folder as argument it also writes frames there (PPM).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "../main/splash_draw.h"
static int fails = 0, bands = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
using Pic = std::vector<uint16_t>;
static void *mem;
static Pic p((size_t)SPLASH_W * SPLASH_H);                            // the screen: it keeps the last frame
static Pic frame(int w, float t, float bar) { splash_frame(w, t, bar, p.data(), mem, [](uint16_t *, size_t n) { bands += n == SPLASH_W * SPLASH_BAND * 2; }); return p; }
static void save(const char *dir, int w, int ms, const Pic &p) {
    char f[300]; snprintf(f, sizeof f, "%s/s%d_%05d.ppm", dir, w, ms);
    FILE *o = fopen(f, "wb"); if (!o) return;
    fprintf(o, "P6 %d %d 255\n", SPLASH_W, SPLASH_H);
    for (uint16_t v : p) { const unsigned char c[3] = { (unsigned char)((v >> 11) * 255 / 31), (unsigned char)((v >> 5 & 63) * 255 / 63), (unsigned char)((v & 31) * 255 / 31) }; fwrite(c, 1, 3, o); }
    fclose(o);
}
int main(int argc, char **argv) {
    mem = calloc(1, splash_mem());
    if (argc > 2) { for (int w = 0; w < SPLASHES; w++) for (int ms = 0; ms <= 9000; ms += atoi(argv[2])) save(argv[1], w, ms, frame(w, ms / 1000.f, ms / 8600.f)); free(mem); return 0; }
    std::vector<Pic> ends;
    for (int w = 0; w < SPLASHES; w++) {
        for (float t = 0; t < 10; t += .37f) frame(w, t, t / 9);
        CHECK(frame(w, 1, .1f) != frame(w, 3, .1f));                        // it moves
        CHECK(frame(w, 5, .1f) != frame(w, 5, .9f));                        // and so does the bar
        for (const Pic &e : ends) CHECK(e != frame(w, SPLASH_DONE, 1));
        ends.push_back(frame(w, SPLASH_DONE, 1));
    }
    frame(1, 1, 1); bands = 0; frame(0, 1, 1); CHECK(bands == SPLASH_H / SPLASH_BAND);   // a new picture: every row handed over once
    for (int w = 0; w < SPLASHES; w++) {                                    // drawing only what changed ends at the same picture as drawing it all
        for (float t = 0; t < SPLASH_DONE; t += .2f) frame(w, t, t / 9);
        frame(w, SPLASH_DONE, 1); frame(w, SPLASH_DONE, 1);
        const Pic a = frame(w, SPLASH_DONE, 1);
        memset(mem, 0, splash_mem());
        const Pic b = frame(w, SPLASH_DONE, 1);
        int off = 0;
        for (size_t i = 0; i < a.size(); i++) off += abs((a[i] >> 11) - (b[i] >> 11)) > 1 || abs((a[i] >> 5 & 63) - (b[i] >> 5 & 63)) > 1 || abs((a[i] & 31) - (b[i] & 31)) > 1;
        CHECK(off == 0);
    }
    for (int w : { -1, 0, 1, 2, 3, 4, 1 << 30 })
        for (float t : { -1.f, 1e30f, INFINITY, -INFINITY, NAN }) for (float b : { -5.f, 7.f, INFINITY, NAN }) if (w < 4 || t < 0) frame(w, t, b);
    free(mem);
    printf(fails ? "splash: %d FAILED\n" : "splash: ok\n", fails);
    return fails != 0;
}
