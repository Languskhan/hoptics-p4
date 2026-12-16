// NMEA sentence helpers for the GPS task (hw.cpp): pure functions, host-tested. Every byte from the GPS UART is
// treated as hostile: checksums are strict, numbers are range-checked, nothing is copied past a buffer.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static inline int nmea_hex(char h) { return h >= '0' && h <= '9' ? h - '0' : h >= 'A' && h <= 'F' ? h - 'A' + 10 : h >= 'a' && h <= 'f' ? h - 'a' + 10 : -1; }
// "$...*hh": XOR of everything between $ and * must equal hh
static inline bool nmea_ok(const char *s) {
    const char *star = strchr(s, '*');
    if (!star || star - s < 2 || strlen(star) < 3) return false;
    uint8_t c = 0; for (const char *p = s + 1; p < star; p++) c ^= (uint8_t)*p;
    int hi = nmea_hex(star[1]), lo = nmea_hex(star[2]);                 // exactly two hex digits (strtol would take " 5" or "+5")
    return hi >= 0 && lo >= 0 && (hi << 4 | lo) == c;
}
static inline int nmea_split(char *s, char **f, int max) {
    int n = 0; char *star = strchr(s, '*'); if (star) *star = 0;
    f[n++] = s;
    for (char *p = s; *p && n < max; p++) if (*p == ',') { *p = 0; f[n++] = p + 1; }
    return n;
}
// ddmm.mmmm / dddmm.mmmm -> degrees; NAN unless it is a plain number inside the range (lat 90, lon 180)
static inline double nmea_deg(const char *v, const char *h, double max) {
    if (!v || strlen(v) < 4 || !h || (*h != 'N' && *h != 'S' && *h != 'E' && *h != 'W')) return NAN;
    for (const char *p = v; *p; p++) if ((*p < '0' || *p > '9') && *p != '.') return NAN;   // no sign, exponent, "nan"
    double raw = atof(v);
    if (!(raw >= 0 && raw < 18100)) return NAN;
    int deg = (int)(raw / 100); double mins = raw - deg * 100;
    double d = deg + mins / 60.0;
    if (mins >= 60 || d > max) return NAN;
    return (*h == 'S' || *h == 'W') ? -d : d;
}
static inline int nmea_dig2(const char *p) { return (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') ? (p[0] - '0') * 10 + (p[1] - '0') : -1; }
// days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's algorithm)
static inline int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2; const int64_t era = (y >= 0 ? y : y - 399) / 400; const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
