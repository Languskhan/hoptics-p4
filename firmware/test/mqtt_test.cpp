// MQTT observer formatting (main/mqtt_fmt.h): URL/region checks, base64url, token layout, JSON escaping and bounds.
#include <stdio.h>
#include <string.h>
#include <string>
#include "../main/mqtt_fmt.h"
#include "../main/ota_keep.h"     // the update keep rule is tested here too (same owner)
static int s_fail;
#define CHECK(c, ...) do { if (!(c)) { s_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static void fake_sign(const uint8_t *, size_t, uint8_t sig[64]) { for (int i = 0; i < 64; i++) sig[i] = (uint8_t)i; }
int main() {
    using namespace mqttfmt;
    char h[96];
    CHECK(url_ok("mqtts://mqtt.sacmesh.org:8883", h, sizeof h) && !strcmp(h, "mqtt.sacmesh.org"), "mqtts %s", h);
    CHECK(url_ok("wss://mqtt-us-v1.letsmesh.net:443/mqtt", h, sizeof h) && !strcmp(h, "mqtt-us-v1.letsmesh.net"), "wss");
    const char *bad[] = {"mqtt://plain.example.com:1883", "ws://plain.example.com/mqtt", "mqtts://user:pw@host.com", "mqtts://ho st.com",
                         "mqtts://.evil.com", "mqtts://host.com:0", "mqtts://host.com:65536", "mqtts://host.com:1234567", "mqtts://host.com:",
                         "wss://host.com/a?b=1", "wss://host.com/a b", "mqtts://ab", "https://host.com", "", NULL};
    for (int i = 0; bad[i]; i++) CHECK(!url_ok(bad[i], h, sizeof h), "url should fail: %s", bad[i]);
    CHECK(!url_ok(NULL, h, sizeof h), "null url");
    CHECK(!url_ok("mqtts://abcdefghij.com", h, 8), "host longer than the buffer");
    std::string longu = "mqtts://" + std::string(130, 'a') + ".com"; CHECK(!url_ok(longu.c_str(), h, sizeof h), "too long");
    CHECK(iata_ok("SMF") && iata_ok("KSMF") && !iata_ok("sm") && !iata_ok("smf") && !iata_ok("SMFXX") && !iata_ok("S1F") && !iata_ok(NULL), "iata");

    char b[64];
    CHECK(b64url((const uint8_t *)"", 0, b, sizeof b) == 0 && !b[0], "b64 empty");
    CHECK(b64url((const uint8_t *)"f", 1, b, sizeof b) == 2 && !strcmp(b, "Zg"), "b64 1 %s", b);
    CHECK(b64url((const uint8_t *)"fo", 2, b, sizeof b) == 3 && !strcmp(b, "Zm8"), "b64 2 %s", b);
    CHECK(b64url((const uint8_t *)"foo", 3, b, sizeof b) == 4 && !strcmp(b, "Zm9v"), "b64 3 %s", b);
    const uint8_t hi[2] = {0xFB, 0xFF}; CHECK(b64url(hi, 2, b, sizeof b) == 3 && !strcmp(b, "-_8"), "b64url alphabet %s", b);
    CHECK(b64url((const uint8_t *)"foobar", 6, b, 8) == 0 && b64url((const uint8_t *)"foobar", 6, b, 9) == 8, "b64 cap");

    char pub[65]; memset(pub, 'A', 64); pub[64] = 0;
    char tok[640];
    CHECK(make_token(pub, "mqtt-us-v1.letsmesh.net", 1700000000u, 86400, "meshcore/hoptics-p4 0.4.8", fake_sign, tok, sizeof tok), "token");
    const char *d1 = strchr(tok, '.'), *d2 = d1 ? strchr(d1 + 1, '.') : NULL;
    CHECK(d1 && d2 && !strchr(d2 + 1, '.') && strlen(d2 + 1) == 128 && !strncmp(d2 + 1, "00010203", 8), "token layout %s", tok);
    CHECK(!make_token(pub, "a", 1, 1, "c", fake_sign, tok, 100), "token too small for its buffer");

    // packet JSON: hostile name is escaped, bad lengths are refused, a small buffer reports 0 (never cut-off JSON)
    char out[2048]; uint8_t raw[256]; for (int i = 0; i < 256; i++) raw[i] = (uint8_t)i;
    uint8_t hash[8] = {1, 2, 3, 4, 5, 6, 7, 8}, path[64] = {0xAB, 0xCD, 0x12, 0x34};
    size_t n = packet_json(out, sizeof out, "evil\"\\\n<x>", pub, 1797457503, 5, raw, 20, 5, true, 10, false, 6.25f, -98.4f, 0.5f, hash, path, 2, 2);
    CHECK(n && strstr(out, "\"origin\":\"evil\\\"\\\\\\u000a<x>\"") && strstr(out, "\"path\":[\"abcd\",\"1234\"]") && strstr(out, "\"RSSI\":\"-98\""), "packet %s", out);
    CHECK(n == strlen(out) && out[n - 1] == '}', "packet ends cleanly");
    CHECK(packet_json(out, sizeof out, "x", pub, 0, 0, raw, 257, 0, false, 0, false, 0, 0, 0, hash, path, 0, 1) == 0, "raw_len > 256");
    CHECK(packet_json(out, sizeof out, "x", pub, 0, 0, raw, -1, 0, false, 0, false, 0, 0, 0, hash, path, 0, 1) == 0, "raw_len < 0");
    CHECK(packet_json(out, sizeof out, "x", pub, 0, 0, raw, 256, 0, false, 0, false, 0, 0, 0, hash, path, 0, 1) > 0, "raw_len 256 fits 2 KB");
    CHECK(packet_json(out, 200, "x", pub, 0, 0, raw, 256, 0, false, 0, false, 0, 0, 0, hash, path, 0, 1) == 0, "overflow -> 0");
    n = packet_json(out, sizeof out, "x", pub, 0, 0, raw, 4, 0, true, 0, false, NAN, INFINITY, NAN, hash, path, 40, 2);
    CHECK(n && !strstr(out, "SNR") && !strstr(out, "RSSI") && !strstr(out, "path"), "NaN dropped, path over 64 bytes dropped %s", out);
    n = packet_json(out, sizeof out, "x", pub, 0, 0, raw, 4, 0, true, 0, true, 5, -90, 1, hash, path, 1, 4);
    CHECK(n && !strstr(out, "SNR") && !strstr(out, "path") && strstr(out, "\"direction\":\"tx\""), "tx: no signal, bad hash size: no path");
    n = status_json(out, sizeof out, "online", "a\"b", pub, 0, "m", "fw", "909.875000,62.5,9,5", "c", 10, 1, 2, -110);
    CHECK(n && strstr(out, "\"origin\":\"a\\\"b\"") && strstr(out, "\"uptime_secs\":10"), "status %s", out);
    CHECK(status_json(out, 40, "online", "a", pub, 0, "m", "fw", "r", "c", 10, 1, 2, -110) == 0, "status overflow -> 0");
    // update keep rule: (t, radio, screen, wifi set up, chip answers, joined, serving)
    CHECK(ota_keep_verdict(19, true, true, false, false, false, false) == OTAK_WAIT, "wait until 20 s");
    CHECK(ota_keep_verdict(20, true, true, false, false, false, false) == OTAK_KEEP, "no Wi-Fi set up: keep at 20 s");
    CHECK(ota_keep_verdict(20, false, true, true, true, true, true) == OTAK_BAD_RADIO, "no radio");
    CHECK(ota_keep_verdict(20, true, false, true, true, true, true) == OTAK_BAD_SCREEN, "no screen");
    CHECK(ota_keep_verdict(20, true, true, true, true, true, true) == OTAK_KEEP, "all back at 20 s");
    CHECK(ota_keep_verdict(60, true, true, true, true, true, false) == OTAK_WAIT, "joined, dashboard starting");
    CHECK(ota_keep_verdict(119, true, true, true, false, false, false) == OTAK_WAIT, "chip silent: start retried until 120 s");
    CHECK(ota_keep_verdict(120, true, true, true, false, false, false) == OTAK_BAD_CHIP, "chip silent at 120 s: roll back");
    CHECK(ota_keep_verdict(95, true, true, true, true, false, false) == OTAK_KEEP_NET, "chip came up late, network slow: keep");
    CHECK(ota_keep_verdict(90, true, true, true, true, false, false) == OTAK_KEEP_NET, "router down / slow DHCP: keep");
    CHECK(ota_keep_verdict(100, true, true, true, true, true, false) == OTAK_WAIT, "address came late: dashboard gets until 120 s");
    CHECK(ota_keep_verdict(120, true, true, true, true, true, false) == OTAK_BAD_WEB, "no dashboard by 120 s");
    CHECK(ota_keep_verdict(110, true, true, true, true, true, true) == OTAK_KEEP, "late but healthy");
    for (int t = 1; t < 200; t++) {                 // never waits forever, never rolls back a network-only problem
        int v = ota_keep_verdict(t, true, true, true, true, false, false);
        CHECK(t < 90 ? v == OTAK_WAIT : v == OTAK_KEEP_NET, "slow network at %d s -> %d", t, v);
        CHECK(ota_keep_verdict(t, true, true, true, true, true, false) != OTAK_WAIT || t < OTAK_WEB_S, "ends by 120 s");
    }
    printf(s_fail ? "mqtt_fmt: %d FAILED\n" : "mqtt_fmt: all passed\n", s_fail);
    return s_fail ? 1 : 0;
}
