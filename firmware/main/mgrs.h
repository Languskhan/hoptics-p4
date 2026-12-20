// UTM and MGRS (WGS84) for the map grid and the tap readout. Pure: host-tested in test/mgrs_test.cpp against the
// reference 'mgrs' package. Transverse Mercator by the Krueger series (Karney 2011, 6th order: well under 1 mm in a
// zone). Norway/Svalbard zone exceptions included. Polar regions (UPS, above 84 N / below 80 S) are not covered.
#pragma once
#include <math.h>
#include <stdio.h>
#include <stdbool.h>

typedef struct { int zone; char band; double e, n; bool north; } utm_t;

#define MG_A 6378137.0
#define MG_F (1.0 / 298.257223563)
#define MG_K0 0.9996

static inline char mg_band(double lat) {
    static const char B[] = "CDEFGHJKLMNPQRSTUVWX";
    if (lat < -80 || lat > 84) return 0;
    int i = (int)floor((lat + 80) / 8); if (i > 19) i = 19;
    return B[i];
}
static inline int mg_zone(double lat, double lon) {
    int z = (int)floor((lon + 180) / 6) + 1; if (z > 60) z = 60; if (z < 1) z = 1;
    if (lat >= 56 && lat < 64 && lon >= 3 && lon < 12) z = 32;                       // Norway
    if (lat >= 72 && lat < 84) {                                                      // Svalbard
        if (lon >= 0 && lon < 9) z = 31; else if (lon >= 9 && lon < 21) z = 33;
        else if (lon >= 21 && lon < 33) z = 35; else if (lon >= 33 && lon < 42) z = 37;
    }
    return z;
}
typedef struct { double n, A, al[7], be[7]; } mg_k_t;
static inline const mg_k_t *mg_k(void) {
    static mg_k_t k; static bool done;
    if (done) return &k;
    double f = MG_F, n = f / (2 - f), n2 = n * n, n3 = n2 * n, n4 = n3 * n, n5 = n4 * n, n6 = n5 * n;
    k.n = n;
    k.A = MG_A / (1 + n) * (1 + n2 / 4 + n4 / 64 + n6 / 256);
    k.al[1] = n / 2 - 2 * n2 / 3 + 5 * n3 / 16 + 41 * n4 / 180 - 127 * n5 / 288 + 7891 * n6 / 37800;
    k.al[2] = 13 * n2 / 48 - 3 * n3 / 5 + 557 * n4 / 1440 + 281 * n5 / 630 - 1983433 * n6 / 1935360;
    k.al[3] = 61 * n3 / 240 - 103 * n4 / 140 + 15061 * n5 / 26880 + 167603 * n6 / 181440;
    k.al[4] = 49561 * n4 / 161280 - 179 * n5 / 168 + 6601661 * n6 / 7257600;
    k.al[5] = 34729 * n5 / 80640 - 3418889 * n6 / 1995840;
    k.al[6] = 212378941 * n6 / 319334400;
    k.be[1] = n / 2 - 2 * n2 / 3 + 37 * n3 / 96 - n4 / 360 - 81 * n5 / 512 + 96199 * n6 / 604800;
    k.be[2] = n2 / 48 + n3 / 15 - 437 * n4 / 1440 + 46 * n5 / 105 - 1118711 * n6 / 3870720;
    k.be[3] = 17 * n3 / 480 - 37 * n4 / 840 - 209 * n5 / 4480 + 5569 * n6 / 90720;
    k.be[4] = 4397 * n4 / 161280 - 11 * n5 / 504 - 830251 * n6 / 7257600;
    k.be[5] = 4583 * n5 / 161280 - 108847 * n6 / 3991680;
    k.be[6] = 20648693 * n6 / 638668800;
    done = true;
    return &k;
}
// zone 0 = pick the standard zone for the point
static inline bool ll_to_utm(double lat, double lon, int zone, utm_t *o) {
    if (!(lat >= -80 && lat <= 84) || !(lon >= -180 && lon <= 180)) return false;
    const mg_k_t *k = mg_k();
    int z = zone ? zone : mg_zone(lat, lon);
    double lon0 = ((z - 1) * 6 - 180 + 3) * M_PI / 180, ph = lat * M_PI / 180, la = lon * M_PI / 180 - lon0;
    double e = sqrt(MG_F * (2 - MG_F));
    double t = sinh(atanh(sin(ph)) - e * atanh(e * sin(ph)));
    double xi = atan2(t, cos(la)), eta = atanh(sin(la) / sqrt(1 + t * t));
    double X = xi, Y = eta;
    for (int j = 1; j <= 6; j++) { X += k->al[j] * sin(2 * j * xi) * cosh(2 * j * eta); Y += k->al[j] * cos(2 * j * xi) * sinh(2 * j * eta); }
    o->zone = z; o->band = mg_band(lat); o->north = lat >= 0;
    o->e = 500000 + MG_K0 * k->A * Y;
    o->n = MG_K0 * k->A * X + (lat < 0 ? 10000000 : 0);
    return true;
}
static inline bool utm_to_ll(int zone, bool north, double E, double N, double *lat, double *lon) {
    if (zone < 1 || zone > 60) return false;
    const mg_k_t *k = mg_k();
    double xi = (N - (north ? 0 : 10000000)) / (MG_K0 * k->A), eta = (E - 500000) / (MG_K0 * k->A);
    double X = xi, Y = eta;
    for (int j = 1; j <= 6; j++) { X -= k->be[j] * sin(2 * j * xi) * cosh(2 * j * eta); Y -= k->be[j] * cos(2 * j * xi) * sinh(2 * j * eta); }
    double sx = sinh(Y), taup = sin(X) / sqrt(sx * sx + cos(X) * cos(X));            // tan of the conformal latitude
    double e = sqrt(MG_F * (2 - MG_F)), tau = taup;
    for (int i = 0; i < 6; i++) {                                                    // Newton: conformal -> geodetic
        double s = sinh(e * atanh(e * tau / sqrt(1 + tau * tau)));
        double tp = tau * sqrt(1 + s * s) - s * sqrt(1 + tau * tau);
        double d = (taup - tp) / sqrt(1 + tp * tp) * (1 + (1 - e * e) * tau * tau) / ((1 - e * e) * sqrt(1 + tau * tau));
        tau += d;
        if (fabs(d) < 1e-12) break;
    }
    double lon0 = ((zone - 1) * 6 - 180 + 3);
    *lat = atan(tau) * 180 / M_PI;
    *lon = lon0 + atan2(sx, cos(X)) * 180 / M_PI;
    return isfinite(*lat) && isfinite(*lon);
}
// 100 km square letters for a UTM position
static inline void mg_sq(const utm_t *u, char *c, char *r) {
    static const char *COL[3] = { "ABCDEFGH", "JKLMNPQR", "STUVWXYZ" };
    static const char ROW[] = "ABCDEFGHJKLMNPQRSTUV";
    int set = (u->zone - 1) % 3, ci = (int)floor(u->e / 100000) - 1;
    if (ci < 0) ci = 0;
    if (ci > 7) ci = 7;
    *c = COL[set][ci];
    int ri = ((int)floor(u->n / 100000)) % 20; if (ri < 0) ri += 20;
    if (u->zone % 2 == 0) ri = (ri + 5) % 20;                                       // even zones start at F
    *r = ROW[ri];
}
// "10S FH 12345 67890" (digits: 1..5 per axis). false outside 80 S..84 N.
static inline bool ll_to_mgrs(double lat, double lon, int digits, char *out, size_t n) {
    utm_t u; if (!ll_to_utm(lat, lon, 0, &u) || !u.band) return false;
    if (digits < 1) digits = 1;
    if (digits > 5) digits = 5;
    char c, r; mg_sq(&u, &c, &r);
    long div = 1; for (int i = 0; i < 5 - digits; i++) div *= 10;
    long e = ((long)floor(u.e) % 100000) / div, nn = ((long)floor(u.n) % 100000) / div;
    snprintf(out, n, "%02d%c %c%c %0*ld %0*ld", u.zone, u.band, c, r, digits, e, digits, nn);
    return true;
}
