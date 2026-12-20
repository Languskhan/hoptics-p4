// Mesh Time Machine record format: one heard (or sent) packet as 40 bytes, little-endian, self-checking.
// Header-only so the host tests use the same code. Files on SD: /sd/hoptics/tm/YYYYMMDD.bin (UTC day), records
// back to back. A torn last record (power cut mid-write) fails its check byte and is skipped.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#define TM_REC 40
#define TM_MAGIC 0xA7
#define TM_PATH 24

typedef struct {
    uint32_t t;                  // unix time (UTC)
    int8_t rssi, snr4;           // dBm, SNR x4
    uint8_t ptype, route, hops, hash_size, path_len;
    bool tx;
    uint16_t len;
    uint8_t path[TM_PATH];
} tm_rec_t;

static inline uint8_t tm_chk(const uint8_t *b) { uint8_t c = 0x5A; for (int i = 0; i < TM_REC - 1; i++) c = (uint8_t)((c << 1 | c >> 7) ^ b[i]); return c; }

static inline int8_t tm_clamp8(float v) { return v < -128 ? -128 : v > 127 ? 127 : (int8_t)(v < 0 ? v - .5f : v + .5f); }

static inline void tm_pack(const tm_rec_t *r, uint8_t *b) {
    memset(b, 0, TM_REC);
    b[0] = TM_MAGIC;
    b[1] = (uint8_t)r->t; b[2] = (uint8_t)(r->t >> 8); b[3] = (uint8_t)(r->t >> 16); b[4] = (uint8_t)(r->t >> 24);
    b[5] = (uint8_t)r->rssi; b[6] = (uint8_t)r->snr4; b[7] = r->ptype;
    b[8] = (uint8_t)((r->route & 3) | (r->tx ? 0x80 : 0)); b[9] = r->hops; b[10] = r->hash_size;
    uint8_t pl = r->path_len > TM_PATH ? TM_PATH : r->path_len;
    b[11] = pl; b[12] = (uint8_t)r->len; b[13] = (uint8_t)(r->len >> 8);
    memcpy(b + 14, r->path, pl);
    b[TM_REC - 1] = tm_chk(b);   // b[38] spare (0)
}

// false = not a record (bad magic or check byte, or values no real packet has)
static inline bool tm_unpack(const uint8_t *b, tm_rec_t *r) {
    if (b[0] != TM_MAGIC || b[TM_REC - 1] != tm_chk(b)) return false;
    memset(r, 0, sizeof *r);
    r->t = (uint32_t)b[1] | (uint32_t)b[2] << 8 | (uint32_t)b[3] << 16 | (uint32_t)b[4] << 24;
    r->rssi = (int8_t)b[5]; r->snr4 = (int8_t)b[6]; r->ptype = b[7];
    r->route = b[8] & 3; r->tx = b[8] & 0x80; r->hops = b[9]; r->hash_size = b[10]; r->path_len = b[11];
    r->len = (uint16_t)(b[12] | b[13] << 8);
    if (r->path_len > TM_PATH || r->hash_size > 3 || r->hops > 64 || r->len > 256 || (b[8] & 0x7C) || r->t < 1600000000u) return false;
    memcpy(r->path, b + 14, r->path_len);
    return true;
}

// civil date from unix days (Howard Hinnant's algorithm), no time zone or libc state
static inline void tm_ymd(uint32_t t, int *y, int *m, int *d) {
    long z = (long)(t / 86400u) + 719468, era = z / 146097, doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1); *m = (int)(mp < 10 ? mp + 3 : mp - 9); *y = (int)(yoe + era * 400 + (*m <= 2));
}
// "YYYYMMDD.bin" for the UTC day of t (built only from numbers)
static inline void tm_day_file(uint32_t t, char *out, size_t n) {
    int y, m, d; tm_ymd(t, &y, &m, &d);
    snprintf(out, n, "%04u%02u%02u.bin", (unsigned)y % 10000u, (unsigned)m % 100u, (unsigned)d % 100u);
}
// unix day number from a day file name; -1 unless the name is exactly 8 digits + ".bin" with a real date
static inline long tm_day_of_file(const char *s) {
    for (int i = 0; i < 8; i++) if (s[i] < '0' || s[i] > '9') return -1;
    if (strcmp(s + 8, ".bin")) return -1;
    int y = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + (s[3] - '0'), m = (s[4] - '0') * 10 + (s[5] - '0'), d = (s[6] - '0') * 10 + (s[7] - '0');
    if (y < 2020 || y > 2200 || m < 1 || m > 12 || d < 1 || d > 31) return -1;
    y -= m <= 2; long era = y / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097 + doe - 719468;
    int yy, mm, dd; tm_ymd((uint32_t)days * 86400u, &yy, &mm, &dd);      // reject 31 Feb and the like
    return dd == (s[6] - '0') * 10 + (s[7] - '0') && mm == (s[4] - '0') * 10 + (s[5] - '0') ? days : -1;
}
