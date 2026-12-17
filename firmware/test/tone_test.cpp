// Host tests (ASan/UBSan) for the RTTTL tone parser and the editor's generator.
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include "../main/tone_rtttl.h"
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
// parse from an exact-size heap copy with no NUL, so ASan sees any read past the length
static int P(const std::string &s, hx_note_t *o, int max = HX_TONE_NOTES, char *nm = NULL) {
    char *b = (char *)malloc(s.size() ? s.size() : 1); memcpy(b, s.data(), s.size());
    int r = hx_rtttl_parse(b, s.size(), nm, 17, o, max); free(b); return r;
}
int main() {
    hx_note_t o[HX_TONE_NOTES]; char nm[17];
    CHECK(P("Chirp:d=16,o=6,b=200:b5,e6", o, HX_TONE_NOTES, nm) == 2, "chirp");
    CHECK(!strcmp(nm, "Chirp") && o[0].hz == 988 && o[1].hz == 1319 && o[0].ms == 75, "chirp values %u %u %u", o[0].hz, o[1].hz, o[0].ms);
    CHECK(P("x:d=4,o=5,b=60:a", o) == 1 && o[0].hz == 880 && o[0].ms == 1000, "A4 quarter at 60");
    CHECK(P("x:d=4,o=5,b=60:a4", o) == 1 && o[0].hz == 440, "explicit octave");
    CHECK(P("x:d=4,o=5,b=120:8p,c#,4d.,d.", o) == 4 && o[0].hz == 0 && o[0].ms == 250 && o[1].hz == 554 && o[2].ms == 750 && o[3].ms == 750, "rest, sharp, dots");
    CHECK(P("x::c", o) == 1, "empty defaults");
    { int r = P(" x : d=8 , o=5 , b=100 : c , e", o); CHECK(r == -1 || r == 2, "spaces: %d", r); }
    const char *bad[] = { "", "nocolon", "x:d=3:c", "x:o=2:c", "x:b=10:c", "x:b=901:c", "x:q=1:c", "x:d=4", "x:d=4:", "x:d=4:z",
                          "x:d=4:p#", "x:d=4:c9", "x:d=4:7c", "x:d=4:c,,", "x:d=4:cc", "x:d=1,b=25:c,c,c", "averyveryverylongname:d=4:c",
                          "x:d=4:c#5#", "x:d=4,o=5,b=63:c5:", "x:d=4:99999999999c" };
    for (const char *b : bad) { int r = P(b, o); CHECK(r == -1 || (strcmp(b, "x:d=4:c,,") == 0 && r == 1), "accepted bad \"%s\" (%d)", b, r); }
    // too many notes / too long / max out
    std::string many = "x:d=32,o=5,b=200:"; for (int i = 0; i < 33; i++) many += i ? ",c" : "c";
    CHECK(P(many, o) == -1, "33 notes");
    CHECK(P("x:d=8:c,c,c", o, 2) == -1, "max respected");
    std::string longs = "x:d=32,o=5,b=900:"; while (longs.size() <= HX_TONE_LEN) longs += "c,";
    CHECK(P(longs, o) == -1, "over 160 chars");
    CHECK(P("x:d=1,o=5,b=25:c", o) == -1, "a 9.6 s note is over 4 s");
    CHECK(hx_rtttl_parse(NULL, 5, NULL, 0, o, 4) == -1 && hx_rtttl_parse("x::c", 4, NULL, 0, NULL, 4) == -1, "nulls");
    // random bytes never crash
    srand(1);
    for (int t = 0; t < 20000; t++) {
        std::string s = "x:d=8,o=5,b=120:"; int n = rand() % 40;
        for (int i = 0; i < n; i++) s += "abcdefgph#.,0123456789: =dob"[rand() % 28];
        if (t % 3 == 0) for (auto &ch : s) if (rand() % 10 == 0) ch = (char)(rand() % 256);
        int r = P(s, o);
        CHECK(r == -1 || (r >= 1 && r <= HX_TONE_NOTES), "range");
        int tot = 0; for (int i = 0; r > 0 && i < r; i++) { tot += o[i].ms; CHECK(o[i].hz == 0 || (o[i].hz >= 100 && o[i].hz <= 8000), "hz %u", o[i].hz); }
        CHECK(tot <= HX_TONE_MS, "total");
    }
    // editor round trip
    int8_t st[HX_ED_STEPS] = { 0, 2, 4, -1, 7, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 }, back[HX_ED_STEPS];
    char out[HX_TONE_LEN + 1];
    CHECK(hx_rtttl_make("My Tone!", 160, st, out, sizeof out) && !strcmp(out, "My Tone:d=8,o=5,b=160:c,e,g,p,c6"), "make: %s", out);
    int n = P(out, o);
    CHECK(n == 5 && hx_rtttl_to_steps(o, n, back) && !memcmp(st, back, sizeof st) && hx_rtttl_bpm(o[0].ms) == 160, "round trip");
    int8_t full[HX_ED_STEPS]; for (int i = 0; i < HX_ED_STEPS; i++) full[i] = (int8_t)(i % 8);
    CHECK(hx_rtttl_make("abcdefghijklmnopqrstuvwxyz", 900, full, out, sizeof out) && P(out, o) == 16, "16 steps at max tempo: %s", out);
    int8_t none[HX_ED_STEPS]; memset(none, -1, sizeof none);
    CHECK(!hx_rtttl_make("x", 120, none, out, sizeof out) && !out[0], "empty");
    CHECK(!hx_rtttl_make("x", 120, st, out, 10) && !out[0], "small buffer");
    CHECK(P("x:d=4,o=5,b=120:c,8e", o) == 2 && !hx_rtttl_to_steps(o, 2, back), "mixed lengths are not editor tones");
    if (fails) { printf("tone_test: %d failure(s)\n", fails); return 1; }
    printf("tone_test: all passed\n"); return 0;
}
