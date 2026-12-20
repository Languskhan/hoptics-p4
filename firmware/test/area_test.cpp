// Host tests (ASan/UBSan) for the Area desk parsers, on samples shaped like the real feeds plus hostile input.
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include "../main/area_parse.h"
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
static std::string load(const char *n) {
    std::string p = std::string(FIXDIR) + "/" + n; FILE *f = fopen(p.c_str(), "rb"); std::string s;
    if (!f) { printf("FAIL missing %s\n", n); fails++; return s; }
    char b[4096]; size_t k; while ((k = fread(b, 1, sizeof b, f)) > 0) s.append(b, k); fclose(f); return s;
}
typedef bool (*pfn)(const char *, size_t, ar_snap_t *);
static bool run(const std::string &s, int which, ar_snap_t *o) {         // exact-size heap copy, no NUL
    char *b = (char *)malloc(s.size() ? s.size() : 1); memcpy(b, s.data(), s.size()); bool r = false;
    if (which == 0) r = ar_parse_nws(b, s.size(), o);
    if (which == 1) r = ar_parse_usgs(b, s.size(), 38.6, -121.5, o);
    if (which == 2) r = ar_parse_fires(b, s.size(), 38.6, -121.5, o);
    if (which == 3) r = ar_parse_kp(b, s.size(), o);
    free(b); return r;
}
int main() {
    static ar_snap_t s; memset(&s, 0, sizeof s);
    CHECK(run(load("nws_alerts.json"), 0, &s) && s.al_n == 3, "nws %d", s.al_n);
    CHECK(!strcmp(s.al[0].event, "Flood Warning") && s.al[0].sev == AR_SEV_SEVERE, "worst first: %s", s.al[0].event);
    CHECK(!strcmp(s.al[1].event, "Wind Advisory") && s.al[1].ends == 1797559200, "ends %lld", (long long)s.al[1].ends);
    CHECK(s.al[0].ends == 1797595200, "expires fallback %lld", (long long)s.al[0].ends);
    CHECK(!strchr(s.al[2].headline, '\n') && !strchr(s.al[2].headline, 7), "control chars cleaned: %s", s.al[2].headline);
    CHECK(run(load("usgs_quakes.json"), 1, &s) && s.q_n == 2, "quakes %d", s.q_n);
    CHECK(fabsf(s.q[0].mag - 2.33f) < 0.01f && s.q[0].t == 1797499456 && s.q[0].km > 100 && s.q[0].km < 130, "q0 %f %f", s.q[0].mag, s.q[0].km);
    CHECK(run(load("wfigs_fires.json"), 2, &s) && s.f_n == 2, "fires %d", s.f_n);
    CHECK(!strcmp(s.f[0].name, "Big Fire") && s.f[0].pct == -1 && s.f[1].pct == 80, "fires order %s", s.f[0].name);
    CHECK(run(load("swpc_kp.json"), 3, &s) && fabsf(s.kp - 1.33f) < 0.01f && fabsf(s.kp_max24 - 3.67f) < 0.01f, "kp %f max %f", s.kp, s.kp_max24);
    CHECK(ar_g(5.0f) == 1 && ar_g(4.9f) == 0 && ar_g(9) == 5, "G scale");
    CHECK(ar_round1(38.6347) == 38.6 && ar_round1(-121.4949) == -121.5, "rounding");
    // hostile: not JSON, wrong types, deep nesting, empty
    const char *bad[] = { "", "{", "[]", "{\"features\":{}}", "null", "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[1]]]]" };
    for (int w = 0; w < 4; w++) for (const char *b : bad) { ar_snap_t t; memset(&t, 0, sizeof t); bool r = run(b, w, &t);
        CHECK(!r || (w != 3 && t.al_n == 0 && t.q_n == 0 && t.f_n == 0), "accepted junk %d '%.20s'", w, b); }
    // random mutations of the real samples never crash
    std::string src[4] = { load("nws_alerts.json"), load("usgs_quakes.json"), load("wfigs_fires.json"), load("swpc_kp.json") };
    srand(9);
    for (int i = 0; i < 8000; i++) {
        int w = i % 4; std::string m = src[w];
        for (int k = 0; k < 1 + rand() % 6; k++) m[rand() % m.size()] = (char)(rand() % 256);
        if (rand() % 4 == 0) m.resize(rand() % m.size());
        ar_snap_t t; memset(&t, 0, sizeof t); run(m, w, &t);
        CHECK(t.al_n <= AR_N && t.q_n <= AR_N && t.f_n <= AR_N, "bounds");
    }
    // HF conditions (hamqsl): NUL-terminated copy, as the device's buffer is
    {
        std::string x = load("hamqsl.xml"); ar_snap_t t; memset(&t, 0, sizeof t);
        CHECK(ar_parse_hf(x.c_str(), x.size(), &t) && t.sfi == 89 && t.ssn == 30 && t.a_idx == 7 && t.k_idx == 1, "hf numbers %d %d %d %d", t.sfi, t.ssn, t.a_idx, t.k_idx);
        CHECK(!strcmp(t.xray, "B2.8") && !strcmp(t.geomag, "VR QUIET") && !strcmp(t.noise, "S0-S1"), "hf text '%s' '%s' '%s'", t.xray, t.geomag, t.noise);
        CHECK(t.day[0] == 2 && t.day[1] == 2 && t.day[2] == 1 && t.day[3] == 1 && t.night[0] == 3 && t.night[1] == 2 && t.night[3] == 1, "hf bands");
        const char *bad2[] = {"", "<solardata>", "<solardata><solarflux>99999</solarflux></solardata>", "<solardata><solarflux>"};
        for (const char *b : bad2) { ar_snap_t u; memset(&u, 0, sizeof u); CHECK(!ar_parse_hf(b, strlen(b), &u), "hf junk '%s'", b); }
        srand(11);
        for (int i = 0; i < 4000; i++) {
            std::string m = x; for (int k = 0; k < 1 + rand() % 8; k++) m[rand() % m.size()] = (char)(1 + rand() % 255);
            if (rand() % 4 == 0) m.resize(rand() % m.size());
            ar_snap_t u; memset(&u, 0, sizeof u); ar_parse_hf(m.c_str(), m.size(), &u);
            CHECK(strlen(u.xray) < sizeof u.xray && strlen(u.geomag) < sizeof u.geomag, "hf bounds");
        }
    }
    // Maidenhead grid: Orangevale-ish CM98jq; known points
    { char g[7];
      CHECK(ar_grid(38.6785, -121.2258, g) && !strcmp(g, "CM98jq"), "grid %s", g);
      CHECK(ar_grid(0, 0, g) && !strcmp(g, "JJ00aa"), "grid0 %s", g);
      CHECK(ar_grid(51.4769, -0.0005, g) && !strcmp(g, "IO91xl"), "greenwich %s", g);
      CHECK(ar_grid(90, 180, g) && !strcmp(g, "RR99xx"), "corner %s", g);
      CHECK(!ar_grid(NAN, 0, g) && !ar_grid(91, 0, g), "grid bad"); }
    if (fails) { printf("area_test: %d failure(s)\n", fails); return 1; }
    printf("area_test: all passed\n"); return 0;
}
