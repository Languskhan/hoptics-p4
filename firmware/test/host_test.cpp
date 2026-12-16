// Host tests (ASan/UBSan): byte-exact checks of what the P4 build must share with other MeshCore nodes.
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include "SHA256.h"
#include "../main/node.h"   // [C] heard-history helpers (pure inline functions)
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
    printf("%s (%d failures)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails != 0;
}
