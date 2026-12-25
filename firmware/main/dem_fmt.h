// Holo Terrain elevation files. Header-only so the host tests and fuzzing run the same checks as the board.
//
// HXD1 (built in, main/terrain/smf_dem.bin): "HXD1", u16 w, h, f32 west, east, north, south, then w*h u16 metres.
// HXD2 (anyone's area, made on the Hoptics website, /sd/files/terrain.hxd on the console):
//   0  "HXD2"
//   4  u16 w, u16 h                 grid size, 8..512 each, at most 66,000 points
//   8  f32 west, east, north, south degrees (WGS84), grid corners
//   24 char name[32]                printable ASCII, NUL-padded, 1..31 characters
//   56 u32 crc32                    IEEE CRC-32 of bytes 0..55 and 64..end (everything but this field and the spare)
//   60 u32 spare                    0
//   64 w*h u16 metres               row 0 = north, west to east; sea and below sea level = 0
// All little-endian. The file is the exact size or it is refused. A file from the card is never trusted: every
// field is range-checked before anything uses it, and the CRC catches a torn copy or a damaged card.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>

#define DEM_HDR1 24
#define DEM_HDR2 64
#define DEM_GRID_MIN 8
#define DEM_GRID_MAX 1024
#define DEM_NAME 32
#define DEM_H_MAX 9000                                   // metres: above Everest is a bad file, not a mountain
#define DEM_CARD_SIDE 512                                // card files: each side at most this,
#define DEM_CARD_PTS 66000                               // and at most this many points (the website makes ~60,000):
                                                         // a bigger grid only makes the 3D view slow and hungry
#define DEM_FILE_MAX (DEM_HDR2 + (size_t)DEM_CARD_PTS * 2)

typedef struct {
    int w, h;
    float west, east, north, south;
    float kx, ky;                                        // size in km (east-west at the middle latitude, north-south)
    uint16_t hmin, hmax;                                 // lowest and highest point, metres
    char name[DEM_NAME];                                 // "" for HXD1
    const uint8_t *grid;                                 // points into the buffer that was checked
    int ver;                                             // 1 or 2
} dem_info_t;

static inline uint32_t dem_crc32(uint32_t c, const uint8_t *p, size_t n) {   // IEEE 802.3, nibble table
    static const uint32_t T[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
                                   0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
    c = ~c;
    for (size_t i = 0; i < n; i++) { c ^= p[i]; c = (c >> 4) ^ T[c & 15]; c = (c >> 4) ^ T[c & 15]; }
    return ~c;
}
static inline uint32_t dem_rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline float dem_rdf(const uint8_t *p) { uint32_t u = dem_rd32(p); float f; memcpy(&f, &u, 4); return f; }
static inline uint32_t dem_file_crc(const uint8_t *b, size_t n) {   // n >= DEM_HDR2
    return dem_crc32(dem_crc32(0, b, 56), b + DEM_HDR2, n - DEM_HDR2);
}

// Checks a whole file held in memory. allow_v1: only for the built-in file. On success fills *o and returns NULL;
// otherwise returns a short reason a person can act on.
static inline const char *dem_check(const uint8_t *b, size_t n, bool allow_v1, dem_info_t *o) {
    if (!b || n < DEM_HDR1) return "too small to be a terrain file";
    int ver = !memcmp(b, "HXD2", 4) ? 2 : !memcmp(b, "HXD1", 4) ? 1 : 0;
    if (!ver || (ver == 1 && !allow_v1)) return "not a Hoptics terrain file (.hxd)";
    size_t hdr = ver == 2 ? DEM_HDR2 : DEM_HDR1;
    if (n < hdr) return "file is cut short";
    int w = b[4] | b[5] << 8, h = b[6] | b[7] << 8;
    if (w < DEM_GRID_MIN || h < DEM_GRID_MIN || w > DEM_GRID_MAX || h > DEM_GRID_MAX) return "grid size out of range";
    if (ver == 2 && (w > DEM_CARD_SIDE || h > DEM_CARD_SIDE || (long)w * h > DEM_CARD_PTS)) return "grid too big (make it again on the website)";
    if (n != hdr + (size_t)w * h * 2) return "file size doesn't match its grid (cut short or padded)";
    float W = dem_rdf(b + 8), E = dem_rdf(b + 12), N = dem_rdf(b + 16), S = dem_rdf(b + 20);
    if (!isfinite(W) || !isfinite(E) || !isfinite(N) || !isfinite(S)) return "bad corner coordinates";
    if (W < -180.f || E > 180.f || S < -85.f || N > 85.f || !(E > W) || !(N > S)) return "corner coordinates out of range";
    if (E - W > 8.f || N - S > 6.f || E - W < .02f || N - S < .02f) return "area too large or too small";
    float kx = (E - W) * 111.32f * cosf((N + S) * .5f * 3.14159265f / 180.f), ky = (N - S) * 110.57f;
    if (!(kx >= 2.f && kx <= 700.f && ky >= 2.f && ky <= 700.f)) return "area too large or too small";
    memset(o, 0, sizeof *o);
    if (ver == 2) {
        const char *nm = (const char *)b + 24; size_t k = 0;
        while (k < DEM_NAME && nm[k]) { if ((unsigned char)nm[k] < 0x20 || (unsigned char)nm[k] > 0x7E) return "bad area name"; k++; }
        if (k < 1 || k > DEM_NAME - 1) return "bad area name";
        for (size_t i = k; i < DEM_NAME; i++) if (nm[i]) return "bad area name";       // padding must be zeros
        if (dem_rd32(b + 60)) return "made by a newer version: update the console";
        if (dem_file_crc(b, n) != dem_rd32(b + 56)) return "damaged (checksum doesn't match): download it again";
        memcpy(o->name, nm, k); o->name[k] = 0;
    }
    const uint8_t *g = b + hdr; unsigned lo = 0xFFFF, hi = 0;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        unsigned v = g[2 * i] | g[2 * i + 1] << 8;
        if (v > DEM_H_MAX) return "heights out of range";
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    o->w = w; o->h = h; o->west = W; o->east = E; o->north = N; o->south = S; o->kx = kx; o->ky = ky;
    o->hmin = (uint16_t)lo; o->hmax = (uint16_t)hi; o->grid = g; o->ver = ver;
    return NULL;
}
