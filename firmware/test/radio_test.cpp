// Host tests (ASan/UBSan) for radio presets and their checks.
#include <stdio.h>
#include <math.h>
#include "../main/radio_presets.h"
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
int main() {
    char err[96];
    // every preset passes its own band check, at every TX power and path hash size
    for (int i = 0; i < HX_PRESET_N; i++) for (int tx = HX_TX_MIN; tx <= HX_TX_MAX; tx++) for (int ph = 1; ph <= 3; ph++) {
        hx_radio_cfg_t c = hx_radio_from_preset(i, (int8_t)tx, (uint8_t)ph);
        CHECK(hx_radio_check(&c, err, sizeof err), "preset %s: %s", HX_PRESETS[i].name, err);
        CHECK(hx_radio_match(c.freq, c.bw, c.sf) >= 0, "preset %s not matched", HX_PRESETS[i].name);
    }
    hx_radio_cfg_t d = hx_radio_default();
    CHECK(d.freq == 909.875f && d.bw == 62.5f && d.sf == 9 && d.cr == 5 && d.tx == 22 && d.path_hash == 2, "default is SMF");
    CHECK(fabsf(hx_weak_snr(9) - -7.0f) < 0.01f, "SF9 weak SNR stays -7");
    // out of range values are refused
    struct { void (*f)(hx_radio_cfg_t *); const char *what; } bad[] = {
        { [](hx_radio_cfg_t *c) { c->ver = 2; }, "version" },
        { [](hx_radio_cfg_t *c) { c->preset = (uint8_t)HX_PRESET_N; }, "preset index" },
        { [](hx_radio_cfg_t *c) { c->band = (uint8_t)HX_BAND_N; }, "band" },
        { [](hx_radio_cfg_t *c) { c->freq = NAN; }, "NaN freq" },
        { [](hx_radio_cfg_t *c) { c->bw = NAN; }, "NaN bw" },
        { [](hx_radio_cfg_t *c) { c->bw = 100; }, "bw" },
        { [](hx_radio_cfg_t *c) { c->sf = 6; }, "sf low" },
        { [](hx_radio_cfg_t *c) { c->sf = 13; }, "sf high" },
        { [](hx_radio_cfg_t *c) { c->cr = 4; }, "cr" },
        { [](hx_radio_cfg_t *c) { c->tx = 23; }, "tx high" },
        { [](hx_radio_cfg_t *c) { c->tx = -10; }, "tx low" },
        { [](hx_radio_cfg_t *c) { c->path_hash = 0; }, "path hash 0" },
        { [](hx_radio_cfg_t *c) { c->path_hash = 4; }, "path hash 4" },
        { [](hx_radio_cfg_t *c) { c->freq = 928.0f; }, "channel past 928" },
        { [](hx_radio_cfg_t *c) { c->freq = 901.99f; }, "below 902" },
        { [](hx_radio_cfg_t *c) { c->freq = 869.618f; }, "EU freq on the US band" },
        { [](hx_radio_cfg_t *c) { c->freq = INFINITY; }, "infinite freq" },
        { [](hx_radio_cfg_t *c) { c->band = RB_EU868; c->freq = 869.9f; c->bw = 500; }, "500 kHz past 870" },
    };
    for (auto &b : bad) { hx_radio_cfg_t c = hx_radio_default(); b.f(&c); CHECK(!hx_radio_check(&c, err, sizeof err) && err[0], "accepted bad %s", b.what); }
    // good custom values
    hx_radio_cfg_t c = hx_radio_default(); c.preset = HX_PRESET_CUSTOM; c.freq = 915.0f; c.bw = 250; c.sf = 11; c.cr = 8;
    CHECK(hx_radio_check(&c, err, sizeof err), "custom 915/250/SF11: %s", err);
    CHECK(hx_radio_match(915.0f, 250, 11) < 0, "custom not a preset");
    CHECK(hx_radio_check(&c, NULL, 0), "null err buffer");
    c.sf = 3; CHECK(!hx_radio_check(&c, NULL, 0), "null err buffer, bad value");
    char tiny[4]; c.sf = 13; CHECK(!hx_radio_check(&c, tiny, sizeof tiny) && strlen(tiny) == 3, "error truncated safely");
    CHECK(!hx_radio_check(NULL, err, sizeof err), "null settings");
    if (fails) { printf("radio_test: %d failure(s)\n", fails); return 1; }
    printf("radio_test: all passed\n");
    return 0;
}
