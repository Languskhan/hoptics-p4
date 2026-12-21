// Hoptics Chasqui message format and team codes (main/chq_fmt.h, the same file as hoptics-mc hoptics/ui/chq_fmt.h)
#include <string>
#include <vector>
#include "../main/chq_fmt.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
int main() {
    char b[160]; chq_msg_t m;
    chq_make_pos(b, sizeof b, 38.678512, -121.225801, ST_MOVE); CHECK(!strcmp(b, "^P 38.67851,-121.22580 MOVE"));
    CHECK(chq_parse(b, &m) && m.type == CQ_POS && m.st == ST_MOVE && fabs(m.lat - 38.67851) < 1e-9 && fabs(m.lon + 121.2258) < 1e-9);
    chq_make_stat(b, sizeof b, ST_RALLY, "at the trailhead"); CHECK(chq_parse(b, &m) && m.type == CQ_STAT && m.st == ST_RALLY && !strcmp(m.note, "at the trailhead"));
    chq_make_help(b, sizeof b, false, 0, 0, "twisted ankle"); CHECK(!strcmp(b, "^H - twisted ankle") && chq_parse(b, &m) && m.type == CQ_HELP && !m.has_pos);
    chq_make_help(b, sizeof b, true, 38.7, -121.1, ""); CHECK(chq_parse(b, &m) && m.has_pos && m.st == ST_HELP);
    chq_make_roll(b, sizeof b, 42); CHECK(chq_parse(b, &m) && m.type == CQ_ROLL && m.seq == 42);
    chq_make_ans(b, sizeof b, 42, ST_OK, true, 38.6, -121.3); CHECK(chq_parse(b, &m) && m.type == CQ_ANS && m.seq == 42 && m.has_pos);
    chq_make_ans(b, sizeof b, 7, ST_OUT, false, 0, 0); CHECK(chq_parse(b, &m) && m.type == CQ_ANS && !m.has_pos && m.st == ST_OUT);
    chq_make_mark(b, sizeof b, "a1z", MK_WATER, 38.5, -121.5, "Spring by the oak"); CHECK(chq_parse(b, &m) && m.type == CQ_MARK && m.kind == MK_WATER && !strcmp(m.id, "a1z") && !strcmp(m.note, "Spring by the oak"));
    chq_make_unmark(b, sizeof b, "a1z"); CHECK(chq_parse(b, &m) && m.type == CQ_UNMARK && !strcmp(m.id, "a1z"));
    chq_make_report(b, sizeof b, RP_NEED, "2 cases of water at CP"); CHECK(chq_parse(b, &m) && m.type == CQ_REPORT && m.kind == RP_NEED);
    const char *bad[] = {"hello", "^P", "^P 38.6,-121.2", "^P 38.6,-121.2 FINE", "^P 38.6,-121.2  OK", "^P 38.6, -121.2 OK", "^P 38.6,-121.2 OK x",
        "^P 1e1,2 OK", "^P 95,10 OK", "^P 38.6,-190 OK", "^P 0,0 OK", "^P 38.123456,-121.2 OK", "^P 38.,-121 OK", "^P .5,1 OK", "^P 38-1,2 OK", "^P 3888,2 OK",
        "^R 0", "^R 1000", "^R 12 ,x", "^R 12 a,,b", "^R -1", "^A 5", "^A 5 OK 38", "^M A1Z WATER 38.5,-121.5", "^M ab WATER 38.5,-121.5", "^M abc BOMB 38.5,-121.5",
        "^M abc DEL x", "^T SPOT", "^T PARTY hello", "^X 1", "^Pq", "^S", "^S GOOD", "^H", "^H 38.5"};
    for (const char *s : bad) { bool r = chq_parse(s, &m); if (r) printf("  accepted: %s\n", s); CHECK(!r); }
    CHECK(chq_parse("^S OK a\x01" "b\xC3", &m) && !strcmp(m.note, "a b"));
    {   // a cut 4-byte character at the very end: nothing past the NUL is read (ASan)
        char *t = (char *)malloc(3); t[0] = 'a'; t[1] = (char)0xF0; t[2] = 0; char o[8]; chq_clean(t, o, sizeof o); CHECK(!strcmp(o, "a")); free(t);
    }            // control char, cut UTF-8
    std::string longnote = "^S OK " + std::string(120, 'x'); CHECK(chq_parse(longnote.c_str(), &m) && strlen(m.note) == CHQ_NOTE - 1);
    // team codes
    uint8_t k[16], k2[16]; char code[34];
    srand(11);
    for (int r = 0; r < 3000; r++) {
        for (int i = 0; i < 16; i++) k[i] = (uint8_t)rand();
        chq_code_make(k, code); CHECK(strlen(code) == 32);
        CHECK(chq_code_parse(code, k2) && !memcmp(k, k2, 16));
        std::string lo = code; for (auto &c : lo) c = (char)tolower(c); CHECK(chq_code_parse(lo.c_str(), k2) && !memcmp(k, k2, 16));
    }
    CHECK(!chq_code_parse("ABCD", k2)); code[31] = code[31] == '0' ? '1' : '0';
    memset(k, 0, 16); chq_code_make(k, code); CHECK(!strcmp(code, "0000-0000-0000-0000-0000-0000-00"));
    CHECK(!chq_code_parse("0000-0000-0000-0000-0000-0000-01", k2));                    // spare bits set
    CHECK(!chq_code_parse("0000-0000-0000-0000-0000-0000-0U", k2));
    // ^L: the team's names for its status buttons; S1-S3 are statuses like any other
    CHECK(chq_parse("^S S2", &m) && m.st == ST_S2);
    CHECK(chq_parse("^A 4 S3 1.5,2.5", &m) && m.st == ST_S3);
    CHECK(chq_parse("^L SAFE|EN ROUTE|AT CP|OUT|STAGING||RTB", &m) && m.type == CQ_LABELS && !strcmp(m.labels[1], "EN ROUTE") && !m.labels[5][0] && !strcmp(m.labels[6], "RTB"));
    CHECK(!strcmp(chq_st_name(m.labels, ST_MOVE), "EN ROUTE") && !strcmp(chq_st_name(m.labels, ST_HELP), "HELP") && !strcmp(chq_st_name(m.labels, ST_S2), "S2"));
    CHECK(!strcmp(chq_st_name(NULL, ST_S1), "S1") && !strcmp(chq_st_name(m.labels, 99), "?"));
    { char o[120]; chq_make_labels(o, sizeof o, m.labels); CHECK(!strcmp(o, "^L SAFE|EN ROUTE|AT CP|OUT|STAGING||RTB"));
      char d[160]; chq_describe(&m, d, sizeof d); CHECK(!strcmp(d, "[Chasqui] Status buttons: OK=SAFE MOVE=EN ROUTE RALLY=AT CP OUT=OUT S1=STAGING S3=RTB")); }
    CHECK(chq_parse("^L ||||||", &m) && m.type == CQ_LABELS && !m.labels[0][0]);
    CHECK(!chq_parse("^L a|b|c|d|e|f", &m));                // 6 names
    CHECK(!chq_parse("^L a|b|c|d|e|f|g|h", &m));            // 8
    CHECK(!chq_parse("^L ABCDEFGHIJK|b|c|d|e|f|g", &m));     // 11 characters
    CHECK(!chq_parse("^L  A|b|c|d|e|f|g", &m) && !chq_parse("^L A |b|c|d|e|f|g", &m)); // spaces at the ends
    CHECK(!chq_parse("^L A\x01|b|c|d|e|f|g", &m) && !chq_parse("^L \xC3\xA9|b|c|d|e|f|g", &m)); // control, non-ASCII
    CHECK(!chq_parse("^L ", &m) && !chq_parse("^L", &m));
    // v2: quick reports, the team's list of them, ACK / ENRT / HEARD, and a roll call again by name
    {
        char o[200], d[200];
        chq_make_quick(o, sizeof o, "WATER", true, 38.70012, -121.1855, "Need water"); CHECK(!strcmp(o, "^Q WATER 38.70012,-121.18550 Need water"));
        CHECK(chq_parse(o, &m) && m.type == CQ_QUICK && !strcmp(m.key, "WATER") && m.has_pos && !strcmp(m.note, "Need water"));
        chq_describe(&m, d, sizeof d); CHECK(!strcmp(d, "[Chasqui] Need water at 38.70012,-121.18550"));
        CHECK(chq_parse("^Q MED -", &m) && m.type == CQ_QUICK && !m.has_pos && !m.note[0]);
        chq_describe(&m, d, sizeof d); CHECK(!strcmp(d, "[Chasqui] MED"));
        CHECK(chq_parse("^Q HAZ 38.5,-121.5 a\x01b way too long for the button text", &m) && strlen(m.note) == CHQ_QTEXT);
        const char *qbad[] = {"^Q", "^Q WATER", "^Q water 38.5,-121.5", "^Q TOOLONGKEY 38.5,-121.5", "^Q W-1 38.5,-121.5", "^Q WATER 38.5", "^Q  WATER -",
                              "^K", "^K ACK", "^K ACK ", "^K OK Diego", "^K ack Diego", "^K  ACK Diego",
                              "^U", "^U 1/8", "^U 1/8 ", "^U 0/8 A=b", "^U 9/9 A=b", "^U 3/2 A=b", "^U 1/2 A=b|B=c|C=d", "^U 1/8 A", "^U 1/8 =b", "^U 1/8 A=",
                              "^U 1/8 a=b", "^U 1/8 A=b|", "^U 1/8 A= b", "^U 1/8 A=b ", "^U 1/8 A=\xC3\xA9", "^U 1/8 A=b=c", "^U 1/8 ABCDEFGHI=b",
                              "^U 1/8 A=1234567890123456789", "^U 1/8A=b", "^U 1/8  A=b"};
        for (const char *t : qbad) { bool r = chq_parse(t, &m); if (r) printf("  accepted: %s\n", t); CHECK(!r); }
        chq_make_know(o, sizeof o, KW_ACK, "Diego Ruiz"); CHECK(!strcmp(o, "^K ACK Diego Ruiz"));
        CHECK(chq_parse(o, &m) && m.type == CQ_KNOW && m.kind == KW_ACK && !strcmp(m.names, "Diego Ruiz"));
        chq_describe(&m, d, sizeof d); CHECK(!strcmp(d, "[Chasqui] Command post has Diego Ruiz's call for help"));
        CHECK(chq_parse("^K ENRT Kai", &m) && m.kind == KW_ENRT && chq_parse("^K HEARD Mia", &m) && m.kind == KW_HEARD);
        std::string longname = "^K ACK " + std::string(60, 'n'); CHECK(chq_parse(longname.c_str(), &m) && strlen(m.names) == 31);
        // the list, in parts that each fit in a message
        chq_quick_t q[CHQ_QUICKS]; memcpy(q, CHQ_QDEF, sizeof q);
        int parts = 0; chq_quick_t got[CHQ_QUICKS] = {}; int total = 0;
        for (int part = 0; part < 4; part++) {
            int k = chq_make_qlist(o, sizeof o, q, CHQ_QUICKS, part); if (!k) break;
            parts++; CHECK(k < 140 && (int)strlen(o) == k);
            CHECK(chq_parse(o, &m) && m.type == CQ_QLIST && m.qtotal == CHQ_QUICKS);
            for (int i = 0; i < m.qn; i++) got[m.qfirst - 1 + i] = m.quick[i];
            total = m.qtotal;
        }
        CHECK(parts >= 1 && total == CHQ_QUICKS && !memcmp(got, q, sizeof q));
        for (int i = 0; i < CHQ_QUICKS; i++) { snprintf(q[i].key, sizeof q[i].key, "KEY%05d", i); memset(q[i].text, 'x', CHQ_QTEXT); q[i].text[CHQ_QTEXT] = 0; }
        parts = 0; memset(got, 0, sizeof got);
        for (int part = 0; part < 8; part++) {
            int k = chq_make_qlist(o, sizeof o, q, CHQ_QUICKS, part); if (!k) break;
            parts++; CHECK(k < 140 && chq_parse(o, &m) && m.type == CQ_QLIST);
            for (int i = 0; i < m.qn; i++) got[m.qfirst - 1 + i] = m.quick[i];
        }
        CHECK(parts == 2 && !memcmp(got, q, sizeof q));                                // the longest list takes two
        CHECK(chq_make_qlist(o, sizeof o, q, 0, 0) == 0 && chq_make_qlist(o, sizeof o, q, 9, 0) == 0);
        CHECK(chq_parse("^U 2/3 B=two|C=three", &m) && m.qfirst == 2 && m.qtotal == 3 && m.qn == 2 && !strcmp(m.quick[1].text, "three"));
        chq_describe(&m, d, sizeof d); CHECK(!strcmp(d, "[Chasqui] Quick reports 2-3 of 3: two three"));
        // roll call again, by name
        const char *nm[] = {"Kai", "Lena Ruiz", "no,comma", "Mia"}; int done = 0;
        chq_make_reroll(o, sizeof o, 12, nm, 4, &done); CHECK(!strcmp(o, "^R 12 Kai,Lena Ruiz,Mia") && done == 3);
        CHECK(chq_parse(o, &m) && m.type == CQ_ROLL && m.seq == 12 && !strcmp(m.names, "Kai,Lena Ruiz,Mia"));
        CHECK(chq_named(m.names, "Lena Ruiz") && chq_named(m.names, "Mia") && !chq_named(m.names, "Lena") && !chq_named(m.names, "Ki") && !chq_named(m.names, ""));
        chq_describe(&m, d, sizeof d); CHECK(!strcmp(d, "[Chasqui] Roll call #12 again, for Kai,Lena Ruiz,Mia"));
        CHECK(chq_parse("^R 12", &m) && !m.names[0] && chq_named(m.names, "anyone"));
        chq_describe(&m, d, sizeof d); CHECK(!strcmp(d, "[Chasqui] Roll call #12: answer with your status"));
        chq_make_reroll(o, sizeof o, 5, nm, 0, &done); CHECK(!strcmp(o, "^R 5") && done == 0);
        std::vector<std::string> many; std::vector<const char *> mp;
        for (int i = 0; i < 24; i++) many.push_back("Runner number " + std::to_string(i));
        for (auto &x : many) mp.push_back(x.c_str());
        chq_make_reroll(o, sizeof o, 999, mp.data(), 24, &done); CHECK(strlen(o) <= 130 && done > 0 && done < 24 && chq_parse(o, &m) && m.type == CQ_ROLL);
    }
    srand(4);
    for (int r = 0; r < 200000; r++) {                                                  // junk never crashes (ASan)
        char j[160]; int n = rand() % 159; for (int i = 0; i < n; i++) j[i] = (char)(rand() % 256 ?: 1); j[n] = 0;
        if (n > 2 && rand() % 2) { j[0] = '^'; j[1] = "PSHRAMTXLQUK"[rand() % 12]; j[2] = ' '; }
        if (chq_parse(j, &m)) { CHECK(m.type != CQ_NONE); CHECK(strlen(m.note) < sizeof m.note); char d[160]; chq_describe(&m, d, sizeof d); CHECK(strlen(d) < sizeof d); }
    }
    printf(fails ? "chasqui: %d FAILED\n" : "chasqui: all passed\n", fails);
    return fails != 0;
}
