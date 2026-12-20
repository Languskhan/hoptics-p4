// Radio presets and checks (pure: no ESP-IDF, host-tested in test/radio_test.cpp).
// Values are the official MeshCore app presets (freq MHz / BW kHz / SF / CR), plus the local SMF preset.
// Frequency, bandwidth and SF must match the mesh; CR need not (the receiver reads it from each packet).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

typedef struct {
    const char *name;      // shown in lists
    const char *tag;       // short label for the status bar
    float freq, bw;
    uint8_t sf, cr;
    uint8_t band;          // RB_* below
} hx_preset_t;

enum { RB_US915 = 0, RB_EU868, RB_AU915, RB_NZ915, RB_VN920 };

// Index 0 is the default (what every Console ran before presets existed).
static const hx_preset_t HX_PRESETS[] = {
    { "Sac Valley (SMF)",        "SMF",   909.875f,  62.5f,  9, 5, RB_US915 },
    { "USA",                     "USA",   910.525f,  62.5f,  7, 5, RB_US915 },
    { "Canada",                  "CAN",   910.525f,  62.5f,  7, 5, RB_US915 },
    { "Southern California",     "SOCAL", 927.875f,  62.5f,  7, 5, RB_US915 },
    { "EU/UK (Narrow)",          "EU",    869.618f,  62.5f,  8, 8, RB_EU868 },
    { "Switzerland",             "CH",    869.618f,  62.5f,  8, 8, RB_EU868 },
    { "Czech Republic (Narrow)", "CZ",    869.432f,  62.5f,  7, 5, RB_EU868 },
    { "Hungary",                 "HU",    869.618f,  62.5f,  7, 5, RB_EU868 },
    { "Netherlands",             "NL",    869.618f,  62.5f,  7, 5, RB_EU868 },
    { "Netherlands (Limburg)",   "NL-L",  869.618f,  62.5f,  8, 8, RB_EU868 },
    { "Portugal 868",            "PT",    869.618f,  62.5f,  7, 6, RB_EU868 },
    { "Slovakia",                "SK",    869.618f,  62.5f,  7, 5, RB_EU868 },
    { "Australia",               "AU",    915.800f, 250.0f, 10, 5, RB_AU915 },
    { "Australia (Narrow)",      "AU-N",  916.575f,  62.5f,  7, 7, RB_AU915 },
    { "New Zealand (Narrow)",    "NZ",    917.375f,  62.5f,  7, 5, RB_NZ915 },
    { "Vietnam (Narrow)",        "VN",    920.250f,  62.5f,  8, 5, RB_VN920 },
};
#define HX_PRESET_N ((int)(sizeof HX_PRESETS / sizeof HX_PRESETS[0]))
#define HX_PRESET_CUSTOM 0xFF

// Band edges a whole channel (centre +/- BW/2) must fit inside.
typedef struct { const char *name; float lo, hi; } hx_band_t;
static const hx_band_t HX_BANDS[] = {
    { "US 902-928 MHz", 902.0f, 928.0f },
    { "EU 863-870 MHz", 863.0f, 870.0f },
    { "AU 915-928 MHz", 915.0f, 928.0f },
    { "NZ 915-928 MHz", 915.0f, 928.0f },
    { "VN 920-923 MHz", 920.0f, 923.0f },
};
#define HX_BAND_N ((int)(sizeof HX_BANDS / sizeof HX_BANDS[0]))

static const float HX_BWS[] = { 62.5f, 125.0f, 250.0f, 500.0f };
#define HX_BW_N 4

typedef struct {
    uint8_t ver;           // HX_RADIO_VER: anything else is ignored at load
    uint8_t preset;        // index into HX_PRESETS, or HX_PRESET_CUSTOM
    uint8_t sf, cr;
    float freq, bw;
    int8_t tx;             // dBm
    uint8_t path_hash;     // bytes per hop in flood paths (1..3)
    uint8_t band;          // RB_*: checks a custom setting
    uint8_t pad[3];
} hx_radio_cfg_t;
#define HX_RADIO_VER 1
#define HX_TX_MIN (-9)
#define HX_TX_MAX 22         // SX1262 limit (MeshCore range -9..+22)

static inline hx_radio_cfg_t hx_radio_from_preset(int i, int8_t tx, uint8_t path_hash) {
    hx_radio_cfg_t c; memset(&c, 0, sizeof c);
    if (i < 0 || i >= HX_PRESET_N) i = 0;
    const hx_preset_t *p = &HX_PRESETS[i];
    c.ver = HX_RADIO_VER; c.preset = (uint8_t)i; c.freq = p->freq; c.bw = p->bw; c.sf = p->sf; c.cr = p->cr;
    c.tx = tx; c.path_hash = path_hash; c.band = p->band;
    return c;
}
static inline hx_radio_cfg_t hx_radio_default(void) { return hx_radio_from_preset(0, HX_TX_MAX, 2); }

static inline bool hx_bw_ok(float bw) {
    for (int i = 0; i < HX_BW_N; i++) if (fabsf(bw - HX_BWS[i]) < 0.01f) return true;
    return false;
}
// true if usable. On false, err holds one plain sentence for the user.
static inline bool hx_radio_check(const hx_radio_cfg_t *c, char *err, size_t n) {
    if (err && n) err[0] = 0;
#define HX_FAIL(...) do { if (err && n) snprintf(err, n, __VA_ARGS__); return false; } while (0)
    if (!c || c->ver != HX_RADIO_VER) HX_FAIL("Unknown settings version");
    if (c->preset != HX_PRESET_CUSTOM && c->preset >= HX_PRESET_N) HX_FAIL("Unknown preset");
    if (c->band >= HX_BAND_N) HX_FAIL("Unknown band");
    if (!(c->freq == c->freq) || !(c->bw == c->bw)) HX_FAIL("Frequency or bandwidth is not a number");   // NaN
    if (!hx_bw_ok(c->bw)) HX_FAIL("Bandwidth must be 62.5, 125, 250 or 500 kHz");
    if (c->sf < 7 || c->sf > 12) HX_FAIL("Spreading factor must be 7 to 12");
    if (c->cr < 5 || c->cr > 8) HX_FAIL("Coding rate must be 5 to 8 (4/5 to 4/8)");
    if (c->tx < HX_TX_MIN || c->tx > HX_TX_MAX) HX_FAIL("TX power must be %d to %d dBm", HX_TX_MIN, HX_TX_MAX);
    if (c->path_hash < 1 || c->path_hash > 3) HX_FAIL("Path hash size must be 1, 2 or 3 bytes");
    const hx_band_t *b = &HX_BANDS[c->band];
    float half = c->bw / 2000.0f;                                 // kHz -> MHz, half the channel
    if (c->freq - half < b->lo - 0.0005f || c->freq + half > b->hi + 0.0005f)
        HX_FAIL("%.3f MHz at %.1f kHz is outside the %s band", (double)c->freq, (double)c->bw, b->name);
#undef HX_FAIL
    return true;
}
// Same settings over the air (what decides who you hear): frequency, bandwidth, SF.
static inline bool hx_radio_same_air(const hx_radio_cfg_t *a, const hx_radio_cfg_t *b) {
    return fabsf(a->freq - b->freq) < 0.0005f && fabsf(a->bw - b->bw) < 0.01f && a->sf == b->sf;
}
// Which preset (if any) these air settings match. CR is not compared (see above).
static inline int hx_radio_match(float freq, float bw, uint8_t sf) {
    for (int i = 0; i < HX_PRESET_N; i++)
        if (fabsf(HX_PRESETS[i].freq - freq) < 0.0005f && fabsf(HX_PRESETS[i].bw - bw) < 0.01f && HX_PRESETS[i].sf == sf) return i;
    return -1;
}
// SNR under which a damaged packet counts as "weak" (far node): about 5.5 dB above the demodulation floor
// (-7.5 dB at SF7, 2.5 dB lower per SF step: SF9 gives -7 dB, the value used before presets).
static inline float hx_weak_snr(uint8_t sf) { return -2.5f * ((float)sf - 4.0f) + 5.5f; }
