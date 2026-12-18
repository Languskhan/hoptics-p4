// Hoptics Link wire format (main/link_fmt.h). argv[1] = Python's key for code "K7QM2HXA9PRDW4RT", argv[2] = its
#include <string>
// HMAC over "rsp|00112233445566778899aabbccddeeff|{\"x\":1}" with that key (the reference peer computes the same).
#include <stdlib.h>
#include "../main/link_fmt.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
int main(int argc, char **argv) {
    uint8_t r[10] = {0}; char code[20], norm[17];
    link_code_make(r, code); CHECK(!strcmp(code, "0000-0000-0000-0000"));
    memset(r, 0xFF, 10); link_code_make(r, code); CHECK(!strcmp(code, "ZZZZ-ZZZZ-ZZZZ-ZZZZ"));
    srand(5);
    for (int k = 0; k < 2000; k++) {
        for (int i = 0; i < 10; i++) r[i] = (uint8_t)rand();
        link_code_make(r, code); CHECK(strlen(code) == 19 && link_code_norm(code, norm) && strlen(norm) == 16);
        char lower[20]; for (int i = 0; i < 20; i++) lower[i] = (char)(code[i] >= 'A' && code[i] <= 'Z' ? code[i] + 32 : code[i]);
        char n2[17]; CHECK(link_code_norm(lower, n2) && !strcmp(n2, norm));
    }
    CHECK(link_code_norm("k7qm 2hxa-9prd w4rt", norm) && !strcmp(norm, "K7QM2HXA9PRDW4RT"));
    CHECK(link_code_norm("OOOO-IIII-LLLL-0000", norm) && !strcmp(norm, "0000111111110000"));
    CHECK(!link_code_norm("K7QM-2HXA-9PRD-W4R", norm) && !link_code_norm("K7QM-2HXA-9PRD-W4RTX", norm) && !link_code_norm("K7QM-2HXA-9PRD-W4RU", norm));
    uint8_t key[32]; char hex[65]; CHECK(link_key("K7QM2HXA9PRDW4RT", key)); link_hex(key, 32, hex);
    CHECK(argc > 2 && !strcmp(hex, argv[1]));
    uint8_t mac[32]; const char *m = "rsp|00112233445566778899aabbccddeeff|{\"x\":1}";
    CHECK(link_hmac(key, 32, m, strlen(m), mac)); link_hex(mac, 32, hex); CHECK(argc > 2 && !strcmp(hex, argv[2]));
    CHECK(link_mac_eq(hex, mac)); char up[65]; for (int i = 0; i < 65; i++) up[i] = (char)(hex[i] >= 'a' && hex[i] <= 'f' ? hex[i] - 32 : hex[i]);
    CHECK(link_mac_eq(up, mac)); up[5] = up[5] == '0' ? '1' : '0'; CHECK(!link_mac_eq(up, mac));
    CHECK(!link_mac_eq("", mac) && !link_mac_eq(NULL, mac)); hex[63] = 'g'; CHECK(!link_mac_eq(hex, mac));

    link_hello_t h;
    const char *ok = "{\"hxl\":1,\"id\":\"a1b2c3d4e5f6\",\"name\":\"BLUFFS_G3_OH\",\"kind\":\"repeater\",\"fw\":\"Hoptics Scope 0.3\",\"port\":8088}";
    CHECK(link_parse_hello(ok, strlen(ok), &h) && h.port == 8088 && !strcmp(h.name, "BLUFFS_G3_OH") && !strcmp(h.kind, "repeater"));
    const char *bad[] = {"{\"hxl\":2,\"id\":\"a1b2c3d4e5f6\",\"name\":\"x\",\"port\":1}", "{\"hxl\":1,\"id\":\"A1B2C3D4E5F6\",\"name\":\"x\",\"port\":1}",
                         "{\"hxl\":1,\"id\":\"a1b2c3d4e5f6\",\"name\":\"\",\"port\":1}", "{\"hxl\":1,\"id\":\"a1b2c3d4e5f6\",\"name\":\"x\",\"port\":70000}",
                         "{\"hxl\":1,\"id\":\"a1b2c3d4e5f6\",\"name\":\"x\",\"port\":80.5}", "[1]", "{", "", "{\"hxl\":1,\"id\":\"a1b2c3d4e5f\",\"name\":\"x\",\"port\":1}"};
    for (const char *b : bad) CHECK(!link_parse_hello(b, strlen(b), &h));
    const char *ctl = "{\"hxl\":1,\"id\":\"a1b2c3d4e5f6\",\"name\":\"a\\nb\\u0007c\",\"port\":1}";
    CHECK(link_parse_hello(ctl, strlen(ctl), &h) && !strcmp(h.name, "a b c"));

    link_stat_t s;
    const char *st = "{\"name\":\"G3\",\"uptime_s\":3600,\"batt_pct\":87,\"rx\":100,\"tx\":20,\"noise_dbm\":-112,\"neighbors\":9,"
                     "\"freq_mhz\":910.525,\"sf\":7,\"bw_khz\":62.5,\"airtime_pct\":3.2,\"temp_c\":31.5,\"alerts\":[\"Low battery\",5,\"x\",\"y\",\"z\"]}";
    CHECK(link_parse_status(st, strlen(st), &s));
    CHECK(s.has == (LS_UP | LS_BATT | LS_RXTX | LS_NOISE | LS_NB | LS_RADIO | LS_AIR | LS_TEMP) && s.batt_pct == 87 && s.sf == 7 && s.nalerts == 3 && !strcmp(s.alerts[0], "Low battery"));
    const char *odd = "{\"batt_pct\":150,\"rx\":1,\"noise_dbm\":5,\"sf\":7,\"freq_mhz\":\"910\",\"temp_c\":1e999}";
    CHECK(link_parse_status(odd, strlen(odd), &s) && s.has == 0);
    std::string deep(3000, '['); CHECK(!link_parse_status(deep.c_str(), deep.size(), &s));
    std::string deep2 = "{\"a\":\"[[[[[[[[[[\",\"b\":[[1]]}"; CHECK(link_parse_status(deep2.c_str(), deep2.size(), &s));
    std::string big(LINK_BODY_MAX + 1, ' '); CHECK(!link_parse_status(big.c_str(), big.size(), &s));

    char o[8]; link_clean("abc\xC3\xA9xyz", o, 5); CHECK(!strcmp(o, "abc"));       // é would be cut: dropped
    link_clean("ab\xC3\xA9", o, 8); CHECK(!strcmp(o, "ab\xC3\xA9"));
    link_clean("\xE2\x9C\x93\xE2\x9C\x93\xE2\x9C\x93", o, 8); CHECK(!strcmp(o, "\xE2\x9C\x93\xE2\x9C\x93"));
    srand(9);
    for (int k = 0; k < 50000; k++) {                                                   // junk never crashes (ASan)
        std::string j = st; for (int q = 0; q < 1 + rand() % 6; q++) j[rand() % j.size()] = (char)(rand() % 256);
        link_parse_status(j.c_str(), j.size(), &s); link_parse_hello(j.c_str(), j.size(), &h);
    }
    printf(fails ? "link: %d FAILED\n" : "link: all passed\n", fails);
    return fails != 0;
}
