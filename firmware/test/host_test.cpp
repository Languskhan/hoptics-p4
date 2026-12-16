// Host tests (ASan/UBSan): byte-exact checks of what the P4 build must share with other MeshCore nodes.
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>
#include "SHA256.h"
#include "../main/node.h"   // [C] heard-history helpers (pure inline functions)
#include "../main/reach_calc.h"   // [B]
#include "../main/power_calc.h"   // [D] screen sleep / night dim rules
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

// copied verbatim from main/node.cpp
static void b64(const uint8_t *in, size_t n, char *out, size_t cap) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n && o + 5 <= cap; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = T[v >> 18 & 63]; out[o++] = T[v >> 12 & 63];
        out[o++] = i + 1 < n ? T[v >> 6 & 63] : '='; out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = 0;
}
// copied from components/compat/include/Arduino.h
static char *ltoa_(long v, char *buf, int base) {
    if (base < 2 || base > 36) { buf[0] = 0; return buf; }
    char tmp[34]; int i = 0; bool neg = v < 0 && base == 10;
    unsigned long u = neg ? 0UL - (unsigned long)v : (unsigned long)v;
    do { int d = (int)(u % (unsigned)base); tmp[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); u /= (unsigned)base; } while (u && i < 33);
    int o = 0; if (neg) buf[o++] = '-';
    while (i) buf[o++] = tmp[--i];
    buf[o] = 0; return buf;
}
// ==== [A] rolling airtime: copied from main/node.cpp (s_st reduced to the fields it writes) ====
static struct { uint32_t airtime_1h_ms, window_s, chan_busy_ms, chan_window_ms; } s_st;
// 60-slot rolling sums of a growing counter (MeshCore's airtime totals are unsigned long, so deltas use unsigned
// arithmetic and a 32-bit wrap still gives the right difference). Mesh task only; results go into s_st under the lock.
typedef struct { uint32_t slot[60], sum, last, cur; } roll60_t;
static uint32_t roll60(roll60_t *r, uint32_t total, uint32_t idx) {
    uint32_t d = total - r->last;
    r->last = total;
    if (idx != r->cur) {                                     // clear the slots of the periods that passed
        uint32_t gap = idx - r->cur; if (gap > 60) gap = 60;
        for (uint32_t k = 1; k <= gap; k++) { uint32_t i = (r->cur + k) % 60; r->sum -= r->slot[i]; r->slot[i] = 0; }
        r->cur = idx;
    }
    r->slot[idx % 60] += d; r->sum += d;
    return r->sum;
}
static roll60_t s_at_roll, s_busy_roll;
// Our TX airtime over the last hour (one-minute slots), and channel busy over the last minute (one-second slots:
// our TX plus the time-on-air of every packet we decoded, the same figure Meshtastic calls channel utilization).
static void airtime_roll(uint32_t tx_ms, uint32_t rx_ms, uint64_t now_ms) {
    uint32_t up_s = (uint32_t)(now_ms / 1000);
    s_st.airtime_1h_ms = roll60(&s_at_roll, tx_ms, up_s / 60);
    s_st.window_s = up_s < 3600 ? up_s : 3540 + up_s % 60;   // 59 full minutes plus the current one
    s_st.chan_busy_ms = roll60(&s_busy_roll, tx_ms + rx_ms, up_s);
    s_st.chan_window_ms = now_ms < 60000 ? (uint32_t)now_ms : 59000 + (uint32_t)(now_ms % 1000);
}
static void at(uint32_t tx, uint32_t up_s) { airtime_roll(tx, 0, (uint64_t)up_s * 1000); }
static void airtime_tests(void) {
    at(0, 0); CHECK(s_st.airtime_1h_ms == 0 && s_st.window_s == 0, "start");
    at(500, 30); CHECK(s_st.airtime_1h_ms == 500 && s_st.window_s == 30, "first minute %u", s_st.airtime_1h_ms);
    at(800, 61 * 60); CHECK(s_st.airtime_1h_ms == 300 && s_st.window_s == 3540, "after an hour %u/%u", s_st.airtime_1h_ms, s_st.window_s);
    for (uint32_t t = 61 * 60; t < 120 * 60; t += 7) at(800, t);
    CHECK(s_st.airtime_1h_ms == 300, "kept within the hour %u", s_st.airtime_1h_ms);
    at(800, 122 * 60); CHECK(s_st.airtime_1h_ms == 0, "aged out %u", s_st.airtime_1h_ms);
    at(0xFFFFFF00u, 122 * 60 + 1); at(0x100u, 122 * 60 + 2);           // counter wraps
    CHECK(s_st.airtime_1h_ms == 0xFFFFFF00u - 800u + 0x200u, "wrap %u", s_st.airtime_1h_ms);
    at(0x100u, 200 * 60 + 59); CHECK(s_st.airtime_1h_ms == 0 && s_st.window_s == 3599, "long gap %u/%u", s_st.airtime_1h_ms, s_st.window_s);
    // channel busy: 60 one-second slots of TX + RX
    memset(&s_busy_roll, 0, sizeof s_busy_roll);
    airtime_roll(0, 0, 500000); airtime_roll(0, 300, 500200); airtime_roll(0, 900, 530000);
    CHECK(s_st.chan_busy_ms == 900 && s_st.chan_window_ms == 59000, "busy %u/%u", s_st.chan_busy_ms, s_st.chan_window_ms);
    airtime_roll(0, 900, 560100); CHECK(s_st.chan_busy_ms == 600, "busy aged %u", s_st.chan_busy_ms);
    airtime_roll(0, 900, 2500); CHECK(s_st.chan_window_ms == 2500, "first minute window %u", s_st.chan_window_ms);
}
// ==== [/A] ====
int main(int argc, char **argv) {
    // 1) base64 of the published Public key must round to MeshCore's PUBLIC_GROUP_PSK
    const uint8_t pub[16] = {0x8b,0x33,0x87,0xe9,0xc5,0xcd,0xea,0x6a,0xc9,0xe5,0xed,0xba,0xa1,0x15,0xcd,0x72};
    char out[64]; b64(pub, 16, out, sizeof out);
    CHECK(!strcmp(out, "izOH6cXN6mrJ5e26oRXNcg=="), "public psk b64 = %s", out);
    // 2) 32-byte key and edge lengths vs python reference (argv[1..])
    uint8_t k32[32]; for (int i = 0; i < 32; i++) k32[i] = (uint8_t)(i * 37 + 11);
    b64(k32, 32, out, sizeof out); CHECK(!strcmp(out, argv[1]), "b64 32 = %s want %s", out, argv[1]);
    b64(k32, 1, out, sizeof out); CHECK(!strcmp(out, argv[2]), "b64 1 = %s", out);
    b64(k32, 2, out, sizeof out); CHECK(!strcmp(out, argv[3]), "b64 2 = %s", out);
    char tiny[6]; b64(k32, 32, tiny, sizeof tiny); CHECK(strlen(tiny) <= 4, "cap respected (%zu)", strlen(tiny));
    // 3) hashtag key: first 16 bytes of SHA-256("#test") through rweather, as the P4 builds it
    uint8_t h[32]; SHA256 sha; sha.update("#test", 5); sha.finalize(h, 32);
    char hx[33]; for (int i = 0; i < 16; i++) snprintf(hx + 2 * i, 3, "%02x", h[i]);
    CHECK(!strcmp(hx, argv[4]), "#test key %s want %s", hx, argv[4]);
    // 4) HMAC-SHA256 path used by MeshCore's encryptThenMAC
    uint8_t key[32]; memset(key, 0x0b, 32); uint8_t mac[32];
    sha.resetHMAC(key, 32); sha.update("Hi There", 8); sha.finalizeHMAC(key, 32, mac, 32);
    char mh[65]; for (int i = 0; i < 32; i++) snprintf(mh + 2 * i, 3, "%02x", mac[i]);
    CHECK(!strcmp(mh, argv[5]), "hmac %s want %s", mh, argv[5]);
    // 5) ltoa
    char lb[40];
    CHECK(!strcmp(ltoa_(0, lb, 10), "0"), "0"); CHECK(!strcmp(ltoa_(-123, lb, 10), "-123"), "-123");
    CHECK(!strcmp(ltoa_(255, lb, 16), "ff"), "ff"); CHECK(!strcmp(ltoa_(-2147483647L - 1, lb, 10), "-2147483648"), "min32 %s", lb);
    CHECK(!strcmp(ltoa_(5, lb, 1), ""), "bad base");
    airtime_tests();   // [A]
    // 6) [C] heard history: 24-bit hourly bitmap re-alignment
    CHECK(hx_heard_shift(1, 100, 100) == 1, "same hour");
    CHECK(hx_heard_shift(1, 100, 103) == 8, "3 h later");
    CHECK(hx_heard_shift(0x800001, 100, 101) == 2, "bit 23 drops off: %x", hx_heard_shift(0x800001, 100, 101));
    CHECK(hx_heard_shift(0xFFFFFF, 100, 124) == 0, "a day later");
    CHECK(hx_heard_shift(0xFFFFFF, 100, 4000000000u) == 0, "far future");
    CHECK(hx_heard_shift(8, 103, 100) == 1, "clock stepped back");
    CHECK(hx_heard_shift(8, 4000000000u, 0) == 0, "clock stepped far back");
    { hx_contact_t c = {}; c.heard_bits = 1; c.heard_hour = 500;
      CHECK(hx_heard_now(&c, false, 500 * 3600) == 0, "no clock, no history");
      CHECK(hx_heard_now(&c, true, 502 * 3600 + 59) == 4, "now"); }
    // ==== [B] 7) LoRa time on air (reference values from the Semtech formula) + SNR words ====
    CHECK(fabs(hx_lora_toa_ms(10, 9, 125, 5, 8) - 144.384) < 0.01, "toa sf9/125 %f", hx_lora_toa_ms(10, 9, 125, 5, 8));
    CHECK(fabs(hx_lora_toa_ms(10, 9, 62.5, 5, 16) - 354.304) < 0.01, "toa sf9/62.5 %f", hx_lora_toa_ms(10, 9, 62.5, 5, 16));
    CHECK(fabs(hx_lora_toa_ms(10, 12, 125, 5, 8) - 991.232) < 0.01, "toa sf12 ldro %f", hx_lora_toa_ms(10, 12, 125, 5, 8));
    CHECK(fabs(hx_lora_toa_ms(51, 7, 125, 5, 8) - 102.656) < 0.01, "toa sf7 51B %f", hx_lora_toa_ms(51, 7, 125, 5, 8));
    CHECK(hx_lora_toa_ms(-1, 9, 62.5, 5, 16) == 0 && hx_lora_toa_ms(10, 13, 62.5, 5, 16) == 0, "toa bad args");
    CHECK(!strcmp(hx_snr_word(8.5, 9), "good") && !strcmp(hx_snr_word(-6, 9), "okay") && !strcmp(hx_snr_word(-9, 9), "weak") &&
          !strcmp(hx_snr_word(-11, 9), "at the edge"), "snr words");
    // ==== [/B] ====
    // ==== [D] 8) screen sleep and night dim ====
    CHECK(pw_state(0, 5, 0, true) == PW_AWAKE && pw_state(299, 5, 0, true) == PW_AWAKE && pw_state(300, 5, 0, true) == PW_DIM, "dim at 5 min");
    CHECK(pw_state(100000, 0, 0, true) == PW_AWAKE, "never dims, never off");
    CHECK(pw_state(600, 5, 10, true) == PW_OFF && pw_state(599, 5, 10, true) == PW_DIM, "off at 10 min");
    CHECK(pw_state(600, 5, 10, false) == PW_DIM && pw_state(100000, 0, 60, false) == PW_AWAKE, "no touch panel: never off");
    CHECK(pw_state(600, 30, 10, true) == PW_OFF, "off before dim");
    CHECK(pw_state(UINT32_MAX, 30, 60, true) == PW_OFF, "huge idle");
    CHECK(pw_night(23, 22, 6) && pw_night(0, 22, 6) && pw_night(5, 22, 6) && !pw_night(6, 22, 6) && !pw_night(21, 22, 6), "wrap past midnight");
    CHECK(pw_night(10, 10, 13) && pw_night(12, 10, 13) && !pw_night(13, 10, 13) && !pw_night(9, 10, 13), "same day");
    CHECK(!pw_night(-1, 22, 6) && !pw_night(24, 22, 6) && !pw_night(3, 5, 5) && !pw_night(3, -1, 6) && !pw_night(3, 22, 24), "unknown hour / bad range");
    CHECK(pw_level(PW_AWAKE, 80, 10, false) == 80 && pw_level(PW_DIM, 80, 10, false) == 10 && pw_level(PW_OFF, 80, 10, true) == 0, "levels");
    CHECK(pw_level(PW_AWAKE, 80, 10, true) == 10, "night caps awake level");
    CHECK(pw_level(PW_DIM, 8, 30, false) == 8 && pw_level(PW_AWAKE, 0, 0, false) == 5 && pw_level(PW_DIM, 200, 0, false) == 5, "dim never brighter / clamps");
    CHECK(pw_level(PW_AWAKE, 200, 10, false) == 100, "clamp 100");
    { int dark = 0;
      for (int st = PW_AWAKE; st <= PW_DIM; st++) for (int n = 0; n <= 255; n++) for (int d = 0; d <= 255; d++) for (int ng = 0; ng < 2; ng++)
          if (pw_level(st, (uint8_t)n, (uint8_t)d, ng) == 0) dark++;
      CHECK(dark == 0, "only OFF may be dark (%d cases)", dark); }
    CHECK(pw_allowed(PW_DIM_MIN, PW_N(PW_DIM_MIN), 5) && !pw_allowed(PW_DIM_MIN, PW_N(PW_DIM_MIN), 3) && !pw_allowed(PW_OFF_MIN, PW_N(PW_OFF_MIN), 255), "allowed lists");
    // ==== [/D] ====
    printf("%s (%d failures)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails != 0;
}
