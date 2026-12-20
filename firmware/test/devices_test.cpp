// Host tests (ASan/UBSan) for the clock chip and weather sensor maths.
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "../main/devices_calc.h"
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
int main() {
    // PCF8563 round trip over many dates, and against timegm
    uint8_t r[7]; uint32_t t;
    for (uint32_t x = 946684800u; x < 4102444800u - 86400; x += 86400u * 7 + 3671) {
        CHECK(pcf8563_encode(x, r), "encode %u", x);
        CHECK(pcf8563_decode(r, &t) && t == x, "round trip %u -> %u", x, t);
        time_t tt = (time_t)x; struct tm g; gmtime_r(&tt, &g);
        CHECK(bcd2bin(r[6]) == g.tm_year - 100 && bcd2bin(r[5]) == g.tm_mon + 1 && bcd2bin(r[3]) == g.tm_mday && r[4] == g.tm_wday && bcd2bin(r[2]) == g.tm_hour, "fields %u", x);
    }
    CHECK(!pcf8563_encode(946684799u, r) && !pcf8563_encode(4102444800u, r), "outside 2000-2099");
    pcf8563_encode(1765000000u, r); r[0] |= 0x80; CHECK(!pcf8563_decode(r, &t), "VL set = invalid");
    uint8_t bad[7] = { 0x60, 0, 0, 1, 0, 1, 0x26 }; CHECK(!pcf8563_decode(bad, &t), "60 s");
    uint8_t feb[7] = { 0, 0, 0, 0x30, 0, 0x02, 0x26 }; CHECK(!pcf8563_decode(feb, &t), "Feb 30");
    uint8_t nb[7] = { 0x0A, 0, 0, 1, 0, 1, 0x26 }; CHECK(!pcf8563_decode(nb, &t), "not BCD");
    for (int i = 0; i < 200000; i++) { uint8_t z[7]; for (auto &b : z) b = (uint8_t)rand(); pcf8563_decode(z, &t); }
    // BMP280 datasheet example: 25.08 C, 100653 Pa
    uint8_t c26[26] = {}; uint16_t cal[12] = { 27504, 26435, (uint16_t)-1000, 36477, (uint16_t)-10685, 3024, 2855, 140, (uint16_t)-7, 15500, (uint16_t)-14600, 6000 };
    for (int i = 0; i < 12; i++) { c26[2 * i] = (uint8_t)cal[i]; c26[2 * i + 1] = (uint8_t)(cal[i] >> 8); }
    bme_cal_t k; bme_parse_cal(c26, NULL, false, &k);
    int32_t t100, h100; uint32_t pa;
    CHECK(bme_compensate(&k, 519888, 415148, 0, &t100, &pa, &h100), "compensate");
    CHECK(t100 == 2508 && llabs((long long)pa - 100653) <= 1 && h100 == -1, "example: %d %u %d", t100, pa, h100);
    // humidity: a plausible BME280 calibration gives 0..100 %
    uint8_t c7[7] = { 0x6B, 0x01, 0x00, 0x13, 0x28, 0x03, 0x1E }; k.H1 = 75;
    bme_parse_cal(c26, c7, true, &k); k.H1 = 75;
    CHECK(k.H2 == 363 && k.H4 == 312 && k.H5 == 50 && k.H6 == 30, "humidity cal %d %d %d %d", k.H2, k.H4, k.H5, k.H6);
    CHECK(bme_compensate(&k, 519888, 415148, 30000, &t100, &pa, &h100) && h100 >= 0 && h100 <= 10000, "humidity %d", h100);
    CHECK(!bme_compensate(&k, 0x80000, 415148, 0, &t100, &pa, &h100), "skipped temp");
    CHECK(!bme_compensate(&k, -5, 415148, 0, &t100, &pa, &h100), "negative raw");
    // random raw values and calibrations: no undefined behaviour
    for (int i = 0; i < 200000; i++) {
        uint8_t cc[26], c[7]; for (auto &b : cc) b = (uint8_t)rand(); for (auto &b : c) b = (uint8_t)rand();
        bme_parse_cal(cc, c, rand() & 1, &k);
        bme_compensate(&k, rand() & 0xFFFFF, rand() & 0xFFFFF, rand() & 0xFFFF, &t100, &pa, &h100);
    }
    CHECK(dev_lookup(0x51) && dev_lookup(0x51)->kind == DK_CLOCK && !dev_lookup(0x55), "lookup");
    if (fails) { printf("devices_test: %d failure(s)\n", fails); return 1; }
    printf("devices_test: all passed\n"); return 0;
}
