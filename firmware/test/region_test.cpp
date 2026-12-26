// Host tests (ASan/UBSan) for the Region page parsers: real CoreScope samples plus hostile input.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include "../main/region_parse.h"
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
// Parse from an exact-size heap copy (no NUL after it) so ASan catches any read past the length.
static bool nodes(const std::string &s, int64_t now, rg_snap_t *o) { char *b = (char *)malloc(s.size() + 1); memcpy(b, s.data(), s.size()); bool r = rg_parse_nodes(b, s.size(), now, o); free(b); return r; }
static bool obs(const std::string &s, rg_snap_t *o) { char *b = (char *)malloc(s.size() + 1); memcpy(b, s.data(), s.size()); bool r = rg_parse_observers(b, s.size(), o); free(b); return r; }
static bool rf(const std::string &s, int64_t now, rg_snap_t *o) { char *b = (char *)malloc(s.size() + 1); memcpy(b, s.data(), s.size()); bool r = rg_parse_rf(b, s.size(), now, o); free(b); return r; }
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

int main() {
    static rg_snap_t s;
    int64_t t;
    // ---- time ----
    CHECK(rg_iso("2026-12-16T10:04:10Z", &t) && t == 1797415450, "iso z %lld", (long long)t);
    CHECK(rg_iso("2026-12-16T10:04:10.123Z", &t) && t == 1797415450, "iso frac");
    CHECK(rg_iso("2026-12-16T02:04:10-08:00", &t) && t == 1797415450, "iso offset");
    CHECK(rg_iso("2026-12-16T10", &t) && t == 1797415200, "iso hour bucket");
    CHECK(rg_iso("2024-02-29T00:00:00Z", &t), "leap day");
    CHECK(!rg_iso("2026-02-29T00:00:00Z", &t), "not a leap year");
    CHECK(!rg_iso("2026-13-01T00", &t) && !rg_iso("2026-12-16", &t) && !rg_iso("garbage-string-xx", &t) && !rg_iso(NULL, &t), "bad dates");
    CHECK(!rg_iso("2026-12-16T10:04:10Zjunk", &t) && !rg_iso("2026-12-16T1a", &t) && !rg_iso("1970-01-01T00", &t), "junk");

    // ---- real bulk-health sample ----
    std::string bh = load("bulk_health_smf.json");
    memset(&s, 0, sizeof s);
    CHECK(nodes(bh, 0, &s), "bulk-health parse");
    CHECK(s.n == 3 && s.raw_n == 3 && s.rpt_24h == 3 && s.nodes_24h == 3 && !s.saturated, "counts n=%u raw=%u r=%u", s.n, s.raw_n, s.rpt_24h);
    CHECK(!strcmp(s.nodes[0].name, "RSTK UA Base RP") && s.nodes[0].today == 706 && s.nodes[0].packets == 2292, "rank 1 %s", s.nodes[0].name);
    CHECK(!strcmp(s.nodes[1].name, "R180 Repeater") && !strcmp(s.nodes[2].name, "slipknot-lv-repeater"), "order by today");
    CHECK(s.nodes[0].snr_ok && fabsf(s.nodes[0].snr - 12.85f) < 0.01f && s.nodes[0].observers == 1 && s.nodes[0].relay_obs == 68, "snr/obs");
    CHECK(!strcmp(s.nodes[0].best_obs, "RSTK UA Core Scope") && s.nodes[0].best_snr_ok, "best observer");
    CHECK(s.nodes[0].pub[0] == 0xfb && s.nodes[0].pub[31] == 0x07 && s.nodes[0].role == RG_ROLE_REPEATER, "pubkey");
    CHECK(s.nodes[0].pos_ok && fabsf(s.nodes[0].lat - 36.2754f) < 1e-4f && s.nodes[0].last_heard == 1797415450, "pos/time");
    // with our clock two days later nothing counts as heard in 24 h
    CHECK(nodes(bh, 1797415450 + 2 * 86400, &s) && s.rpt_24h == 0 && s.nodes_24h == 0 && s.n == 3, "24 h window");

    // ---- real observers sample ----
    memset(&s, 0, sizeof s);
    CHECK(obs(load("observers_metrics_smf.json"), &s), "observers parse");
    CHECK(s.obs_total == 4 && s.obs_online == 4 && s.obs_n == 4 && s.obs_nf_ok, "obs counts %u", s.obs_total);
    CHECK(fabsf(s.obs_nf_avg - (-93.325f)) < 0.01f, "nf avg %f", s.obs_nf_avg);
    CHECK(!strcmp(s.obs[0].name, "AB0OO-909") && s.obs[0].rx_ok && fabsf(s.obs[0].rx_pct - 2.52f) < 0.01f, "obs sorted %s", s.obs[0].name);

    // ---- rf sample ----
    std::string rfs = load("rf_smf.json");
    memset(&s, 0, sizeof s);
    CHECK(rf(rfs, 0, &s), "rf parse");
    CHECK(s.hours_n == RG_HOURS && s.per_hour == 116 && s.hours[RG_HOURS - 2] == 130, "rf hours per_hour=%u", s.per_hour);
    CHECK(rg_iso("2026-12-16T09", &t) && s.last_hour == t, "last complete hour");
    CHECK(s.snr_ok && fabsf(s.snr_avg - 4.016f) < 0.01f, "rf snr");
    // our clock at 10:30 UTC: same result; at 12:10 the server's newest hour (10:00) counts as complete
    CHECK(rf(rfs, 1797415200 + 1800, &s) && s.per_hour == 116, "rf with clock");
    CHECK(rf(rfs, 1797415200 + 2 * 3600 + 600, &s) && s.per_hour == 6 && s.hours[RG_HOURS - 2] == 116, "rf server behind");
    // our clock far ahead: nothing in the last 24 h
    CHECK(rf(rfs, 1797415200 + 5 * 86400, &s) && s.per_hour == 0, "rf old data");

    // ---- the /api/nodes sample is a valid object but not an array: refused ----
    CHECK(!nodes(load("nodes_smf_repeater.json"), 0, &s), "nodes object refused");
    CHECK(!obs(bh, &s) && !rf(bh, 0, &s), "wrong endpoint shapes refused");

    // ---- hostile input ----
    std::string deep(5000, '['); deep += std::string(5000, ']');
    CHECK(!nodes(deep, 0, &s), "deep nesting refused");
    CHECK(!rg_depth_ok("]", 1, 4) && rg_depth_ok("\"[[[[[[\"", 8, 1) && rg_depth_ok("\"\\\"[[[[\"", 8, 1), "depth scan strings/escapes");
    CHECK(!nodes(bh.substr(0, bh.size() / 2), 0, &s), "truncated refused");
    CHECK(!nodes("", 0, &s) && !nodes("null", 0, &s) && !nodes("{}", 0, &s), "empty/null");
    CHECK(!obs("{\"observers\":{}}", &s) && !rf("{\"packetsPerHour\":7}", 0, &s), "wrong container types");
    // wrong types everywhere: entry skipped or field ignored, never trusted
    memset(&s, 0, sizeof s);
    const char *wt = "[1,\"x\",null,[],{\"public_key\":12},{\"public_key\":\"zz\"},"
        "{\"public_key\":\"00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\",\"role\":\"repeater\",\"name\":7,"
        "\"lat\":\"38\",\"lon\":1e999,\"stats\":{\"totalPackets\":-5,\"packetsToday\":1e300,\"avgSnr\":\"9\",\"lastHeard\":12},"
        "\"observers\":\"lots\",\"relayObserverCount\":-1},"
        "{\"public_key\":\"00112233445566778899aabbccddeeff00112233445566778899aabbccddeeFF\",\"role\":\"room\",\"name\":\"ok\","
        "\"stats\":{\"totalPackets\":4294967296,\"packetsToday\":3.7,\"avgSnr\":-999,\"lastHeard\":\"2026-12-16T10:00:00Z\"},"
        "\"observers\":[1,{\"packetCount\":\"9\"},{\"observer_name\":null,\"observer_id\":\"ID1\",\"packetCount\":5,\"avgSnr\":null}]}]";
    CHECK(nodes(wt, 0, &s), "wrong types parse");
    CHECK(s.raw_n == 2 && s.n == 2, "kept %u raw %u", s.n, s.raw_n);
    for (int i = 0; i < s.n; i++) {
        const rg_node_t *nd = &s.nodes[i];
        if (nd->role == RG_ROLE_REPEATER) {
            CHECK(!strcmp(nd->name, "00112233") && nd->packets == 0 && nd->today == 0 && !nd->snr_ok && !nd->pos_ok && !nd->last_heard && nd->observers == 0 && nd->relay_obs == 0, "typed fields ignored");
        } else {
            CHECK(!strcmp(nd->name, "ok") && nd->packets == 0 && nd->today == 3 && !nd->snr_ok && nd->observers == 2 && !strcmp(nd->best_obs, "ID1") && !nd->best_snr_ok, "room fields");
        }
    }
    // huge strings: names over 256 bytes fall back to the key; long but legal ones are cut UTF-8-safe
    std::string big = "[{\"public_key\":\"ab112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\",\"role\":\"repeater\",\"name\":\"";
    big += std::string(100000, 'A'); big += "\"}]";
    memset(&s, 0, sizeof s);
    CHECK(nodes(big, 0, &s) && s.n == 1 && !strcmp(s.nodes[0].name, "AB112233"), "huge name");
    std::string uni = "[{\"public_key\":\"ab112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\",\"role\":\"repeater\",\"name\":\"";
    for (int i = 0; i < 40; i++) uni += "\xE2\x9A\xA1";              // 3-byte characters across the 31-byte limit
    uni += "\"}]";
    CHECK(nodes(uni, 0, &s) && s.n == 1 && strlen(s.nodes[0].name) == 30 && utf8_valid(s.nodes[0].name), "utf8 cut %zu", strlen(s.nodes[0].name));
    char o[RG_NAME_MAX];
    rg_text(o, sizeof o, "\x01" "Bad\xC0\xAF\xED\xA0\x80\xF8" "x\x7F\xFF\t "); CHECK(!strcmp(o, "Bad??????x ?") && utf8_valid(o), "sanitise '%s'", o);
    rg_text(o, sizeof o, "\xF0\x9F\x93\xA1 Relay \xE2\x80"); CHECK(!strcmp(o, "\xF0\x9F\x93\xA1 Relay ??") || !strcmp(o, "\xF0\x9F\x93\xA1 Relay ?"), "emoji + cut seq '%s'", o);
    rg_text(o, 1, "abc"); CHECK(o[0] == 0, "n=1");
    // missing fields
    memset(&s, 0, sizeof s);
    CHECK(nodes("[{\"public_key\":\"ab112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\"}]", 0, &s) && s.raw_n == 1 && s.n == 0, "missing role: counted, not listed");
    CHECK(obs("{\"observers\":[{\"observer_name\":\"no id\"},{\"observer_id\":\"X\"}]}", &s) && s.obs_total == 1 && s.obs_online == 0 && !s.obs_nf_ok && !strcmp(s.obs[0].name, "X"), "obs missing");
    CHECK(rf("{\"packetsPerHour\":[{\"hour\":\"2026-12-16T10:30\",\"count\":5},{\"hour\":\"x\",\"count\":1},{\"count\":3}],\"snr\":[]}", 0, &s) == false, "rf nothing usable");
    CHECK(rf("{\"packetsPerHour\":[{\"hour\":\"2026-12-16T10\",\"count\":-4},{\"hour\":\"2026-12-16T09\",\"count\":1e12},{\"hour\":\"2026-12-16T11\",\"count\":2}]}", 0, &s) && s.per_hour == 0 && !s.snr_ok, "rf bad counts");
    // more entries than we keep: the busiest RG_NODES_MAX stay, in order
    std::string many = "[";
    for (int i = 0; i < 150; i++) {
        char e[300]; snprintf(e, sizeof e, "%s{\"public_key\":\"%064x\",\"role\":\"repeater\",\"name\":\"n%d\",\"stats\":{\"packetsToday\":%d,\"lastHeard\":\"2026-12-16T10:00:00Z\"}}", i ? "," : "", i + 1, i, (i * 7919) % 1000);
        many += e;
    }
    many += "]";
    memset(&s, 0, sizeof s);
    CHECK(nodes(many, 0, &s) && s.n == RG_NODES_MAX && s.raw_n == 150 && s.saturated && s.rpt_24h == 150, "many n=%u", s.n);
    bool sorted = true; for (int i = 1; i < s.n; i++) if (s.nodes[i].today > s.nodes[i - 1].today) sorted = false;
    uint32_t mx = 0; for (int i = 0; i < 150; i++) if ((uint32_t)((i * 7919) % 1000) > mx) mx = (uint32_t)((i * 7919) % 1000);
    CHECK(sorted && s.nodes[0].today == mx, "top kept sorted (%u)", s.nodes[0].today);
    // a reply that fills most of the limit may have been cut (the server drops hidden nodes after the cut): "at least";
    // invalid entries still count toward that, and a short reply is exact
    for (int cnt : {RG_LIST_LIMIT * 9 / 10, RG_LIST_LIMIT * 9 / 10 - 1}) {
        std::string r = "[";
        for (int i = 0; i < cnt; i++) r += i ? ",{\"public_key\":\"bad\"}" : "{\"public_key\":\"bad\"}";
        r += "]";
        CHECK(nodes(r, 0, &s) && s.raw_n == 0 && s.saturated == (cnt >= RG_LIST_LIMIT * 9 / 10), "saturation at %d", cnt);
    }
    // an rf reply with nothing usable leaves the previous hours and SNR alone (the caller keeps the old section)
    CHECK(rf(rfs, 0, &s) && s.per_hour == 116, "rf baseline");
    CHECK(!rf("{\"packetsPerHour\":[{\"hour\":\"bad\",\"count\":1}]}", 0, &s) && s.per_hour == 116 && s.hours_n == RG_HOURS && s.snr_ok, "rf failure keeps old values");
    // every truncation of a real sample is refused or parsed safely (ASan watches the reads)
    for (size_t i = 0; i < bh.size(); i += 7) { rg_snap_t *x = (rg_snap_t *)calloc(1, sizeof *x); nodes(bh.substr(0, i), 0, x); free(x); }
    for (size_t i = 0; i < rfs.size(); i += 5) { rg_snap_t *x = (rg_snap_t *)calloc(1, sizeof *x); rf(rfs.substr(0, i), 0, x); free(x); }

    // ---- settings validation ----
    char u[RG_URL_MAX + 1], c[RG_CODE_MAX + 1], h[64];
    CHECK(rg_url_ok("https://live.sacmesh.org", u, sizeof u) && !strcmp(u, "https://live.sacmesh.org"), "url plain");
    CHECK(rg_url_ok("https://Live.SacMesh.org/", u, sizeof u) && !strcmp(u, "https://live.sacmesh.org"), "url normalise %s", u);
    CHECK(rg_url_ok("https://scope.example.net:8443/core-scope/", u, sizeof u) && !strcmp(u, "https://scope.example.net:8443/core-scope"), "url port/path %s", u);
    const char *bad[] = {"http://live.sacmesh.org", "https://", "https://localhost", "https://user@host.org", "https://host.org?x=1",
                         "https://host.org/../etc", "https://host.org/a%20b", "https://ho st.org", "https://host..org", "https://-host.org",
                         "https://host-.org", "https://host.org:0", "https://host.org:99999", "https://host.org:", "https://host.org#f",
                         "javascript:alert(1)", "https://host.org//x", "https://.host.org", "HTTPS://host.org", NULL};
    for (int i = 0; bad[i]; i++) CHECK(!rg_url_ok(bad[i], u, sizeof u), "url should fail: %s", bad[i]);
    std::string lu = "https://" + std::string(100, 'a') + ".org";
    CHECK(!rg_url_ok(lu.c_str(), u, sizeof u), "url too long");
    CHECK(rg_code_ok("smf", c, sizeof c) && !strcmp(c, "SMF") && rg_code_ok("SACMESH", c, sizeof c), "code ok");
    CHECK(!rg_code_ok("S", c, sizeof c) && !rg_code_ok("SMF,LAX", c, sizeof c) && !rg_code_ok("S&F", c, sizeof c) && !rg_code_ok("ABCDEFGHIJKLM", c, sizeof c), "code bad");
    rg_host("https://scope.example.net:8443/x", h, sizeof h); CHECK(!strcmp(h, "scope.example.net"), "host %s", h);
    // the public server list: every address passes the same check as a typed one (already normalised), every
    // code is empty or valid, and every label fits its column
    CHECK(RG_SERVERS_N == 7, "server count %d", RG_SERVERS_N);
    for (int i = 0; i < RG_SERVERS_N; i++) {
        const rg_server_t *v = &RG_SERVERS[i];
        CHECK(rg_url_ok(v->url, u, sizeof u) && !strcmp(u, v->url), "server url %s", v->url);
        CHECK(!v->code[0] || (rg_code_ok(v->code, c, sizeof c) && !strcmp(c, v->code)), "server code %s", v->code);
        CHECK(v->area[0] && strlen(v->area) < 28 && v->name[0] && strlen(v->name) < 20, "server labels %d", i);
    }

    // ---- refresh schedule (times in us) ----
    const int64_t S = 1000000, T0 = 1000 * S;
    CHECK(rg_backoff_s(1) == 60 && rg_backoff_s(2) == 120 && rg_backoff_s(5) == 960 && rg_backoff_s(6) == RG_BG_S && rg_backoff_s(4000000000u) == RG_BG_S, "backoff");
    CHECK(rg_due(0, T0, 0, false) == T0 + 20 * S && rg_due(0, T0, 0, true) == T0, "first fetch after Wi-Fi is up");
    CHECK(rg_due(T0, T0 - 50 * S, 0, true) == T0 + RG_OPEN_S * S && rg_due(T0, T0 - 50 * S, 0, false) == T0 + RG_BG_S * S, "normal cadence");
    CHECK(rg_due(T0, T0 - 50 * S, 5, false) == T0 + 960 * S, "back-off while Wi-Fi stayed up");
    CHECK(rg_due(T0, T0 + 300 * S, 5, false) == T0 + 320 * S, "failed, then Wi-Fi rejoined: retry 20 s after the rejoin");
    CHECK(rg_due(T0, T0 + 10 * S, 5, false) == T0 + 60 * S, "Wi-Fi flapping: never sooner than a minute after the last try");
    CHECK(rg_due(T0, T0 + 5000 * S, 1, false) == T0 + 60 * S, "a short back-off stays as it is");
    CHECK(rg_due(T0, T0 + 300 * S, 0, false) == T0 + RG_BG_S * S, "no failure: a rejoin changes nothing");

    // ---- saved source: one blob, validated as a whole ----
    {
        rg_cfg_blob_t b; char su[RG_URL_MAX + 1], sc[RG_CODE_MAX + 1];
        rg_cfg_pack("https://scope.example.net:8443/x", "LAX", &b);
        CHECK(rg_cfg_unpack(&b, sizeof b, su, sizeof su, sc, sizeof sc) && !strcmp(su, "https://scope.example.net:8443/x") && !strcmp(sc, "LAX"), "blob round trip");
        strcpy(su, "keep"); strcpy(sc, "KEEP");
        CHECK(!rg_cfg_unpack(&b, sizeof b - 1, su, sizeof su, sc, sizeof sc) && !rg_cfg_unpack(NULL, sizeof b, su, sizeof su, sc, sizeof sc), "blob size");
        rg_cfg_blob_t x = b; x.ver = 2; CHECK(!rg_cfg_unpack(&x, sizeof x, su, sizeof su, sc, sizeof sc), "blob version");
        x = b; memset(x.url, 'a', sizeof x.url); CHECK(!rg_cfg_unpack(&x, sizeof x, su, sizeof su, sc, sizeof sc), "blob url not terminated");
        x = b; memset(x.code, 'A', sizeof x.code); CHECK(!rg_cfg_unpack(&x, sizeof x, su, sizeof su, sc, sizeof sc), "blob code not terminated");
        x = b; strcpy(x.url, "http://evil.example.com"); CHECK(!rg_cfg_unpack(&x, sizeof x, su, sizeof su, sc, sizeof sc), "blob url checked");
        x = b; strcpy(x.code, "S&F"); CHECK(!rg_cfg_unpack(&x, sizeof x, su, sizeof su, sc, sizeof sc), "blob code checked");
        CHECK(!strcmp(su, "keep") && !strcmp(sc, "KEEP"), "a refused blob leaves the outputs alone");
        CHECK(!rg_cfg_unpack(&b, sizeof b, su, 8, sc, sizeof sc), "small output refused");
    }

    printf(fails ? "region: %d FAILED\n" : "region: all passed\n", fails);
    return fails ? 1 : 0;
}
