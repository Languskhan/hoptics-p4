// I2C add-ons: known addresses, PCF8563 clock and BME280/BMP280 maths. Pure: host-tested in test/devices_test.cpp.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>
#include <stdint.h>

// ---- what an address on the board's I2C bus usually is ----
enum { DK_BUILTIN = 0, DK_CLOCK, DK_WEATHER, DK_OTHER };
typedef struct { uint8_t addr; uint8_t kind; const char *name; } dev_known_t;
static const dev_known_t DEV_KNOWN[] = {
    { 0x14, DK_BUILTIN, "Touch screen (built in)" },
    { 0x5D, DK_BUILTIN, "Touch screen (built in)" },
    { 0x18, DK_BUILTIN, "Audio codec (built in)" },
    { 0x2F, DK_BUILTIN, "Power chip (built in)" },
    { 0x51, DK_CLOCK,   "Real-time clock PCF8563" },
    { 0x68, DK_OTHER,   "Clock DS3231 or motion sensor" },
    { 0x76, DK_WEATHER, "Weather sensor (BME280/BMP280)" },
    { 0x77, DK_WEATHER, "Weather sensor (BME280/BMP280)" },
    { 0x10, DK_OTHER,   "Light sensor (VEML7700)" },
    { 0x38, DK_OTHER,   "Humidity sensor (AHT20)" },
    { 0x44, DK_OTHER,   "Humidity sensor (SHT3x/SHT4x)" },
    { 0x40, DK_OTHER,   "Power monitor (INA219/INA226)" },
    { 0x41, DK_OTHER,   "Power monitor (INA219/INA226)" },
    { 0x03, DK_OTHER,   "Lightning sensor (AS3935)" },
    { 0x62, DK_OTHER,   "CO2 sensor (SCD4x)" },
    { 0x12, DK_OTHER,   "Air quality (PMSA003I)" },
    { 0x0D, DK_OTHER,   "Compass (QMC5883L)" },
    { 0x3C, DK_OTHER,   "Small OLED screen" },
};
#define DEV_KNOWN_N ((int)(sizeof DEV_KNOWN / sizeof DEV_KNOWN[0]))
static inline const dev_known_t *dev_lookup(uint8_t a) {
    for (int i = 0; i < DEV_KNOWN_N; i++) if (DEV_KNOWN[i].addr == a) return &DEV_KNOWN[i];
    return NULL;
}

// ---- PCF8563: registers 0x02..0x08 (seconds .. years), BCD, kept in UTC ----
static inline uint8_t bcd2bin(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 15)); }
static inline uint8_t bin2bcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
static inline bool bcd_ok(uint8_t v) { return (v & 15) <= 9 && (v >> 4) <= 9; }
// days since 1970-01-01 (proleptic Gregorian), no time zone involved
static inline int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
// false: the clock lost power (VL bit) or the registers make no sense
static inline bool pcf8563_decode(const uint8_t r[7], uint32_t *unix_t) {
    if (r[0] & 0x80) return false;                                   // VL: integrity not guaranteed
    uint8_t s = r[0] & 0x7F, mi = r[1] & 0x7F, h = r[2] & 0x3F, d = r[3] & 0x3F, mo = r[5] & 0x1F, y = r[6];
    if (!bcd_ok(s) || !bcd_ok(mi) || !bcd_ok(h) || !bcd_ok(d) || !bcd_ok(mo) || !bcd_ok(y)) return false;
    unsigned S = bcd2bin(s), MI = bcd2bin(mi), H = bcd2bin(h), D = bcd2bin(d), MO = bcd2bin(mo), Y = 2000u + bcd2bin(y);
    if (S > 59 || MI > 59 || H > 23 || D < 1 || D > 31 || MO < 1 || MO > 12) return false;
    static const uint8_t mdays[12] = { 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (D > mdays[MO - 1]) return false;
    int64_t t = days_from_civil((int)Y, MO, D) * 86400 + H * 3600 + MI * 60 + S;
    if (t < 0 || t > 0xFFFFFFFFLL) return false;
    *unix_t = (uint32_t)t;
    return true;
}
static inline bool pcf8563_encode(uint32_t t, uint8_t r[7]) {
    int64_t days = t / 86400; uint32_t sod = t % 86400;
    // civil_from_days
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = (int)(yoe + era * 400); unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9; y += m <= 2;
    if (y < 2000 || y > 2099) return false;
    r[0] = bin2bcd((uint8_t)(sod % 60)); r[1] = bin2bcd((uint8_t)(sod / 60 % 60)); r[2] = bin2bcd((uint8_t)(sod / 3600));
    r[3] = bin2bcd((uint8_t)d); r[4] = (uint8_t)((days + 4) % 7);   // 1970-01-01 was a Thursday (4)
    r[5] = bin2bcd((uint8_t)m); r[6] = bin2bcd((uint8_t)(y - 2000));
    return true;
}

// ---- BME280 / BMP280 (Bosch datasheet integer compensation) ----
typedef struct {
    uint16_t T1; int16_t T2, T3;
    uint16_t P1; int16_t P2, P3, P4, P5, P6, P7, P8, P9;
    uint8_t H1, H3; int16_t H2, H4, H5; int8_t H6;
    bool hum;                                                        // BME280 (0x60); BMP280 (0x58) has no humidity
} bme_cal_t;
// c26 = registers 0x88..0xA1, c7 = 0xE1..0xE7 (ignored without humidity)
static inline void bme_parse_cal(const uint8_t *c26, const uint8_t *c7, bool hum, bme_cal_t *k) {
#define U16(i) (uint16_t)(c26[i] | (c26[(i) + 1] << 8))
#define S16(i) (int16_t)U16(i)
    k->T1 = U16(0); k->T2 = S16(2); k->T3 = S16(4);
    k->P1 = U16(6); k->P2 = S16(8); k->P3 = S16(10); k->P4 = S16(12); k->P5 = S16(14); k->P6 = S16(16);
    k->P7 = S16(18); k->P8 = S16(20); k->P9 = S16(22); k->H1 = c26[25];
#undef U16
#undef S16
    k->hum = hum;
    if (hum && c7) {
        k->H2 = (int16_t)(c7[0] | (c7[1] << 8)); k->H3 = c7[2];
        k->H4 = (int16_t)(((int16_t)(int8_t)c7[3] * 16) | (c7[4] & 0x0F));
        k->H5 = (int16_t)(((int16_t)(int8_t)c7[5] * 16) | (c7[4] >> 4));
        k->H6 = (int8_t)c7[6];
    } else { k->H2 = k->H4 = k->H5 = 0; k->H3 = 0; k->H6 = 0; }
}
// temperature in 0.01 C, pressure in Pa, humidity in 0.01 %RH (-1 without a humidity sensor). false: bad reading.
static inline bool bme_compensate(const bme_cal_t *k, int32_t adc_T, int32_t adc_P, int32_t adc_H, int32_t *t100, uint32_t *pa, int32_t *h100) {
    if (adc_T == 0x80000 || adc_P == 0x80000) return false;          // "skipped" value: no measurement
    if (adc_T < 0 || adc_T > 0xFFFFF || adc_P < 0 || adc_P > 0xFFFFF || adc_H < 0 || adc_H > 0xFFFF) return false;   // 20/16-bit raw values
    int64_t v1 = (((int64_t)(adc_T >> 3) - ((int64_t)k->T1 * 2)) * (int64_t)k->T2) >> 11;
    int64_t d = (int64_t)(adc_T >> 4) - (int64_t)k->T1;
    int64_t v2 = (((d * d) >> 12) * (int64_t)k->T3) >> 14;
    int32_t tf = (int32_t)(v1 + v2);
    *t100 = (tf * 5 + 128) >> 8;
    // Outside -45..+90 C the sensor or its calibration is broken. Inside it every step below stays within 64 bits
    // (the datasheet's maths assumes real calibration values; the guards keep junk from overflowing).
    if (*t100 < -4500 || *t100 > 9000) return false;
    int64_t a = (int64_t)tf - 128000, b = a * a * (int64_t)k->P6;
    b += (a * (int64_t)k->P5) * 131072; b += ((int64_t)k->P4) * 34359738368LL;
    a = ((a * a * (int64_t)k->P3) >> 8) + ((a * (int64_t)k->P2) * 4096);
    int64_t base = (((int64_t)1) << 47) + a;
    if (base <= 0 || (k->P1 && base > INT64_MAX / (int64_t)k->P1)) return false;
    a = base * (int64_t)k->P1 >> 33;
    if (a == 0) return false;
    int64_t p = 1048576 - adc_P;
    int64_t num = p * 2147483648LL - b;
    if (num > INT64_MAX / 3125 || num < -(INT64_MAX / 3125)) return false;
    p = (num * 3125) / a;
    if (p <= 0 || p >= (1LL << 36)) return false;
    a = ((int64_t)k->P9 * (p >> 13) * (p >> 13)) >> 25;
    b = ((int64_t)k->P8 * p) >> 19;
    p = ((p + a + b) >> 8) + ((int64_t)k->P7 * 16);                  // Pa * 256
    if (p <= 0) return false;
    *pa = (uint32_t)(p / 256);
    if (!k->hum || adc_H == 0x8000) { *h100 = -1; return true; }
    int64_t x = (int64_t)tf - 76800;                                 // the datasheet's int32 steps, in 64 bits (no overflow)
    x = ((((((int64_t)adc_H * 16384) - ((int64_t)k->H4 * 1048576) - ((int64_t)k->H5 * x)) + 16384) >> 15) *
         (((((((x * (int64_t)k->H6) >> 10) * (((x * (int64_t)k->H3) >> 11) + 32768)) >> 10) + 2097152) * (int64_t)k->H2 + 8192) >> 14));
    x = x - (((((x >> 15) * (x >> 15)) >> 7) * (int64_t)k->H1) >> 4);
    x = x < 0 ? 0 : x > 419430400 ? 419430400 : x;
    *h100 = (int32_t)(((int64_t)(x >> 12) * 100) >> 10);
    return true;
}
