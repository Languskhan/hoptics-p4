// Settings backup format and encryption (main/bk_fmt.h, main/bk_crypt.h)
#include <stdio.h>
#include <stdlib.h>
#include "../main/bk_fmt.h"
#include "../main/bk_crypt.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static uint8_t plain[4096], plain2[4096], file[4096 + BK_HDR + BK_TAG];
int main(int argc, char **argv) {
    // PBKDF2 against Python's hashlib (argv[1] = hex of pbkdf2_hmac('sha256', b'correct horse', salt 0..15, 1000, 32))
    uint8_t salt[16]; for (int i = 0; i < 16; i++) salt[i] = (uint8_t)i;
    uint8_t key[32]; CHECK(bk_kdf("correct horse", salt, 1000, key));
    char hex[65]; for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", key[i]);
    CHECK(argc > 1 && !strcmp(hex, argv[1]));

    bk_w_t w; bk_begin(&w, plain, sizeof plain, 1797000000u, "0.4.28-alpha");
    uint8_t u8 = 3; uint32_t u32 = 0xA1B2C3D4; uint8_t blob[300]; for (int i = 0; i < 300; i++) blob[i] = (uint8_t)i;
    CHECK(bk_entry(&w, "hx", "name", BK_STR, "Bluffs P4", 10));
    CHECK(bk_entry(&w, "hxui", "theme", BK_U8, &u8, 1));
    CHECK(bk_entry(&w, "hxnode", "radio", BK_U32, &u32, 4));
    CHECK(bk_entry(&w, "hx", "contacts", BK_BLOB, blob, 300));
    CHECK(!bk_entry(&w, "hx", "a_key_that_is_too_long", BK_U8, &u8, 1));
    CHECK(!bk_entry(&w, "hx", "", BK_U8, &u8, 1));
    CHECK(bk_end(&w));
    bk_info_t info; CHECK(bk_check(plain, w.n, &info) && info.count == 4 && info.created == 1797000000u && !strcmp(info.fw, "0.4.28-alpha"));
    size_t off = 44; bk_ent_t e; int k = 0;
    while (off < w.n && bk_next(plain, w.n, &off, &e)) k++;
    CHECK(k == 4 && e.type == BK_BLOB && e.len == 300 && !memcmp(e.val, blob, 300) && !strcmp(e.ns, "hx") && !strcmp(e.key, "contacts"));

    // a namespace off the allow list, a GPS position, a bad string are all refused
    bk_w_t x; bk_begin(&x, plain2, sizeof plain2, 1, "t"); bk_entry(&x, "nvs.net80211", "sta.pswd", BK_STR, "x", 2); bk_end(&x);
    CHECK(!bk_check(plain2, x.n, &info));
    bk_begin(&x, plain2, sizeof plain2, 1, "t"); int32_t pos[2] = {386, -1212}; bk_entry(&x, "hxarea", "pos", BK_BLOB, pos, 8); bk_end(&x);
    CHECK(!bk_check(plain2, x.n, &info));
    bk_begin(&x, plain2, sizeof plain2, 1, "t"); bk_entry(&x, "hx", "name", BK_STR, "ab\0c", 5); bk_end(&x);
    CHECK(!bk_check(plain2, x.n, &info));
    bk_begin(&x, plain2, sizeof plain2, 1, "t"); bk_entry(&x, "hx", "n", BK_U16, &u32, 4); bk_end(&x);
    CHECK(!bk_check(plain2, x.n, &info));
    memcpy(plain2, plain, w.n); plain2[w.n] = 0; CHECK(!bk_check(plain2, w.n + 1, &info));   // trailing junk

    // seal and open
    bk_hdr_t h = {}; h.iters = BK_ITERS_MIN; h.plain_len = (uint32_t)w.n; memcpy(h.salt, salt, 16); for (int i = 0; i < 12; i++) h.nonce[i] = (uint8_t)(90 + i);
    bk_hdr_pack(&h, file);
    uint8_t k1[32]; CHECK(bk_kdf("my long passphrase", h.salt, h.iters, k1));
    CHECK(bk_seal(k1, h.nonce, file, BK_HDR, plain, w.n, file + BK_HDR, file + BK_HDR + w.n));
    size_t fl = BK_HDR + w.n + BK_TAG;
    bk_hdr_t g; CHECK(bk_hdr_parse(file, fl, &g) && g.plain_len == w.n && g.iters == h.iters);
    CHECK(!bk_hdr_parse(file, fl - 1, &g) && !bk_hdr_parse(file, fl + 1, &g));
    CHECK(bk_open(k1, g.nonce, file, BK_HDR, file + BK_HDR, g.plain_len, file + BK_HDR + g.plain_len, plain2) && !memcmp(plain2, plain, w.n));
    uint8_t k2[32]; CHECK(bk_kdf("my long passphrasE", h.salt, h.iters, k2));
    CHECK(!bk_open(k2, g.nonce, file, BK_HDR, file + BK_HDR, g.plain_len, file + BK_HDR + g.plain_len, plain2));
    for (size_t i = 0; i < fl; i++) {                                                         // any changed byte fails
        file[i] ^= 0x01; bk_hdr_t t;
        bool parsed = bk_hdr_parse(file, fl, &t);
        if (parsed) CHECK(!bk_open(k1, t.nonce, file, BK_HDR, file + BK_HDR, t.plain_len, file + BK_HDR + t.plain_len, plain2));
        file[i] ^= 0x01;
    }
    // hostile plain parts never read out of bounds (ASan) and rarely pass
    srand(3);
    for (int r = 0; r < 100000; r++) {
        memcpy(plain2, plain, w.n); size_t n = w.n;
        for (int m = 0; m < 1 + rand() % 4; m++) plain2[rand() % n] = (uint8_t)rand();
        if (rand() % 4 == 0) n = (size_t)(rand() % (int)n);
        bk_check(plain2, n, &info);
    }
    printf(fails ? "backup: %d FAILED\n" : "backup: all passed\n", fails);
    return fails != 0;
}
