// Holo Terrain files (main/dem_fmt.h): the built-in map, a good HXD2, and every way a card file can be wrong.
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include "../main/dem_fmt.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static void put16(std::vector<uint8_t> &b, size_t o, unsigned v) { b[o] = (uint8_t)v; b[o + 1] = (uint8_t)(v >> 8); }
static void put32(std::vector<uint8_t> &b, size_t o, uint32_t v) { for (int i = 0; i < 4; i++) b[o + i] = (uint8_t)(v >> 8 * i); }
static void putf(std::vector<uint8_t> &b, size_t o, float f) { uint32_t u; memcpy(&u, &f, 4); put32(b, o, u); }
static std::vector<uint8_t> make2(int w, int h, float W, float E, float N, float S, const char *name, unsigned seed = 1) {
    std::vector<uint8_t> b(DEM_HDR2 + (size_t)w * h * 2, 0);
    memcpy(b.data(), "HXD2", 4); put16(b, 4, w); put16(b, 6, h);
    putf(b, 8, W); putf(b, 12, E); putf(b, 16, N); putf(b, 20, S);
    memcpy(b.data() + 24, name, strlen(name));
    for (int i = 0; i < w * h; i++) { seed = seed * 1103515245u + 12345u; put16(b, DEM_HDR2 + 2 * i, (seed >> 8) % 4000); }
    put32(b, 56, dem_file_crc(b.data(), b.size()));
    return b;
}
static void reseal(std::vector<uint8_t> &b) { put32(b, 56, dem_file_crc(b.data(), b.size())); }
static std::vector<uint8_t> load(const char *path) {
    std::vector<uint8_t> v; FILE *f = fopen(path, "rb"); if (!f) return v;
    int c; while ((c = fgetc(f)) != EOF) v.push_back((uint8_t)c); fclose(f); return v;
}
int main() {
    dem_info_t o;
    CHECK(dem_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u);           // the standard check value

    // the built-in SMF map: HXD1, accepted only as built-in
    std::vector<uint8_t> smf = load(FIXDIR "/../../main/terrain/smf_dem.bin");
    CHECK(smf.size() == 24 + 220 * 260 * 2);
    CHECK(dem_check(smf.data(), smf.size(), true, &o) == NULL);
    CHECK(o.ver == 1 && o.w == 220 && o.h == 260 && o.hmax == 2431 && o.name[0] == 0 && o.grid == smf.data() + 24);
    CHECK(o.kx > 130 && o.kx < 145 && o.ky > 180 && o.ky < 185);
    CHECK(dem_check(smf.data(), smf.size(), false, &o) != NULL);                    // never from a card

    // a good card file
    auto g = make2(270, 240, 7.5f, 9.f, 46.8f, 45.6f, "Swiss Alps test");
    CHECK(dem_check(g.data(), g.size(), false, &o) == NULL);
    CHECK(o.ver == 2 && o.w == 270 && o.h == 240 && !strcmp(o.name, "Swiss Alps test") && o.grid == g.data() + DEM_HDR2);
    CHECK(o.hmin < o.hmax && o.hmax <= 4000);

    // every single flipped bit anywhere in a small file is refused
    auto s = make2(16, 12, -122.f, -121.f, 39.f, 38.f, "x");
    for (size_t i = 0; i < s.size(); i++) for (int bit = 0; bit < 8; bit++) {
        auto c = s; c[i] ^= (uint8_t)(1 << bit); dem_info_t q;
        if (dem_check(c.data(), c.size(), false, &q) == NULL) { printf("bit %zu.%d passed\n", i, bit); fails++; }
    }
    // cut short, padded, or one byte off
    for (size_t n = 0; n < s.size(); n++) CHECK(dem_check(s.data(), n, false, &o) != NULL);
    { auto c = s; c.push_back(0); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL); }
    CHECK(dem_check(NULL, 0, false, &o) != NULL);

    // fields that pass the checksum but are still wrong (a hostile file is resealed, so only the range checks stop it)
    struct { int w, h; float W, E, N, S; } bad[] = {
        {7, 20, -1, 1, 1, -1}, {20, 7, -1, 1, 1, -1}, {1025, 8, -1, 1, 1, -1},                         // grid
        {20, 20, 1, -1, 1, -1}, {20, 20, -1, 1, -1, 1}, {20, 20, 0, 0, 1, -1},                         // corners swapped / flat
        {20, 20, -181, -179, 1, -1}, {20, 20, 179, 181, 1, -1}, {20, 20, -1, 1, 86, 84}, {20, 20, -1, 1, -84, -86},   // off the map
        {20, 20, -5, 5, 1, -1}, {20, 20, -1, 1, 4, -3}, {20, 20, 0, .01f, 1, -1}, {20, 20, 0, 1, .01f, 0},   // too big / small
        {20, 20, NAN, 1, 1, -1}, {20, 20, -1, INFINITY, 1, -1}, {20, 20, -1, 1, NAN, -1}, {20, 20, -1, 1, 1, -INFINITY}};
    for (auto &t : bad) {
        if (t.w > DEM_GRID_MAX) {                                                         // header only: no 1025-wide grid needed
            auto c = make2(8, 8, -1, 1, 1, -1, "x"); put16(c, 4, t.w); reseal(c); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);
            continue;
        }
        auto c = make2(t.w, t.h, t.W, t.E, t.N, t.S, "x");
        CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);
    }
    {   // names: empty, 32 characters (no NUL), control or non-ASCII characters, junk after the NUL
        auto c = make2(16, 16, 0, 1, 1, 0, ""); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);
        c = make2(16, 16, 0, 1, 1, 0, "0123456789012345678901234567890123"); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);
        c = make2(16, 16, 0, 1, 1, 0, "0123456789012345678901234567890");    // 31: the longest allowed
        CHECK(dem_check(c.data(), c.size(), false, &o) == NULL && strlen(o.name) == 31);
        c = make2(16, 16, 0, 1, 1, 0, "a\nb"); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);
        c = make2(16, 16, 0, 1, 1, 0, "caf\xC3\xA9"); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);
        c = make2(16, 16, 0, 1, 1, 0, "ok"); c[24 + 5] = 'X'; reseal(c); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);
        c = make2(16, 16, 0, 1, 1, 0, "%s%n%x"); CHECK(dem_check(c.data(), c.size(), false, &o) == NULL);   // just text: shown, never a format
    }
    {   // spare field set (a newer format) and heights above Everest
        auto c = make2(16, 16, 0, 1, 1, 0, "x"); put32(c, 60, 1); reseal(c); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);
        c = make2(16, 16, 0, 1, 1, 0, "x"); put16(c, DEM_HDR2 + 40, 9001); reseal(c); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);
        c = make2(16, 16, 0, 1, 1, 0, "x"); put16(c, DEM_HDR2 + 40, 9000); reseal(c); CHECK(dem_check(c.data(), c.size(), false, &o) == NULL && o.hmax == 9000);
    }
    {   // card grids are capped (the website makes ~246x246): bigger only makes the 3D view slow and hungry
        auto c = make2(512, 128, 0, 2, 2, 0, "big"); CHECK(dem_check(c.data(), c.size(), false, &o) == NULL);
        CHECK(c.size() <= DEM_FILE_MAX);
        c = make2(256, 257, 0, 2, 2, 0, "x"); CHECK(dem_check(c.data(), c.size(), false, &o) == NULL);       // 65,792 points
        c = make2(257, 257, 0, 2, 2, 0, "x"); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);       // 66,049
        c = make2(513, 64, 0, 2, 2, 0, "x"); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);        // too wide
        c = make2(64, 513, 0, 2, 2, 0, "x"); CHECK(dem_check(c.data(), c.size(), false, &o) != NULL);        // too tall
        c = make2(246, 246, 0, 2, 2, 0, "x"); CHECK(dem_check(c.data(), c.size(), false, &o) == NULL);       // what the site makes
    }
    // random junk with the right magic and size never gets through
    srand(11); int ok = 0;
    for (int k = 0; k < 20000; k++) {
        int w = 8 + rand() % 40, h = 8 + rand() % 40; std::vector<uint8_t> c(DEM_HDR2 + (size_t)w * h * 2);
        for (auto &x : c) x = (uint8_t)rand();
        memcpy(c.data(), "HXD2", 4); put16(c, 4, w); put16(c, 6, h);
        if (dem_check(c.data(), c.size(), false, &o) == NULL) ok++;
    }
    CHECK(ok == 0);
    printf(fails ? "dem: %d FAILED\n" : "dem: all passed\n", fails);
    return fails != 0;
}
