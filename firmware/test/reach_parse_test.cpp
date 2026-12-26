// Host tests (ASan/UBSan) for the Reach server parsers (reach_parse.h): replies in the shapes Hoptics Scope's
// pretend CoreScope gives, checked against what Scope's own parsers make of them (reach_expected.json), plus
// damaged, truncated and hostile replies.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include "../main/reach_parse.h"
#include "../main/reach_path.h"
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static std::string load(const char *name) {
    std::string p = std::string(FIXDIR) + "/" + name;
    FILE *f = fopen(p.c_str(), "rb");
    if (!f) { printf("FAIL missing fixture %s\n", p.c_str()); fails++; return ""; }
    std::string s; char b[4096]; size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
    fclose(f);
    return s;
}
// Every parser gets an exact-size heap copy (no NUL after it) so ASan catches any read past the length.
struct Buf { char *p; size_t n; Buf(const std::string &s) : n(s.size()) { p = (char *)malloc(n ? n : 1); memcpy(p, s.data(), n); } ~Buf() { free(p); } };
static int packet(const std::string &s, const uint8_t h[8], rx_follow_t *f) { Buf b(s); return rx_parse_packet(b.p, b.n, h, f); }
static bool traces(const std::string &s, rx_follow_t *f) { Buf b(s); return rx_parse_traces(b.p, b.n, f); }
static bool places(const std::string &s, rx_follow_t *f) { Buf b(s); return rx_parse_places(b.p, b.n, f); }
static bool links(const std::string &s, rx_links_t *o) { Buf b(s); return rx_parse_links(b.p, b.n, 3, o); }
static int find(const std::string &s, const char *q, rx_node_t *o) { Buf b(s); return rx_parse_find(b.p, b.n, q, o, RX_FIND_MAX); }
static int adverts(const std::string &s, const char *k, uint8_t o[][8]) { Buf b(s); return rx_parse_adverts(b.p, b.n, k, o, RX_ADV_MAX); }

static bool utf8_valid(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int l = *p < 0x80 ? 1 : (*p >> 5) == 6 ? 2 : (*p >> 4) == 14 ? 3 : (*p >> 3) == 30 ? 4 : 0;
        if (!l) return false;
        for (int i = 1; i < l; i++) if ((p[i] & 0xC0) != 0x80) return false;
        p += l;
    }
    return true;
}
static bool clean(const char *s, size_t cap) {      // fits, valid UTF-8, no controls, no bidi / zero-width
    if (strnlen(s, cap) >= cap || !utf8_valid(s)) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) if (*p < 0x20 || *p == 0x7F) return false;
    if (strstr(s, "\xE2\x80\xAE") || strstr(s, "\xE2\x80\x8B") || strstr(s, "\xE2\x81\xA6") || strstr(s, "\xEF\xBB\xBF")) return false;
    return !strstr(s, "  ") && s[0] != ' ';
}
static std::string code_of(const rx_hop_t &h) { char t[7]; rx_code_hex(h.code, h.hs, t); return t; }
static void follow_check(const rx_follow_t *f) {     // invariants every result must keep, whatever came in
    CHECK(f->nh <= RX_HOPS_MAX && f->nr <= RX_REPORTS_MAX, "counts nh=%u nr=%u", f->nh, f->nr);
    for (int i = 0; i < f->nh && i < RX_HOPS_MAX; i++) {
        const rx_hop_t &h = f->hop[i];
        CHECK(h.hs >= 1 && h.hs <= 3, "hop size %u", h.hs);
        CHECK(!h.sure || h.nc == 1, "sure needs exactly one place");
        for (int c = 0; c < RX_CAND_MAX && c < h.nc; c++) {
            CHECK(clean(h.c[c].name, RX_NAME_MAX) || !h.c[c].name[0], "cand name");
            CHECK(strlen(h.c[c].key) <= 12, "cand key");
            CHECK(!h.c[c].placed || rx_spot_ok(h.c[c].lat, h.c[c].lon), "cand place");
        }
        for (int j = 0; j < i; j++) CHECK(!(f->hop[j].hs == h.hs && !memcmp(f->hop[j].code, h.code, h.hs)), "duplicate hop");
    }
    for (int i = 0; i < f->nr && i < RX_REPORTS_MAX; i++) {
        const rx_report_t &r = f->r[i];
        CHECK(strlen(r.key) == 12 && clean(r.name, RX_NAME_MAX) && r.name[0], "report key/name '%s'", r.name);
        CHECK(r.np <= RX_RPATH_MAX, "report path len");
        for (int j = 0; j < r.np && j < RX_RPATH_MAX; j++) CHECK(r.p[j] < f->nh, "path index in range");
        CHECK(!r.has_snr || (r.snr >= -40 && r.snr <= 40), "snr range");
        CHECK(f->flood || r.np == 0, "non-flood paths are empty");
    }
}

int main() {
    // ---- helpers ----
    char k12[13], k64[65], tx[RX_NAME_MAX], q[32], pct[100];
    uint8_t h8[8], code[3], hs;
    CHECK(rg_obs_key("a1b2c3d4e5f6", k12) && !strcmp(k12, "A1B2C3D4E5F6"), "obs key 12");
    CHECK(rg_obs_key("A1B2C3D4E5F60000@g3909@SMF", k12) && !strcmp(k12, "A1B2C3D4E5F6"), "obs key with group");
    CHECK(!rg_obs_key("A1B2C3D4E5F", k12) && !k12[0] && !rg_obs_key("A1B2C3D4E5FG", k12) && !rg_obs_key(NULL, k12) && !rg_obs_key("@A1B2C3D4E5F6", k12), "bad obs keys");
    CHECK(!rg_obs_key(std::string(65, 'a').c_str(), k12) && rg_obs_key(std::string(64, 'a').c_str(), k12), "obs key length 12..64");
    CHECK(rx_key64(std::string(64, 'A').c_str(), k64) && k64[0] == 'a' && !rx_key64(std::string(63, 'a').c_str(), k64) &&
          !rx_key64((std::string(63, 'a') + "g").c_str(), k64) && !rx_key64(std::string(65, 'a').c_str(), k64) && !rx_key64(NULL, k64), "key64");
    CHECK(rx_hash_parse("ABCDEF0123456789", h8) && h8[0] == 0xAB && h8[7] == 0x89, "hash");
    CHECK(!rx_hash_parse("abc", h8) && !rx_hash_parse("../../etc/passwd", h8) && !rx_hash_parse("ABCDEF012345678Z", h8) && !rx_hash_parse("ABCDEF01234567890", h8), "bad hashes");
    char hx[17]; rx_hash_hex(h8, hx); CHECK(!strcmp(hx, "abcdef0123456789"), "hash hex");
    CHECK(rx_code("aa", 2, code, &hs) && hs == 1 && code[0] == 0xAA && rx_code("A1B2C3", 6, code, &hs) && hs == 3, "codes");
    CHECK(!rx_code("AAA", 3, code, &hs) && !rx_code("AAAAAAAA", 8, code, &hs) && !rx_code("ZZ", 2, code, &hs) && !rx_code(NULL, 2, code, &hs), "bad codes");
    CHECK(rx_query_ok("ridge", q) && !strcmp(q, "ridge") && rx_query_ok("  Oak Hill \x07", q) && !strcmp(q, "Oak Hill"), "query");
    CHECK(!rx_query_ok("x", q) && !rx_query_ok(" \t ", q) && !rx_query_ok(std::string(32, 'a').c_str(), q) && !rx_query_ok(NULL, q), "bad query");
    CHECK(rx_pct("a b&c=d/é#", pct, sizeof pct) && !strcmp(pct, "a%20b%26c%3Dd%2F%C3%A9%23"), "percent: %s", pct);
    CHECK(!rx_pct("abcdef", pct, 4), "percent: no room");
    CHECK(rx_backoff_s(0) == 0 && rx_backoff_s(1) == 10 && rx_backoff_s(2) == 20 && rx_backoff_s(4) == 80 && rx_backoff_s(5) == 120 && rx_backoff_s(1000) == 120, "back-off");
    {   // the gap holds after a dropped ask too (it already asked the server), and a drop never shortens a back-off
        uint32_t fl = 0; int64_t nx = 0, G = 2000000;
        rx_after(1, &fl, 100, G, &nx);   CHECK(fl == 0 && nx == 100 + G, "gap after done");
        rx_after(-2, &fl, 500, G, &nx);  CHECK(fl == 0 && nx == 500 + G, "gap after dropped");
        rx_after(-1, &fl, 600, G, &nx);  CHECK(fl == 1 && nx == 600 + 10000000, "back-off after fail");
        rx_after(-2, &fl, 700, G, &nx);  CHECK(fl == 1 && nx == 600 + 10000000, "drop keeps back-off");
        rx_after(-3, &fl, 800, G, &nx);  CHECK(fl == 2 && nx == 800 + 20000000, "no memory counts as a fail");
        rx_after(0, &fl, 900, G, &nx);   CHECK(fl == 0 && nx == 800 + 20000000, "answer resets fails, keeps the later time");
        fl = 1000; rx_after(-1, &fl, 0, G, &nx); CHECK(fl == 1000 && nx == 120000000, "fail count capped");
    }
    {   // text: controls, runs of spaces, bidi overrides, zero-width, invalid UTF-8, numbers, overlong
        cJSON *v = cJSON_CreateString("  Hill\x07\t <b>\xE2\x80\xAE" "evil\xE2\x80\x8B\xEF\xBB\xBF \xE2\x81\xA6x\xC2\xA0\xC2\xA0y\xFF ");
        rx_text(tx, sizeof tx, v); CHECK(!strcmp(tx, "Hill <b>evil x y?"), "text clean '%s'", tx); cJSON_Delete(v);
        v = cJSON_CreateNumber(7); rx_text(tx, sizeof tx, v); CHECK(!strcmp(tx, "7"), "number as text"); cJSON_Delete(v);
        v = cJSON_CreateTrue(); rx_text(tx, sizeof tx, v); CHECK(!tx[0], "bool: no text"); cJSON_Delete(v);
        std::string lng; for (int i = 0; i < 400; i++) lng += "\xE6\x97\xA5";   // 3-byte chars: the cut can't split one
        v = cJSON_CreateString(lng.c_str()); rx_text(tx, sizeof tx, v); CHECK(clean(tx, sizeof tx) && strlen(tx) == 30, "utf-8 safe cut %zu", strlen(tx)); cJSON_Delete(v);
        char t1[1]; rx_text(t1, 1, NULL); CHECK(!t1[0], "tiny buffer");
        double d;
        cJSON *o = cJSON_Parse("{\"a\":\"5.5\",\"b\":\"nan\",\"c\":1e308,\"d\":\"0x10\",\"e\":\"5x\",\"f\":null,\"g\":\" -3 \",\"h\":true,\"i\":\"inf\"}");
        CHECK(rx_numk(o, "a", -40, 40, &d) && d == 5.5 && !rx_numk(o, "b", -40, 40, &d) && !rx_numk(o, "c", -40, 40, &d), "num a-c");
        CHECK(!rx_numk(o, "d", -40, 40, &d) && !rx_numk(o, "e", -40, 40, &d) && !rx_numk(o, "f", -40, 40, &d) && rx_numk(o, "g", -40, 40, &d) && d == -3, "num d-g");
        CHECK(!rx_numk(o, "h", -40, 40, &d) && !rx_numk(o, "i", -1e9, 1e9, &d), "num h-i");
        cJSON_Delete(o);
        float la, lo;
        o = cJSON_Parse("[{\"lat\":0,\"lon\":0},{\"lat\":91,\"lon\":5},{\"lat\":86,\"lon\":5},{\"lat\":38.12,\"lon\":-121},{\"lat\":\"38\",\"lon\":\"-121\"},{\"lat\":0.005,\"lon\":-0.002},{\"lat\":5}]");
        CHECK(!rx_spot(cJSON_GetArrayItem(o, 0), &la, &lo) && !rx_spot(cJSON_GetArrayItem(o, 1), &la, &lo) && !rx_spot(cJSON_GetArrayItem(o, 2), &la, &lo), "spot 0,0 / range");
        CHECK(rx_spot(cJSON_GetArrayItem(o, 3), &la, &lo) && fabsf(la - 38.12f) < 1e-4f && rx_spot(cJSON_GetArrayItem(o, 4), &la, &lo), "spot ok");
        CHECK(!rx_spot(cJSON_GetArrayItem(o, 5), &la, &lo) && !rx_spot(cJSON_GetArrayItem(o, 6), &la, &lo), "spot near 0,0 / missing");
        cJSON_Delete(o);
    }

    static rx_follow_t f;
    cJSON *ex = cJSON_Parse(load("reach_expected.json").c_str());
    CHECK(ex != NULL, "expected json");
    // ---- packet info: an advert, with its sender ----
    std::string pk = load("reach_packet_advert.json");
    uint8_t ph[8]; rx_hash_parse("652f408d1b6c27e1", ph);
    CHECK(packet(pk, ph, &f) == 1, "packet found");
    CHECK(f.ptype == 4 && f.flood && !strcmp(f.when, "2026-12-24T21:16:19Z"), "packet type %d flood %d when '%s'", f.ptype, f.flood, f.when);
    CHECK(f.has_origin && !strcmp(f.origin.name, "Bluffs G3") && !strcmp(f.origin.key, "5E29D0B61111") && f.origin.placed && fabsf(f.origin.lat - 38.68f) < 1e-4f, "origin");
    uint8_t other[8]; memcpy(other, ph, 8); other[7] ^= 1;
    CHECK(packet(pk, other, &f) == 0, "hash must match");
    CHECK(packet("{\"packets\":[]}", ph, &f) == 0 && packet("[]", ph, &f) == 0 && packet("5", ph, &f) == 0 && packet("{\"packets\":[5]}", ph, &f) == 0 &&
          packet("{\"packets\":[{\"hash\":null}]}", ph, &f) == 0 && packet("{\"packets\":{\"hash\":\"652f408d1b6c27e1\"}}", ph, &f) == 0, "not seen");
    CHECK(packet("", ph, &f) == -1 && packet("{\"packets\":[", ph, &f) == -1 && packet(pk.substr(0, pk.size() / 2), ph, &f) == -1, "not JSON / truncated");
    CHECK(packet(std::string(5000, '[') + std::string(5000, ']'), ph, &f) == -1, "deep nesting refused");
    // direct packet, trace packet, odd types
    CHECK(packet("{\"packets\":[{\"hash\":\"652F408D1B6C27E1\",\"route_type\":2,\"payload_type\":2}]}", ph, &f) == 1 && !f.flood && f.ptype == 2 && !f.has_origin, "direct");
    CHECK(packet("{\"packets\":[{\"hash\":\"652f408d1b6c27e1\",\"route_type\":1,\"payload_type\":9}]}", ph, &f) == 1 && !f.flood, "trace isn't a flood");
    CHECK(packet("{\"packets\":[{\"hash\":\"652f408d1b6c27e1\",\"route_type\":\"1\",\"payload_type\":4.5,\"first_seen\":7}]}", ph, &f) == 1 && !f.flood && f.ptype == -1 && !strcmp(f.when, "7"), "wrong types");
    CHECK(packet("{\"packets\":[{\"hash\":\"652f408d1b6c27e1\",\"route_type\":0,\"payload_type\":1e300}]}", ph, &f) == 1 && f.flood && f.ptype == -1, "huge type");
    // advert sender: decoded_json as text or object, bad keys, nested bombs, overlong text
    std::string k = std::string("5e29d0b6") + std::string(56, '1');
    CHECK(packet("{\"packets\":[{\"hash\":\"652f408d1b6c27e1\",\"route_type\":1,\"payload_type\":4,\"decoded_json\":{\"pubKey\":\"" + k + "\",\"name\":\"\\u202eX\"}}]}", ph, &f) == 1 &&
          f.has_origin && !strcmp(f.origin.name, "X") && !f.origin.placed, "decoded object");
    CHECK(packet("{\"packets\":[{\"hash\":\"652f408d1b6c27e1\",\"payload_type\":4,\"decoded_json\":\"{\\\"pubkey\\\":\\\"" + k + "\\\"}\"}]}", ph, &f) == 1 && f.has_origin, "pubkey fallback");
    CHECK(packet("{\"packets\":[{\"hash\":\"652f408d1b6c27e1\",\"payload_type\":4,\"decoded_json\":\"{\\\"pubKey\\\":\\\"zz\\\"}\"}]}", ph, &f) == 1 && !f.has_origin, "bad sender key");
    CHECK(packet("{\"packets\":[{\"hash\":\"652f408d1b6c27e1\",\"payload_type\":4,\"decoded_json\":\"" + std::string(3000, '[') + "\"}]}", ph, &f) == 1 && !f.has_origin, "nested bomb in decoded_json");
    CHECK(packet("{\"packets\":[{\"hash\":\"652f408d1b6c27e1\",\"payload_type\":4,\"decoded_json\":\"{\\\"pubKey\\\":\\\"" + k + "\\\"} junk\"}]}", ph, &f) == 1 && !f.has_origin, "trailing junk");
    CHECK(packet("{\"packets\":[{\"hash\":\"652f408d1b6c27e1\",\"payload_type\":5,\"decoded_json\":{\"pubKey\":\"" + k + "\"}}]}", ph, &f) == 1 && !f.has_origin, "only adverts have a sender");

    // ---- traces: against Scope's parse_reports ----
    std::string tr = load("reach_traces.json");
    CHECK(packet(pk, ph, &f) == 1 && traces(tr, &f), "traces");
    const cJSON *er = cJSON_GetObjectItem(ex, "reports");
    int en = cJSON_GetArraySize(er);
    CHECK(en == 53 && f.nr == RX_REPORTS_MAX && f.cut, "reports kept %u of %d, cut %d", f.nr, en, f.cut);
    // our hop table, rebuilt from Scope's reports: first 24 reports, first 16 hops each, at most 32 codes
    std::string want[RX_HOPS_MAX]; int wn = 0;
    for (int i = 0; i < f.nr; i++) {
        const cJSON *r = cJSON_GetArrayItem(er, i), *p = cJSON_GetObjectItem(r, "p");
        CHECK(!strcmp(f.r[i].key, cJSON_GetObjectItem(r, "o")->valuestring) && !strcmp(f.r[i].name, cJSON_GetObjectItem(r, "n")->valuestring), "report %d", i);
        const cJSON *s = cJSON_GetObjectItem(r, "s");
        CHECK(cJSON_IsNull(s) ? !f.r[i].has_snr : (f.r[i].has_snr && fabs(f.r[i].snr - s->valuedouble) < 1e-4), "snr %d", i);
        int j = 0;
        for (; j < cJSON_GetArraySize(p) && j < RX_RPATH_MAX; j++) {
            std::string c = cJSON_GetArrayItem(p, j)->valuestring; int ix = -1;
            for (int m = 0; m < wn; m++) if (want[m] == c) ix = m;
            if (ix < 0 && wn < RX_HOPS_MAX) { want[wn] = c; ix = wn++; }
            if (ix < 0) break;
            CHECK(j < f.r[i].np && f.r[i].p[j] == ix, "report %d hop %d", i, j);
        }
        CHECK(f.r[i].np == j, "report %d path length %u vs %d", i, f.r[i].np, j);
    }
    CHECK(f.nh == wn, "hops %u vs %d", f.nh, wn);
    for (int i = 0; i < wn && i < f.nh; i++) CHECK(code_of(f.hop[i]) == want[i], "hop %d %s", i, want[i].c_str());
    follow_check(&f);
    // ---- resolve-hops: query batching and places against Scope's parse_places ----
    char qs[RX_BATCH * 9 + 1];
    int nq = rx_hops_query(&f, 0, qs, sizeof qs);
    CHECK(nq == f.nh && strstr(qs, "8673%2C2A3A%2C") == qs && !rx_hops_query(&f, f.nh, qs, sizeof qs), "hops query %s", qs);
    CHECK(rx_hops_query(&f, 0, qs, 12) == 2 && rx_hops_query(&f, 0, qs, 11) == 1 && !strcmp(qs, "8673"), "hops query cut to room");
    CHECK(rx_hops_query(&f, -5, qs, sizeof qs) == 0, "negative start");
    CHECK(places(load("reach_resolve.json"), &f), "places");
    const cJSON *ep = cJSON_GetObjectItem(ex, "places");
    bool shared_seen = false;
    for (int i = 0; i < f.nh; i++) {
        const cJSON *e = cJSON_GetObjectItem(ep, code_of(f.hop[i]).c_str());
        CHECK(e && f.hop[i].sure == cJSON_IsTrue(cJSON_GetObjectItem(e, "sure")) && f.hop[i].nc == cJSON_GetObjectItem(e, "n")->valueint, "place %d", i);
        const cJSON *c0 = cJSON_GetArrayItem(cJSON_GetObjectItem(e, "c"), 0);
        CHECK(!strcmp(f.hop[i].c[0].name, cJSON_GetArrayItem(c0, 0)->valuestring) && !strcmp(f.hop[i].c[0].key, cJSON_GetArrayItem(c0, 3)->valuestring), "cand %d", i);
        CHECK(f.hop[i].c[0].placed == !cJSON_IsNull(cJSON_GetArrayItem(c0, 1)), "cand placed %d", i);
        if (code_of(f.hop[i]) == "FA52") { shared_seen = true; CHECK(!f.hop[i].sure && f.hop[i].nc == 2, "a shared code is a guess"); }
    }
    CHECK(shared_seen, "fixture has the shared code");
    follow_check(&f);
    // observers placed from the Region snapshot: listed observer with a place, else a repeater with the same key
    static rg_snap_t snap; memset(&snap, 0, sizeof snap);
    int ka = 0, kb = -1, kc = -1;                       // three different observers (one observer can report twice)
    for (int i = 1; i < f.nr; i++) {
        if (kb < 0 && strcmp(f.r[i].key, f.r[ka].key)) kb = i;
        else if (kb >= 0 && kc < 0 && strcmp(f.r[i].key, f.r[ka].key) && strcmp(f.r[i].key, f.r[kb].key)) kc = i;
    }
    CHECK(kb > 0 && kc > 0, "three observers");
    if (kb > 0 && kc > 0) {
        snap.obs_n = 2;
        strcpy(snap.obs[0].key, f.r[ka].key); snap.obs[0].pos_ok = true; snap.obs[0].lat = 38.5f; snap.obs[0].lon = -121.5f;
        strcpy(snap.obs[1].key, f.r[kb].key); snap.obs[1].pos_ok = true; snap.obs[1].lat = 0; snap.obs[1].lon = 0;   // 0,0: not shared
        snap.n = 1; snap.nodes[0].pos_ok = true; snap.nodes[0].lat = 39.0f; snap.nodes[0].lon = -120.0f;
        for (int j = 0; j < 6; j++) { char b[3] = {f.r[kc].key[2 * j], f.r[kc].key[2 * j + 1], 0}; snap.nodes[0].pub[j] = (uint8_t)strtol(b, NULL, 16); }
        rx_place_reports(&f, &snap);
        for (int i = 0; i < f.nr; i++) {
            bool a = !strcmp(f.r[i].key, f.r[ka].key), c = !strcmp(f.r[i].key, f.r[kc].key);
            CHECK(f.r[i].placed == (a || c) && (!a || f.r[i].lat == 38.5f) && (!c || f.r[i].lat == 39.0f), "observer place %d", i);
        }
        rx_place_reports(&f, NULL);
        CHECK(!f.r[ka].placed, "no snapshot: nobody placed");
    }

    // ---- hostile traces and places ----
    std::string big = "{\"traces\":[";
    for (int i = 0; i < 5000; i++) big += std::string(i ? "," : "") + "{\"observer\":\"A1B2C3D4E5F6" + std::to_string(100000 + i) + "\",\"path_json\":\"[\\\"AA\\\"]\"}";
    big += "]}";
    CHECK(packet(pk, ph, &f) == 1 && traces(big, &f) && f.nr == RX_REPORTS_MAX && f.cut && f.nh == 1, "5000 reports: %u kept", f.nr);
    // 200 hops: not a MeshCore route, dropped; 64 hops: kept, cut to 16; duplicate codes share a hop
    std::string p200 = "[", p64 = "[";
    for (int i = 0; i < 200; i++) { char c[8]; snprintf(c, sizeof c, "\\\"%02X\\\"", i); p200 += std::string(i ? "," : "") + c; if (i < 64) p64 += std::string(i ? "," : "") + c; }
    p200 += "]"; p64 += "]";
    std::string ob = "\"observer\":\"A1B2C3D4E5F6\"";
    std::string t2 = "{\"traces\":[{" + ob + ",\"path_json\":\"" + p200 + "\"},{" + ob + ",\"path_json\":\"" + p64 + "\"},{" + ob +
                     ",\"path_json\":[\"aa\",\"AA\",\"bbcc\",12,\"AA\"]},{" + ob + ",\"path_json\":\"null\",\"snr\":\"1e999\"},{" + ob + ",\"path_json\":null,\"observer_name\":\"\"}]}";
    CHECK(traces(t2, &f) && f.nr == 4 && f.r[0].np == RX_RPATH_MAX && f.cut, "200 hops dropped, 64 cut (nr %u np %u)", f.nr, f.r[0].np);
    CHECK(f.r[1].np == 5 && f.r[1].p[0] == f.r[1].p[1] && f.r[1].p[1] == f.r[1].p[4] && code_of(f.hop[f.r[1].p[2]]) == "BBCC" && code_of(f.hop[f.r[1].p[3]]) == "12", "duplicates share a hop");
    CHECK(f.r[2].np == 0 && !f.r[2].has_snr && f.r[3].np == 0 && !strcmp(f.r[3].name, "A1B2C3D4E5F6"), "null paths, bad snr, empty name");
    follow_check(&f);
    std::string t3 = "{\"traces\":[{\"observer\":\"xyz\",\"path_json\":\"[]\"},{" + ob + ",\"path_json\":\"[\\\"!\\\"]\"},{" + ob + ",\"path_json\":\"[\\\"AAA\\\"]\"},{" + ob +
                     ",\"path_json\":\"{\\\"a\\\":1}\"},{" + ob + ",\"path_json\":7},{" + ob + ",\"path_json\":\"" + std::string(9000, 'x') + "\"},{" + ob + ",\"path_json\":[[\"AA\"]]},{" + ob +
                     ",\"path_json\":[true]},{" + ob + ",\"path_json\":[1.5]},5,null,[],{\"observer\":5}]}";
    CHECK(traces(t3, &f) && f.nr == 0 && !f.cut && f.nh == 0, "every bad report dropped (nr %u)", f.nr);
    for (const char *bad : {"null", "[]", "\"x\"", "{\"traces\":\"x\"}", "{\"traces\":{\"a\":1}}"}) CHECK(traces(bad, &f) && f.nr == 0, "junk traces %s", bad);
    CHECK(!traces("{\"traces\":[", &f) && !traces(tr.substr(0, tr.size() - 3), &f), "truncated traces refused");
    // direct packet: report paths emptied, no hops looked up
    CHECK(packet("{\"packets\":[{\"hash\":\"652f408d1b6c27e1\",\"route_type\":2,\"payload_type\":2}]}", ph, &f) == 1 && traces(tr, &f) && f.nr == RX_REPORTS_MAX && f.nh == 0, "direct: no hops");
    follow_check(&f);
    CHECK(rx_hops_query(&f, 0, qs, sizeof qs) == 0, "nothing to look up");
    // 33 distinct codes in one route-set: the table stops at 32
    std::string t4 = "{\"traces\":[";
    for (int i = 0; i < 3; i++) {
        std::string p = "[";
        for (int j = 0; j < 12; j++) { char c[16]; snprintf(c, sizeof c, "\\\"%04X\\\"", i * 12 + j + 1); p += std::string(j ? "," : "") + c; }
        t4 += std::string(i ? "," : "") + "{" + ob + ",\"path_json\":\"" + p + "]\"}";
    }
    t4 += "]}";
    CHECK(packet(pk, ph, &f) == 1 && traces(t4, &f) && f.nh == RX_HOPS_MAX && f.cut && f.r[2].np == 8, "hop table full (nh %u np %u)", f.nh, f.r[2].np);
    follow_check(&f);
    // places: wrong types, huge candidate lists, NaN, bad keys, unknown codes, duplicates (last wins)
    CHECK(packet(pk, ph, &f) == 1 && traces("{\"traces\":[{" + ob + ",\"path_json\":[\"AAAA\",\"CC\",\"DD\",\"EE\"]}]}", &f) && f.nh == 4, "four hops");
    std::string cands = "["; for (int i = 0; i < 500; i++) cands += std::string(i ? "," : "") + "{\"name\":\"" + std::to_string(i) + "\",\"lat\":1,\"lon\":2}";
    cands += "]";
    std::string pr = "{\"resolved\":{\"aaaa\":{\"confidence\":\"unique_prefix\",\"candidates\":[{\"name\":\"A\",\"lat\":1e999,\"lon\":\"x\",\"pubkey\":5}]},"
                     "\"zz\":{},\"BBBB\":[],\"CC\":{\"candidates\":" + cands + "},"
                     "\"DD\":{\"confidence\":\"unique_prefix\",\"candidates\":[{\"name\":\"D1\",\"pubkey\":\"../etc\"},{\"name\":\"D2\"}]},"
                     "\"EE\":{\"confidence\":\"unique_prefix\",\"candidates\":[{\"name\":\"old\"}]},\"ee\":{\"confidence\":\"ambiguous\",\"candidates\":[5,{\"name\":\"new\",\"pubkey\":\"abcdef0123456789\"}]},"
                     "\"FFFF\":{\"confidence\":\"unique_prefix\",\"candidates\":[{\"name\":\"not asked\"}]}}}";
    CHECK(places(pr, &f), "hostile places");
    CHECK(f.hop[0].sure && f.hop[0].nc == 1 && !strcmp(f.hop[0].c[0].name, "A") && !f.hop[0].c[0].placed && !f.hop[0].c[0].key[0], "AAAA");
    CHECK(!f.hop[1].sure && f.hop[1].nc == RX_CANDS_IN && !strcmp(f.hop[1].c[2].name, "2") && f.hop[1].c[0].placed, "CC: %u offered", f.hop[1].nc);
    CHECK(!f.hop[2].sure && f.hop[2].nc == 2 && !f.hop[2].c[0].key[0], "DD: two places is never sure");
    CHECK(!f.hop[3].sure && f.hop[3].nc == 1 && !strcmp(f.hop[3].c[0].name, "new") && !strcmp(f.hop[3].c[0].key, "ABCDEF012345"), "EE: last wins");
    follow_check(&f);
    for (const char *bad : {"null", "[]", "{\"resolved\":5}", "{\"resolved\":[]}"}) CHECK(places(bad, &f), "junk places %s", bad);
    CHECK(!places("{\"resolved\":{", &f), "truncated places refused");

    // ---- links: against Scope's parse_links ----
    static rx_links_t lk;
    CHECK(links(load("reach_links.json"), &lk), "links");
    const cJSON *el = cJSON_GetObjectItem(ex, "links");
    CHECK(lk.n == RX_LINKS_MAX && lk.more == cJSON_GetArraySize(el) - RX_LINKS_MAX && lk.days == 3 && !lk.partial && lk.known, "links n %u more %u", lk.n, lk.more);
    for (int i = 0; i < lk.n; i++) {
        const cJSON *e = cJSON_GetArrayItem(el, i);
        CHECK(!strcmp(lk.l[i].name, cJSON_GetArrayItem(e, 0)->valuestring) && lk.l[i].we == (uint32_t)cJSON_GetArrayItem(e, 1)->valueint &&
              lk.l[i].they == (uint32_t)cJSON_GetArrayItem(e, 2)->valueint, "link %d %s", i, lk.l[i].name);
        CHECK(strlen(lk.l[i].key) == 12, "link key %d", i);
    }
    CHECK(lk.nd == 1 && !strcmp(lk.d[0].name, "Ridge Obs") && lk.d[0].n == 40 && lk.d[0].has_snr && lk.d[0].snr == 5.5f, "direct observers");
    memset(&snap, 0, sizeof snap); snap.obs_n = 1; strcpy(snap.obs[0].key, lk.l[3].key);
    rx_mark_links(&lk, &snap);
    CHECK(lk.l[3].obs && !lk.l[0].obs && !lk.l[4].obs, "observer links marked");
    CHECK(!links("null", &lk) && !links("{\"links\":5}", &lk) && !links("[]", &lk) && !links("{\"links\":[", &lk) && !links("", &lk), "links not understood");
    CHECK(links("{\"links\":[{\"we_hear\":-5,\"they_hear\":true,\"name\":7},\"x\",{\"we_hear\":5.5,\"they_hear\":1e300},{\"we_hear\":\"9\",\"pubkey\":\"zz\"}],\"window\":{\"truncated\":true},\"direct_observers\":5}", &lk) &&
          lk.n == 3 && !strcmp(lk.l[0].name, "7") && lk.l[0].we == 0 && lk.l[0].they == 0 && lk.l[1].we == 0 && lk.l[1].they == 0 && !lk.l[2].key[0] && lk.partial && lk.nd == 0 && lk.more == 0 && !lk.known, "hostile links");
    CHECK(links("{\"links\":[],\"reliable_tokens\":[]}", &lk) && !lk.known && links("{\"links\":[],\"reliable_tokens\":\"5E\"}", &lk) && !lk.known, "path code not unique");
    std::string lb = "{\"links\":[";
    for (int i = 0; i < 2000; i++) lb += std::string(i ? "," : "") + "{\"name\":\"n" + std::to_string(i) + "\",\"we_hear\":" + std::to_string(i % 50) + "}";
    lb += "],\"direct_observers\":[";
    for (int i = 0; i < 100; i++) lb += std::string(i ? "," : "") + "{\"name\":\"d\",\"count\":1}";
    lb += "]}";
    CHECK(links(lb, &lk) && lk.n == RX_LINKS_MAX && lk.n + lk.more == RX_LINKS_IN && lk.nd == 8, "2000 links: n %u more %u", lk.n, lk.more);
    CHECK(lk.l[0].we == 49 && !strcmp(lk.l[0].name, "n49") && !strcmp(lk.l[1].name, "n99") && lk.l[RX_LINKS_MAX - 1].we == 46, "busiest first, stable: %s %s", lk.l[0].name, lk.l[1].name);
    for (int i = 1; i < lk.n; i++) CHECK(lk.l[i - 1].we + lk.l[i - 1].they >= lk.l[i].we + lk.l[i].they, "sorted %d", i);

    // ---- search: against Scope's find() ----
    static rx_node_t nd[RX_FIND_MAX];
    std::string se = load("reach_search.json");
    int fn = find(se, "ridge", nd);
    const cJSON *ef = cJSON_GetObjectItem(ex, "find");
    CHECK(fn == cJSON_GetArraySize(ef), "find %d", fn);
    for (int i = 0; i < fn; i++) CHECK(!strcmp(nd[i].key, cJSON_GetArrayItem(ef, i)->valuestring) && !strcmp(nd[i].role, "repeater"), "find %d", i);
    char nm[RX_NAME_MAX]; strcpy(nm, nd[fn - 1].name);
    for (char *c = nm; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
    fn = find(se, nm, nd);
    CHECK(fn >= 1 && rx_same_name(nd[0].name, nm), "exact name first: %s", fn ? nd[0].name : "-");
    char kp[9]; memcpy(kp, nd[fn - 1].key, 8); kp[8] = 0;
    fn = find(se, kp, nd); CHECK(fn >= 1 && !strncmp(nd[0].key, kp, 8), "key prefix first");
    std::string fb = "{\"nodes\":[";
    for (int i = 0; i < 300; i++) { char key[65]; snprintf(key, sizeof key, "%064x", i + 1); fb += std::string(i ? "," : "") + "{\"pubkey\":\"" + key + "\",\"name\":\"N\\u202e" + std::to_string(i) + "\",\"role\":\"" + std::string(500, 'r') + "\",\"lat\":\"nan\"}"; }
    fb += ",{\"public_key\":\"" + std::string(64, 'g') + "\"},{\"public_key\":5},5,null]}";
    fn = find(fb, "zz", nd);
    CHECK(fn == RX_FIND_MAX && clean(nd[0].name, RX_NAME_MAX) && !strcmp(nd[0].name, "N0") && strlen(nd[0].role) == 11 && !nd[0].placed, "hostile search");
    std::string dupe = "{\"nodes\":[{\"public_key\":\"" + k + "\",\"name\":\"a\"},{\"public_key\":\"" + k + "\",\"name\":\"b\"},{\"public_key\":\"" + std::string(64, 'A') + "\",\"name\":\"ab\"}]}";
    fn = find(dupe, "ab", nd);
    CHECK(fn == 2 && !strcmp(nd[0].name, "ab") && nd[0].key[0] == 'a' && !strcmp(nd[1].name, "a"), "exact first, each key once");
    CHECK(find("{\"nodes\":5}", "ab", nd) == 0 && find("[]", "ab", nd) == 0 && find("{\"nodes\":[", "ab", nd) == -1, "junk search");

    // ---- adverts ----
    static uint8_t adv[RX_ADV_MAX][8];
    std::string me = std::string("5e29d0b6") + std::string(56, '1');
    int an = adverts(load("reach_adverts.json"), me.c_str(), adv);
    CHECK(an == 1 && !memcmp(adv[0], ph, 8), "advert hashes %d", an);
    std::string ab = "{\"packets\":[";
    for (int i = 0; i < 60; i++) { char hh[17]; snprintf(hh, sizeof hh, "%016X", i); ab += std::string(i ? "," : "") + "{\"hash\":\"" + hh + "\",\"decoded_json\":\"{\\\"pubKey\\\":\\\"" + me + "\\\"}\"}"; }
    ab += "]}";
    CHECK(adverts(ab, me.c_str(), adv) == RX_ADV_IN && adv[1][7] == 1, "advert list cut at 25");
    std::string ah = "{\"packets\":[{\"hash\":\"0011223344556677\",\"decoded_json\":{\"pubKey\":\"" + std::string(64, '2') + "\"}},{\"hash\":\"zz\",\"decoded_json\":{\"pubKey\":\"" + me +
                     "\"}},{\"hash\":5,\"decoded_json\":{\"pubKey\":\"" + me + "\"}},{\"hash\":\"0011223344556677\",\"decoded_json\":\"" + std::string(9000, ' ') + "\"},{\"hash\":\"0011223344556677\"},"
                     "{\"hash\":\"00112233445566FF\",\"decoded_json\":{\"pubKey\":\"" + std::string("5E29D0B6") + std::string(56, '1') + "\"}}]}";
    an = adverts(ah, me.c_str(), adv);
    CHECK(an == 1 && adv[0][7] == 0xFF, "only this node's, valid hashes (%d)", an);
    CHECK(adverts("{}", me.c_str(), adv) == 0 && adverts("{", me.c_str(), adv) == -1 && adverts(ab, "nothex", adv) == -1, "junk adverts");

    // ---- saved damaged and hostile replies ----
    CHECK(packet(pk, ph, &f) == 1 && !traces(load("reach_traces_truncated.json"), &f), "truncated file refused");
    CHECK(traces(load("reach_traces_hostile.json"), &f), "hostile file");
    CHECK(f.nr == RX_REPORTS_MAX && f.cut && !strcmp(f.r[0].name, "Hill <b> x") && !f.r[0].has_snr && f.r[0].np == 2, "hostile file: first '%s'", f.r[0].name);
    CHECK(!strcmp(f.r[1].name, "? bad") || !strcmp(f.r[1].name, "A1B2C3D4E5F6"), "hostile file: second '%s'", f.r[1].name);
    follow_check(&f);
    CHECK(!places(load("reach_deep.json"), &f), "deep nesting refused");
    CHECK(!traces("{\"traces\":[{\"observer\":\"\\ud800\"}]}", &f), "lone surrogate: cJSON refuses the reply");

    // ---- region observer list gets keys ----
    static rg_snap_t rs; memset(&rs, 0, sizeof rs);
    { Buf b(load("observers_metrics_smf.json")); CHECK(rg_parse_observers(b.p, b.n, &rs) && rs.obs_n > 0, "observers"); }
    bool kfound = false;
    for (int i = 0; i < rs.obs_n; i++) if (!strcmp(rs.obs[i].key, "3903CED356CF")) kfound = true;
    CHECK(kfound && !rs.obs[0].pos_ok, "observer key from observer_id");

    cJSON_Delete(ex);
    {   // the dashboard's lookups: only checked values reach the address
        char u[hxreach::kReachPath]; const std::string k(64, 'a');
        CHECK(hxreach::reachPath("packet", "8f31c02a77de41b9", 0, u, sizeof u) && !strcmp(u, "/api/packets?hash=8f31c02a77de41b9&limit=1"), "path packet: %s", u);
        CHECK(hxreach::reachPath("find", "Old Quarry/../&x=1", 0, u, sizeof u) && !strcmp(u, "/api/nodes/search?q=Old%20Quarry%2F%2E%2E%2F%26x%3D1"), "path find: %s", u);
        const char *bad[][2] = {{"packet", "8f31"}, {"packet", "8f31c02a77de41b9&x"}, {"traces", "../../../etc/pass"}, {"hops", "A4,"}, {"hops", "A4&B2"}, {"observers", "x"}, {"find", "a\r\nHost: x"}, {"", ""}, {"x", "y"}};
        for (auto &b : bad) CHECK(!hxreach::reachPath(b[0], b[1], 1, u, sizeof u) && !u[0], "path taken: %s %s", b[0], b[1]);
        CHECK(!hxreach::reachPath("links", k.c_str(), 0, u, sizeof u) && !hxreach::reachPath("links", k.c_str(), 8, u, sizeof u) && hxreach::reachPath("links", k.c_str(), 7, u, sizeof u), "path days");
        srand(5);
        for (int i = 0; i < 50000; i++) { char r[70]; int n = rand() % 69; for (int j = 0; j < n; j++) r[j] = (char)(1 + rand() % 255); r[n] = 0;
            if (hxreach::reachPath("find", r, 0, u, sizeof u)) CHECK(strspn(u, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/?=%-_") == strlen(u), "path odd byte"); }
    }
    if (fails) { printf("reach_test: %d FAILED\n", fails); return 1; }
    printf("reach_test: all passed\n");
    return 0;
}
