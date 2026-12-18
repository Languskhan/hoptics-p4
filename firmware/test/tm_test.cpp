// Time Machine record format and day-file names (main/tm_fmt.h)
#include <time.h>
#include <stdlib.h>
#include "../main/tm_fmt.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
int main() {
    tm_rec_t a = {}; a.t = 1797000000u; a.rssi = -97; a.snr4 = -30; a.ptype = 4; a.route = 1; a.hops = 3; a.hash_size = 2;
    a.path_len = 6; a.tx = true; a.len = 133; for (int i = 0; i < 6; i++) a.path[i] = (uint8_t)(0x10 + i);
    uint8_t b[TM_REC]; tm_pack(&a, b); tm_rec_t r;
    CHECK(tm_unpack(b, &r)); CHECK(!memcmp(&a, &r, sizeof a));
    for (int i = 0; i < TM_REC; i++) for (int bit = 0; bit < 8; bit++) {      // every single flipped bit is caught
        uint8_t c[TM_REC]; memcpy(c, b, TM_REC); c[i] ^= (uint8_t)(1 << bit); CHECK(!tm_unpack(c, &r));
    }
    a.path_len = 200; tm_pack(&a, b); CHECK(tm_unpack(b, &r) && r.path_len == TM_PATH);   // capped on the way in
    srand(7); int ok = 0;
    for (int k = 0; k < 200000; k++) { uint8_t c[TM_REC]; for (int i = 0; i < TM_REC; i++) c[i] = (uint8_t)rand(); c[0] = TM_MAGIC; if (tm_unpack(c, &r)) { ok++; CHECK(r.path_len <= TM_PATH && r.hash_size <= 3); } }
    CHECK(ok < 200);                                                          // random junk almost never passes
    CHECK(tm_clamp8(-300.f) == -128 && tm_clamp8(300.f) == 127 && tm_clamp8(-2.6f) == -3);
    for (uint32_t t = 1600000000u; t < 4000000000u; t += 86400u * 3 + 12345) {
        time_t tt = t; struct tm g; gmtime_r(&tt, &g); int y, m, d; tm_ymd(t, &y, &m, &d);
        CHECK(y == g.tm_year + 1900 && m == g.tm_mon + 1 && d == g.tm_mday);
        char f[16]; tm_day_file(t, f, sizeof f); CHECK(tm_day_of_file(f) == (long)(t / 86400u));
    }
    const char *bad[] = {"20260231.bin", "20261301.bin", "2026121.bin", "20261218.bin ", "../12345678.bin", "2026121a.bin", "20261218.BIN", "20261218.bin.x", "19991231.bin", "", "20260000.bin"};
    for (const char *s : bad) CHECK(tm_day_of_file(s) == -1);
    CHECK(tm_day_of_file("20261218.bin") == 20805);
    printf(fails ? "tm: %d FAILED\n" : "tm: all passed\n", fails);
    return fails != 0;
}
