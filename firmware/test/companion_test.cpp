// Host tests (ASan/UBSan) for the companion serial framing.
#include <stdio.h>
#include <stdlib.h>
#include "../main/cmp_frame.h"
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
static int feed(cmp_rx_t *r, const uint8_t *b, size_t n, int *frames) { int last = 0; for (size_t i = 0; i < n; i++) { int k = cmp_rx_byte(r, b[i]); if (k) { last = k; (*frames)++; } } return last; }
int main() {
    cmp_rx_t r = {}; int f = 0;
    uint8_t a[] = { 'x', '<', 3, 0, 1, 2, 3 };
    CHECK(feed(&r, a, sizeof a, &f) == 3 && f == 1 && r.buf[0] == 1 && r.buf[2] == 3, "basic");
    uint8_t z[] = { '<', 0, 0, '<', 1, 0, 9 }; f = 0;
    CHECK(feed(&r, z, sizeof z, &f) == 1 && f == 1 && r.buf[0] == 9, "zero length skipped");
    // oversize frame: dropped, and the next frame still parses
    uint8_t big[3 + 300]; big[0] = '<'; big[1] = 300 & 255; big[2] = 300 >> 8; for (int i = 0; i < 300; i++) big[3 + i] = '<'; f = 0;
    feed(&r, big, sizeof big, &f); CHECK(f == 0 && r.st == 0, "oversize dropped");
    uint8_t ok[] = { '<', 2, 0, 7, 8 }; f = 0;
    CHECK(feed(&r, ok, sizeof ok, &f) == 2 && f == 1, "after oversize");
    // exactly the max
    uint8_t mx[3 + CMP_FRAME_MAX]; mx[0] = '<'; mx[1] = CMP_FRAME_MAX; mx[2] = 0; memset(mx + 3, 5, CMP_FRAME_MAX); f = 0;
    CHECK(feed(&r, mx, sizeof mx, &f) == CMP_FRAME_MAX, "max size");
    uint8_t out[CMP_FRAME_MAX + 3];
    CHECK(cmp_tx_frame(ok + 3, 2, out, sizeof out) == 5 && out[0] == '>' && out[1] == 2 && out[2] == 0 && out[3] == 7, "tx");
    CHECK(cmp_tx_frame(mx, CMP_FRAME_MAX + 1, out, sizeof out) == 0 && cmp_tx_frame(mx, 0, out, sizeof out) == 0 && cmp_tx_frame(mx, 10, out, 12) == 0, "tx bounds");
    srand(3); for (int i = 0; i < 2000000; i++) { int k = cmp_rx_byte(&r, (uint8_t)rand()); CHECK(k >= 0 && k <= CMP_FRAME_MAX, "range"); }
    if (fails) { printf("companion_test: %d failure(s)\n", fails); return 1; }
    printf("companion_test: all passed\n"); return 0;
}
