// Blocked senders (block_fmt.h): matching, adding and merging, the 32-entry limit, and the saved blob against
// damaged and hostile input. Run by test/run.sh with ASan/UBSan.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../main/block_fmt.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main() {
    hx_block_list_t l; memset(&l, 0, sizeof l);
    const uint8_t bob[6] = {1, 2, 3, 4, 5, 6}, eve[6] = {9, 9, 9, 9, 9, 9};

    // nothing to block by
    CHECK(!hx_block_add(&l, "", nullptr)); CHECK(!hx_block_add(&l, nullptr, nullptr)); CHECK(l.n == 0);
    CHECK(!hx_block_dm(&l, bob)); CHECK(!hx_block_chan(&l, "Bob")); CHECK(!hx_block_chan(&l, "")); CHECK(!hx_block_chan(&l, nullptr));

    // a direct chat blocks the key and the name
    CHECK(hx_block_add(&l, "Bob", bob)); CHECK(l.n == 1);
    CHECK(hx_block_dm(&l, bob)); CHECK(!hx_block_dm(&l, eve));
    CHECK(hx_block_chan(&l, "Bob")); CHECK(!hx_block_chan(&l, "bob")); CHECK(!hx_block_chan(&l, "Bobby"));
    // a channel sender by name only; an unsigned post never matches
    CHECK(hx_block_add(&l, "Troll", nullptr)); CHECK(l.n == 2);
    CHECK(hx_block_chan(&l, "Troll")); CHECK(!hx_block_dm(&l, eve));
    // the same person again: merged, not duplicated; a later key fills in
    CHECK(hx_block_add(&l, "Bob", bob)); CHECK(l.n == 2);
    CHECK(hx_block_add(&l, "Troll", eve)); CHECK(l.n == 2); CHECK(hx_block_dm(&l, eve));

    // control characters are dropped; long names are cut, never inside a UTF-8 character
    hx_block_list_t c; memset(&c, 0, sizeof c);
    CHECK(hx_block_add(&c, "A\x01" "B\x7F" "C\n", nullptr)); CHECK(!strcmp(c.e[0].name, "ABC"));
    char longn[64]; memset(longn, 'x', 30); memcpy(longn + 30, "\xC3\xA9\xC3\xA9", 4); longn[34] = 0;   // 30 x, then "éé"
    hx_block_t t; hx_block_name(t.name, longn);
    CHECK(strlen(t.name) == 30);                             // "é" (2 bytes) doesn't fit after 30 x in 31 bytes
    memset(longn, 'y', 29); memcpy(longn + 29, "\xC3\xA9", 3);  // 29 y, then a whole "é": fits exactly
    hx_block_name(t.name, longn); CHECK(strlen(t.name) == 31 && (unsigned char)t.name[30] == 0xA9);
    hx_block_name(t.name, "caf\xC3\xA9"); CHECK(!strcmp(t.name, "caf\xC3\xA9"));   // a whole character at the end stays
    hx_block_name(t.name, "\xF0\x9F\x98"); CHECK(!strcmp(t.name, ""));           // a cut 4-byte character goes

    // unblock
    CHECK(!hx_block_remove(&l, -1)); CHECK(!hx_block_remove(&l, 2));
    CHECK(hx_block_remove(&l, 0)); CHECK(l.n == 1); CHECK(!hx_block_dm(&l, bob)); CHECK(!hx_block_chan(&l, "Bob"));
    CHECK(!strcmp(l.e[0].name, "Troll"));

    // at most 32: the oldest goes
    hx_block_list_t f; memset(&f, 0, sizeof f);
    for (int i = 0; i < 40; i++) { char n[16]; snprintf(n, sizeof n, "n%02d", i); CHECK(hx_block_add(&f, n, nullptr)); }
    CHECK(f.n == HX_BLOCK_MAX); CHECK(!strcmp(f.e[0].name, "n08")); CHECK(!strcmp(f.e[31].name, "n39"));
    CHECK(!hx_block_chan(&f, "n07")); CHECK(hx_block_chan(&f, "n39"));

    // save and load round trip, full list included
    static uint8_t blob[HX_BLOCK_BLOB];
    for (int i = 0; i < f.n; i++) { f.e[i].has_key = i & 1; memset(f.e[i].key, i, 6); }
    memset(f.e[5].name, 'z', HX_BLOCK_NAME - 1); f.e[5].name[HX_BLOCK_NAME - 1] = 0;   // a 31-byte name
    size_t n = hx_block_save(&f, blob); CHECK(n <= sizeof blob);
    hx_block_list_t g; hx_block_load(&g, blob, n);
    CHECK(g.n == f.n); CHECK(!memcmp(g.e, f.e, sizeof f.e[0] * (size_t)f.n));

    // damaged or hostile blobs: never read past the end, never accept a bad entry, keep the good ones before it
    hx_block_list_t h;
    hx_block_load(&h, nullptr, 10); CHECK(h.n == 0);
    hx_block_load(&h, blob, 3); CHECK(h.n == 0);
    uint8_t bad[64]; memcpy(bad, "HXB2", 4); hx_block_load(&h, bad, 4); CHECK(h.n == 0);        // wrong magic
    hx_block_load(&h, blob, HX_BLOCK_BLOB + 1); CHECK(h.n == 0);                                 // too long to be ours
    hx_block_list_t one; memset(&one, 0, sizeof one); hx_block_add(&one, "Bob", bob);
    size_t on = hx_block_save(&one, bad);
    for (size_t cut = 4; cut < on; cut++) { hx_block_load(&h, bad, cut); CHECK(h.n == 0); }       // every truncation
    hx_block_load(&h, bad, on); CHECK(h.n == 1);
    uint8_t b2[64]; memcpy(b2, bad, on);
    b2[4] = 2; hx_block_load(&h, b2, on); CHECK(h.n == 0);                                       // has-key not 0/1
    memcpy(b2, bad, on); b2[11] = 200; hx_block_load(&h, b2, on); CHECK(h.n == 0);               // name length too big
    memcpy(b2, bad, on); b2[12] = 0; hx_block_load(&h, b2, on); CHECK(h.n == 0);                 // NUL inside the name
    memcpy(b2, bad, on); b2[13] = 0x07; hx_block_load(&h, b2, on); CHECK(h.n == 0);              // control byte
    memcpy(b2, bad, on); b2[4] = 0; b2[11] = 0; hx_block_load(&h, b2, 12); CHECK(h.n == 0);      // no key and no name
    uint8_t two[128]; size_t tn = on; memcpy(two, bad, on); two[tn++] = 5;                       // a good entry, then junk
    hx_block_load(&h, two, tn); CHECK(h.n == 1);
    // random bytes after the magic, many times: no crash, no out-of-range entry
    srand(7);
    static uint8_t rnd[HX_BLOCK_BLOB];
    for (int r = 0; r < 20000; r++) {
        size_t len = 4 + (size_t)(rand() % (HX_BLOCK_BLOB - 3));
        memcpy(rnd, "HXB1", 4); for (size_t i = 4; i < len; i++) rnd[i] = (uint8_t)rand();
        hx_block_load(&h, rnd, len);
        CHECK(h.n >= 0 && h.n <= HX_BLOCK_MAX);
        for (int i = 0; i < h.n; i++) CHECK(strlen(h.e[i].name) < HX_BLOCK_NAME && (h.e[i].has_key || h.e[i].name[0]));
    }

    if (fails) { printf("block: %d failure(s)\n", fails); return 1; }
    printf("block: all passed\n");
    return 0;
}
