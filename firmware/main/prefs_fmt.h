// Pure helpers for the look-and-units settings (host-tested): clock text in 12 or 24 hours and tile-map scale.
#pragma once
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <math.h>
#include <time.h>

// strftime with one twist: with h12, "%H:%M:%S" is written as "1:05:09p" and "%H:%M" as "1:05pm" (short on purpose:
// these sit in narrow columns). Everything else in fmt goes to strftime. Empty when it doesn't fit.
static inline void hx_time_fmt(char *o, size_t n, const char *fmt, const struct tm *tm, bool h12) {
    if (!n) return;
    o[0] = 0;
    char f[64]; size_t k = 0;
    for (const char *p = fmt; *p && k + 12 < sizeof f; ) {
        bool s = !strncmp(p, "%H:%M:%S", 8), m = !s && !strncmp(p, "%H:%M", 5);
        if (h12 && (s || m)) {
            int h = tm->tm_hour % 12; if (!h) h = 12;
            bool pm = tm->tm_hour >= 12;
            unsigned mi = (unsigned)tm->tm_min % 60, se = (unsigned)tm->tm_sec % 61;
            k += (size_t)(s ? snprintf(f + k, sizeof f - k, "%d:%02u:%02u%s", h, mi, se, pm ? "p" : "a")
                            : snprintf(f + k, sizeof f - k, "%d:%02u%s", h, mi, pm ? "pm" : "am"));
            p += s ? 8 : 5;
        } else f[k++] = *p++;
    }
    f[k] = 0;
    if (f[0] && !strftime(o, n, f, tm)) o[0] = 0;
}

// ---- Web Mercator, as fractions of the world (0..1), so any zoom is one multiplication ----
static inline double hx_mx(double lon) { return (lon + 180.0) / 360.0; }
static inline double hx_my(double lat) {
    if (lat > 85.0511) lat = 85.0511;
    if (lat < -85.0511) lat = -85.0511;
    double r = lat * M_PI / 180.0;
    return (1.0 - log(tan(r) + 1.0 / cos(r)) / M_PI) / 2.0;
}
// Miles one pixel covers at this latitude when the whole world is 'world' pixels wide.
static inline double hx_mi_px(double lat, double world) {
    if (lat > 85) lat = 85;
    if (lat < -85) lat = -85;
    return world > 0 ? 24901.46 * cos(lat * M_PI / 180.0) / world : 1e9;
}
// The closest whole zoom (zmin..zmax) at which 'mi' miles fit in 'px' pixels at this latitude; -1: not even at zmin.
static inline int hx_zoom_fit(double lat, double mi, double px, int zmin, int zmax) {
    if (!(mi > 0) || !(px > 0)) return -1;
    for (int z = zmax; z >= zmin; z--) if (mi / hx_mi_px(lat, 256.0 * (double)(1u << z)) <= px) return z;
    return -1;
}
