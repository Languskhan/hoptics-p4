// Hoptics Chasqui v2: team messages on a private MeshCore channel. Header-only (host tests use it too).
//
// Each message is one short line of plain text, so a member on a stock MeshCore app can read it and even type
// one. MeshCore adds the sender's name. Grammar (fields separated by one space; ^ starts every message):
//   ^P <lat>,<lon> <ST>                 position + status
//   ^S <ST> [note]                      status only
//   ^H <lat>,<lon>|- [note]             needs help (where, if known)
//   ^R <seq>                            roll call, from the command post (seq 1..999)
//   ^A <seq> <ST> [<lat>,<lon>]         answer to roll call <seq>
//   ^M <id> <KIND> <lat>,<lon> [label]  marker added or moved (id: 3 of 0-9 a-z, the sender's own)
//   ^M <id> DEL                         marker removed
//   ^T <REPORT> <text>                  short report
//   ^L <name>|<name>|...                the command post names the status buttons (7 slots, see CHQ_LABEL_ST)
// v2 (radios on v1 show these as plain chat lines, and keep working):
//   ^Q <KEY> <lat>,<lon>|- [text]       quick report, one tap: KEY is 1-8 of A-Z 0-9, text the button's words
//   ^U <first>/<total> KEY=text|...     the command post sets the team's quick reports (total 1..8, sent in parts)
//   ^K <ACK|ENRT|HEARD> <name>          about a teammate: ACK the command post has their call for help, ENRT the
//                                       sender is on the way to them, HEARD the command post hears a new runner
//   ^R <seq> <name>,<name>,...          the same roll call again, for the runners named (who haven't answered)
// ST: OK MOVE RALLY HELP OUT   KIND: RALLY HAZ WATER MED CP NOTE   REPORT: SPOT WELFARE NEED
// lat/lon: decimal degrees, up to 5 decimals (about 1 m). Notes and labels: printable text, cut to fit.
// Anything that doesn't parse exactly is treated as ordinary chat.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#define CHQ_NOTE 48
enum { CQ_NONE = 0, CQ_POS, CQ_STAT, CQ_HELP, CQ_ROLL, CQ_ANS, CQ_MARK, CQ_UNMARK, CQ_REPORT, CQ_LABELS, CQ_QUICK, CQ_QLIST, CQ_KNOW };
enum { ST_OK = 0, ST_MOVE, ST_RALLY, ST_HELP, ST_OUT, ST_S1, ST_S2, ST_S3, ST_N };
enum { MK_RALLY = 0, MK_HAZ, MK_WATER, MK_MED, MK_CP, MK_NOTE, MK_N };
enum { RP_SPOT = 0, RP_WELFARE, RP_NEED, RP_N };
static const char *const CHQ_ST[ST_N] = {"OK", "MOVE", "RALLY", "HELP", "OUT", "S1", "S2", "S3"};
// The command post can name the status buttons for its team (^L): the 7 slots other than HELP, in this order. Only
// the name shown changes; the word on the air stays the token above, so every radio agrees on what was sent.
// A name is 0-10 characters of printable ASCII, no '|', no space at either end. Empty: the token shows (S1-S3: hidden)
#define CHQ_LABEL 10
#define CHQ_LABELS 7
static const uint8_t CHQ_LABEL_ST[CHQ_LABELS] = {ST_OK, ST_MOVE, ST_RALLY, ST_OUT, ST_S1, ST_S2, ST_S3};
static const char *const CHQ_MK[MK_N] = {"RALLY", "HAZ", "WATER", "MED", "CP", "NOTE"};
static const char *const CHQ_RP[RP_N] = {"SPOT", "WELFARE", "NEED"};
enum { KW_ACK = 0, KW_ENRT, KW_HEARD, KW_N };
static const char *const CHQ_KW[KW_N] = {"ACK", "ENRT", "HEARD"};
// Quick reports (^Q): the team's list comes from the command post (^U); until then every radio offers this one.
// KEY: 1-8 of A-Z 0-9. text: 1-18 characters of printable ASCII, no '|', no space at either end.
#define CHQ_QKEY 8
#define CHQ_QTEXT 18
#define CHQ_QUICKS 8
typedef struct { char key[CHQ_QKEY + 1], text[CHQ_QTEXT + 1]; } chq_quick_t;
static const chq_quick_t CHQ_QDEF[CHQ_QUICKS] = {{"HERE", "I'm here"}, {"CP", "At checkpoint"}, {"WATER", "Need water"}, {"MED", "Need medic"},
                                                 {"HAZ", "Hazard here"}, {"CLEAR", "All clear"}, {"LATE", "Running late"}, {"RTB", "Heading back"}};
#define CHQ_NAMES 112   // ^R's list of names (re-ping) and ^K's name

typedef struct {
    uint8_t type, st, kind;
    bool has_pos;
    double lat, lon;
    uint16_t seq;
    char id[4];
    char note[CHQ_NOTE + 32];      // report text may be longer than a note
    char labels[CHQ_LABELS][CHQ_LABEL + 1]; // ^L: the status buttons' names, in CHQ_LABEL_ST order
    char key[CHQ_QKEY + 1];        // ^Q: the report's key
    char names[CHQ_NAMES];         // ^R: the runners asked again ("" = everyone); ^K: the teammate it is about
    chq_quick_t quick[CHQ_QUICKS]; // ^U: this part's entries, quick[0] is entry <first>
    uint8_t qfirst, qtotal, qn;    // ^U: where this part goes (1-based), the list's length, entries in this part
} chq_msg_t;

// a status's name to show: the team's name for it when the command post gave one, else its token
static inline const char *chq_st_name(const char (*labels)[CHQ_LABEL + 1], int st) {
    if (st < 0 || st >= ST_N) return "?";
    for (int i = 0; labels && i < CHQ_LABELS; i++) if (CHQ_LABEL_ST[i] == st && labels[i][0]) return labels[i];
    return CHQ_ST[st];
}

static inline int chq_word(const char *s, const char *const *tab, int n) {
    for (int i = 0; i < n; i++) if (!strcmp(s, tab[i])) return i;
    return -1;
}
// "38.67851,-121.22580" -> true. No exponents, no spaces, at most 5 decimals, real coordinates, not 0,0.
static inline bool chq_parse_ll(const char *s, double *la, double *lo) {
    const char *c = strchr(s, ',');
    if (!c || c == s || !c[1] || strlen(s) > 24) return false;
    for (const char *p = s; *p; p++) if (!((*p >= '0' && *p <= '9') || *p == '-' || *p == '.' || *p == ',')) return false;
    for (int part = 0; part < 2; part++) {                    // each part: -?digits(.digits{1,5})?
        const char *p = part ? c + 1 : s, *end = part ? s + strlen(s) : c;
        if (p < end && *p == '-') p++;
        int d = 0, f = -1;
        for (; p < end; p++) { if (*p == '.') { if (f >= 0) return false; f = 0; } else if (*p == '-' || *p == ',') return false; else if (f >= 0) f++; else d++; }
        if (d < 1 || d > 3 || f == 0 || f > 5) return false;
    }
    *la = strtod(s, NULL); *lo = strtod(c + 1, NULL);
    return isfinite(*la) && isfinite(*lo) && *la >= -90 && *la <= 90 && *lo >= -180 && *lo <= 180 && (fabs(*la) > 1e-6 || fabs(*lo) > 1e-6);
}
// printable ASCII and whole UTF-8 characters only; control characters become spaces; cut to n-1 bytes on a boundary
static inline void chq_clean(const char *src, char *out, size_t n) {
    size_t i = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && i + 1 < n; ) {
        int len = *p < 0x80 ? 1 : (*p & 0xE0) == 0xC0 ? 2 : (*p & 0xF0) == 0xE0 ? 3 : (*p & 0xF8) == 0xF0 ? 4 : 0;
        if (!len) { p++; continue; }                                         // stray continuation byte: dropped
        bool ok = true; for (int k = 1; k < len; k++) if ((p[k] & 0xC0) != 0x80) { ok = false; break; }   // stops at the NUL
        if (!ok) { p++; continue; }
        if ((size_t)len > n - 1 - i) break;
        if (len == 1) out[i++] = *p < 0x20 || *p == 0x7F ? ' ' : (char)*p;
        else { memcpy(out + i, p, len); i += len; }
        p += len;
    }
    out[i] = 0;
}
static inline bool chq_id_ok(const char *s) {
    if (strlen(s) != 3) return false;
    for (int i = 0; i < 3; i++) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'z'))) return false;
    return true;
}
static inline bool chq_key_ok(const char *s) {
    size_t n = strlen(s);
    if (n < 1 || n > CHQ_QKEY) return false;
    for (size_t i = 0; i < n; i++) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'A' && s[i] <= 'Z'))) return false;
    return true;
}
// a quick report's words (as ^U and ^L want them): 1..CHQ_QTEXT printable ASCII, no '|' or '=', no space at either end
static inline bool chq_qtext_ok(const char *s) {
    size_t n = strlen(s);
    if (n < 1 || n > CHQ_QTEXT || s[0] == ' ' || s[n - 1] == ' ') return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20 || (unsigned char)s[i] > 0x7E || s[i] == '|' || s[i] == '=') return false;
    return true;
}
// is name one of a ^R's comma-separated names? ("" asks everyone)
static inline bool chq_named(const char *names, const char *name) {
    if (!names[0]) return true;
    size_t n = strlen(name);
    for (const char *p = names;;) {
        const char *c = strchr(p, ',');
        size_t len = c ? (size_t)(c - p) : strlen(p);
        if (len == n && n && !strncmp(p, name, n)) return true;
        if (!c) return false;
        p = c + 1;
    }
}

// text = a channel message body (without "Name: "). false = not Chasqui (show it as chat).
static inline bool chq_parse(const char *text, chq_msg_t *m) {
    memset(m, 0, sizeof *m);
    if (!text || text[0] != '^' || !text[1] || text[2] != ' ' || strlen(text) > 150) return false;
    char b[152]; strncpy(b, text + 3, sizeof b - 1); b[sizeof b - 1] = 0;
    if (text[1] == 'L') {                                                 // ^L name|name|name|name|name|name|name
        int f = 0, len = 0;
        for (const char *q = b;; q++) {
            if (*q == '|' || !*q) {
                if (len && (m->labels[f][0] == ' ' || m->labels[f][len - 1] == ' ')) return false;
                m->labels[f][len] = 0;
                if (!*q) break;
                if (++f >= CHQ_LABELS) return false;
                len = 0;
            } else if ((unsigned char)*q < 0x20 || (unsigned char)*q > 0x7E || len >= CHQ_LABEL) return false;
            else m->labels[f][len++] = *q;
        }
        if (f != CHQ_LABELS - 1) { memset(m, 0, sizeof *m); return false; }
        m->type = CQ_LABELS; return true;
    }
    if (text[1] == 'U') {                                                 // ^U 1/8 KEY=text|KEY=text|...
        int a = 0, t = 0; const char *q = b;
        if (*q < '1' || *q > '8' || q[1] != '/' || q[2] < '1' || q[2] > '8' || q[3] != ' ') return false;
        a = *q - '0'; t = q[2] - '0'; q += 4;
        if (a > t || !*q) return false;
        for (int i = 0;; i++) {
            const char *end = strchr(q, '|'), *eq = strchr(q, '=');
            size_t len = end ? (size_t)(end - q) : strlen(q);
            if (!eq || eq >= q + len || i >= CHQ_QUICKS || a + i > t) { memset(m, 0, sizeof *m); return false; }
            size_t kl = (size_t)(eq - q), tl = len - kl - 1;
            if (kl < 1 || kl > CHQ_QKEY || tl < 1 || tl > CHQ_QTEXT) { memset(m, 0, sizeof *m); return false; }
            memcpy(m->quick[i].key, q, kl); m->quick[i].key[kl] = 0;
            memcpy(m->quick[i].text, eq + 1, tl); m->quick[i].text[tl] = 0;
            if (!chq_key_ok(m->quick[i].key) || !chq_qtext_ok(m->quick[i].text)) { memset(m, 0, sizeof *m); return false; }
            m->qn = (uint8_t)(i + 1);
            if (!end) break;
            q = end + 1;
        }
        m->qfirst = (uint8_t)a; m->qtotal = (uint8_t)t; m->type = CQ_QLIST; return true;
    }
    // split into at most 4 leading words; the rest (note/label/text) stays whole
    char *w[4] = {0}; char *rest = NULL; char *p = b; int nw = 0;
    int want = text[1] == 'P' ? 2 : text[1] == 'S' ? 1 : text[1] == 'H' ? 1 : text[1] == 'R' ? 1 : text[1] == 'A' ? 3 : text[1] == 'M' ? 3 : text[1] == 'T' ? 1
             : text[1] == 'Q' ? 2 : text[1] == 'K' ? 1 : 0;
    if (!want) return false;
    while (nw < want && p && *p) {
        if (*p == ' ') return false;                                      // exactly one space between fields
        w[nw++] = p; char *sp = strchr(p, ' ');
        if (sp) { *sp = 0; p = sp + 1; } else p = NULL;
    }
    rest = p && *p ? p : NULL;
    int st, k;
    switch (text[1]) {
    case 'P':
        if (nw != 2 || rest || !chq_parse_ll(w[0], &m->lat, &m->lon) || (st = chq_word(w[1], CHQ_ST, ST_N)) < 0) return false;
        m->type = CQ_POS; m->has_pos = true; m->st = (uint8_t)st; return true;
    case 'S':
        if (nw != 1 || (st = chq_word(w[0], CHQ_ST, ST_N)) < 0) return false;
        m->type = CQ_STAT; m->st = (uint8_t)st; if (rest) chq_clean(rest, m->note, CHQ_NOTE); return true;
    case 'H':
        if (nw != 1) return false;
        if (strcmp(w[0], "-")) { if (!chq_parse_ll(w[0], &m->lat, &m->lon)) return false; m->has_pos = true; }
        m->type = CQ_HELP; m->st = ST_HELP; if (rest) chq_clean(rest, m->note, CHQ_NOTE); return true;
    case 'R': {
        if (nw != 1 || strlen(w[0]) > 3) return false;
        for (const char *q = w[0]; *q; q++) if (*q < '0' || *q > '9') return false;
        int s = atoi(w[0]); if (s < 1 || s > 999) return false;
        if (rest) {                                                       // v2: asked again, by name
            chq_clean(rest, m->names, sizeof m->names);
            if (!m->names[0] || m->names[0] == ',' || strstr(m->names, ",,")) { memset(m, 0, sizeof *m); return false; }
        }
        m->type = CQ_ROLL; m->seq = (uint16_t)s; return true;
    }
    case 'Q':
        if (nw != 2 || !chq_key_ok(w[0])) return false;
        if (strcmp(w[1], "-")) { if (!chq_parse_ll(w[1], &m->lat, &m->lon)) return false; m->has_pos = true; }
        strcpy(m->key, w[0]);
        if (rest) chq_clean(rest, m->note, CHQ_QTEXT + 1);
        m->type = CQ_QUICK; return true;
    case 'K':
        if (nw != 1 || !rest || (k = chq_word(w[0], CHQ_KW, KW_N)) < 0) return false;
        chq_clean(rest, m->names, 32);
        if (!m->names[0]) return false;
        m->type = CQ_KNOW; m->kind = (uint8_t)k; return true;
    case 'A': {
        if (nw < 2 || strlen(w[0]) > 3) return false;
        for (const char *q = w[0]; *q; q++) if (*q < '0' || *q > '9') return false;
        int s = atoi(w[0]); if (s < 1 || s > 999 || (st = chq_word(w[1], CHQ_ST, ST_N)) < 0) return false;
        if (nw == 3) { if (rest || !chq_parse_ll(w[2], &m->lat, &m->lon)) return false; m->has_pos = true; }
        m->type = CQ_ANS; m->seq = (uint16_t)s; m->st = (uint8_t)st; return true;
    }
    case 'M':
        if (nw < 2 || !chq_id_ok(w[0])) return false;
        memcpy(m->id, w[0], 4);
        if (!strcmp(w[1], "DEL")) { if (nw != 2 || rest) return false; m->type = CQ_UNMARK; return true; }
        if (nw != 3 || (k = chq_word(w[1], CHQ_MK, MK_N)) < 0 || !chq_parse_ll(w[2], &m->lat, &m->lon)) return false;
        m->type = CQ_MARK; m->kind = (uint8_t)k; m->has_pos = true; if (rest) chq_clean(rest, m->note, 25); return true;
    case 'T':
        if (nw != 1 || !rest || (k = chq_word(w[0], CHQ_RP, RP_N)) < 0) return false;
        m->type = CQ_REPORT; m->kind = (uint8_t)k; chq_clean(rest, m->note, sizeof m->note); return true;
    }
    return false;
}

// ---- building (all fit well under MeshCore's text limit) ----
static inline void chq_ll(char *o, size_t n, double la, double lo) { snprintf(o, n, "%.5f,%.5f", la, lo); }
static inline int chq_make_pos(char *o, size_t n, double la, double lo, int st) { char l[32]; chq_ll(l, sizeof l, la, lo); return snprintf(o, n, "^P %s %s", l, CHQ_ST[st]); }
static inline int chq_make_stat(char *o, size_t n, int st, const char *note) {
    char c[CHQ_NOTE]; chq_clean(note ? note : "", c, sizeof c);
    return c[0] ? snprintf(o, n, "^S %s %s", CHQ_ST[st], c) : snprintf(o, n, "^S %s", CHQ_ST[st]);
}
static inline int chq_make_help(char *o, size_t n, bool has, double la, double lo, const char *note) {
    char l[32] = "-", c[CHQ_NOTE]; if (has) chq_ll(l, sizeof l, la, lo); chq_clean(note ? note : "", c, sizeof c);
    return c[0] ? snprintf(o, n, "^H %s %s", l, c) : snprintf(o, n, "^H %s", l);
}
static inline int chq_make_labels(char *o, size_t n, const char (*labels)[CHQ_LABEL + 1]) {
    return snprintf(o, n, "^L %s|%s|%s|%s|%s|%s|%s", labels[0], labels[1], labels[2], labels[3], labels[4], labels[5], labels[6]);
}
static inline int chq_make_roll(char *o, size_t n, int seq) { return snprintf(o, n, "^R %d", seq); }
// the same roll call again for the runners named (as many as fit in 130 characters; *done = how many went in)
static inline int chq_make_reroll(char *o, size_t n, int seq, const char *const *names, int count, int *done) {
    int k = snprintf(o, n, "^R %d ", seq), d = 0;
    for (int i = 0; i < count && k > 0 && (size_t)k < n; i++) {
        char c[32]; chq_clean(names[i], c, sizeof c);
        if (!c[0] || strchr(c, ',')) continue;                            // a name with a comma can't be named here
        if (k + (int)strlen(c) + 1 > 130 || (size_t)(k + strlen(c) + 1) >= n) break;
        k += snprintf(o + k, n - k, "%s%s", d ? "," : "", c); d++;
    }
    if (done) *done = d;
    if (!d && k > 0) o[--k] = 0;                                          // nobody: an ordinary roll call
    return k;
}
static inline int chq_make_quick(char *o, size_t n, const char *key, bool has, double la, double lo, const char *text) {
    char l[32] = "-", c[CHQ_QTEXT + 1]; if (has) chq_ll(l, sizeof l, la, lo); chq_clean(text ? text : "", c, sizeof c);
    return c[0] ? snprintf(o, n, "^Q %s %s %s", key, l, c) : snprintf(o, n, "^Q %s %s", key, l);
}
static inline int chq_make_know(char *o, size_t n, int kw, const char *name) {
    char c[32]; chq_clean(name ? name : "", c, sizeof c);
    return snprintf(o, n, "^K %s %s", CHQ_KW[kw], c);
}
// the team's quick reports as ^U lines (each under 140 characters): call with part = 0, 1, ... until it returns 0
static inline int chq_make_qlist(char *o, size_t n, const chq_quick_t *q, int total, int part) {
    int first = 0;
    for (int p = 0; p <= part; p++) {                                     // where part number <part> starts
        int len = 8, i = first;
        if (p == part) break;
        while (i < total && len + (int)strlen(q[i].key) + (int)strlen(q[i].text) + 2 <= 140) { len += (int)(strlen(q[i].key) + strlen(q[i].text) + 2); i++; }
        if (i == first) return 0;
        first = i;
    }
    if (first >= total || total < 1 || total > CHQ_QUICKS) return 0;
    int k = snprintf(o, n, "^U %d/%d ", first + 1, total);
    for (int i = first; i < total && k > 0 && (size_t)k < n; i++) {
        int add = (int)(strlen(q[i].key) + strlen(q[i].text) + 2);
        if (i > first && k + add > 140) break;
        k += snprintf(o + k, n - k, "%s%s=%s", i > first ? "|" : "", q[i].key, q[i].text);
    }
    return k;
}
static inline int chq_make_ans(char *o, size_t n, int seq, int st, bool has, double la, double lo) {
    char l[32]; if (has) chq_ll(l, sizeof l, la, lo);
    return has ? snprintf(o, n, "^A %d %s %s", seq, CHQ_ST[st], l) : snprintf(o, n, "^A %d %s", seq, CHQ_ST[st]);
}
static inline int chq_make_mark(char *o, size_t n, const char *id, int kind, double la, double lo, const char *label) {
    char l[32], c[25]; chq_ll(l, sizeof l, la, lo); chq_clean(label ? label : "", c, sizeof c);
    return c[0] ? snprintf(o, n, "^M %s %s %s %s", id, CHQ_MK[kind], l, c) : snprintf(o, n, "^M %s %s %s", id, CHQ_MK[kind], l);
}
static inline int chq_make_unmark(char *o, size_t n, const char *id) { return snprintf(o, n, "^M %s DEL", id); }
static inline int chq_make_report(char *o, size_t n, int kind, const char *text) {
    char c[CHQ_NOTE + 32]; chq_clean(text ? text : "", c, sizeof c);
    return snprintf(o, n, "^T %s %s", CHQ_RP[kind], c[0] ? c : "-");
}

// a parsed message as one friendly line for the chat (out >= 120)
static inline void chq_describe(const chq_msg_t *m, char *o, size_t n) {
    char ll[32] = ""; if (m->has_pos) chq_ll(ll, sizeof ll, m->lat, m->lon);
    switch (m->type) {
    case CQ_POS: snprintf(o, n, "[Chasqui] Position %s · %s", ll, CHQ_ST[m->st]); break;
    case CQ_STAT: snprintf(o, n, "[Chasqui] Status %s%s%s", CHQ_ST[m->st], m->note[0] ? ": " : "", m->note); break;
    case CQ_HELP: snprintf(o, n, "[Chasqui] NEEDS HELP%s%s%s%s", ll[0] ? " at " : "", ll, m->note[0] ? ": " : "", m->note); break;
    case CQ_ROLL: snprintf(o, n, m->names[0] ? "[Chasqui] Roll call #%u again, for %s" : "[Chasqui] Roll call #%u: answer with your status%s", m->seq, m->names); break;
    case CQ_ANS: snprintf(o, n, "[Chasqui] Roll call #%u answer: %s", m->seq, CHQ_ST[m->st]); break;
    case CQ_MARK: snprintf(o, n, "[Chasqui] Marker %s%s%s at %s", CHQ_MK[m->kind], m->note[0] ? " " : "", m->note, ll); break;
    case CQ_UNMARK: snprintf(o, n, "[Chasqui] Marker removed"); break;
    case CQ_REPORT: snprintf(o, n, "[Chasqui] %s report: %s", CHQ_RP[m->kind], m->note); break;
    case CQ_QUICK: snprintf(o, n, "[Chasqui] %s%s%s", m->note[0] ? m->note : m->key, ll[0] ? " at " : "", ll); break;
    case CQ_KNOW: snprintf(o, n, m->kind == KW_ACK ? "[Chasqui] Command post has %s's call for help" : m->kind == KW_ENRT ? "[Chasqui] On the way to %s" : "[Chasqui] Command post hears %s", m->names); break;
    case CQ_QLIST: {
        int k = snprintf(o, n, "[Chasqui] Quick reports %u-%u of %u:", m->qfirst, m->qfirst + m->qn - 1, m->qtotal);
        for (int i = 0; i < m->qn && k > 0 && (size_t)k < n; i++) k += snprintf(o + k, n - k, " %s", m->quick[i].text);
        break;
    }
    case CQ_LABELS: {
        int k = snprintf(o, n, "[Chasqui] Status buttons:");
        for (int i = 0; i < CHQ_LABELS && k > 0 && (size_t)k < n; i++)
            if (m->labels[i][0] || i < 4) k += snprintf(o + k, n - k, " %s=%s", CHQ_ST[CHQ_LABEL_ST[i]], m->labels[i][0] ? m->labels[i] : CHQ_ST[CHQ_LABEL_ST[i]]);
        break;
    }
    default: o[0] = 0;
    }
}

// ---- team code: the 16-byte channel key as 26 Crockford base32 characters, shown "XXXX-XXXX-...-XX" ----
static const char CHQ_B32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
static inline void chq_code_make(const uint8_t key[16], char out[34]) {
    int o = 0, bits = 0, k = 0; uint32_t acc = 0;
    for (int i = 0; i < 16; i++) {
        acc = (acc << 8) | key[i]; bits += 8;
        while (bits >= 5) { bits -= 5; if (k && k % 4 == 0) out[o++] = '-'; out[o++] = CHQ_B32[(acc >> bits) & 31]; k++; }
    }
    if (bits) { if (k % 4 == 0) out[o++] = '-'; out[o++] = CHQ_B32[(acc << (5 - bits)) & 31]; }
    out[o] = 0;
}
// typed code -> key. Dashes/spaces ignored, lower case ok, O->0, I/L->1. The 2 spare bits must be 0.
static inline bool chq_code_parse(const char *in, uint8_t key[16]) {
    uint8_t v[26]; int n = 0;
    for (const char *p = in; *p; p++) {
        char c = *p;
        if (c == '-' || c == ' ') continue;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c == 'O') c = '0'; else if (c == 'I' || c == 'L') c = '1';
        const char *q = strchr(CHQ_B32, c);
        if (!c || !q || n >= 26) return false;
        v[n++] = (uint8_t)(q - CHQ_B32);
    }
    if (n != 26) return false;
    uint32_t acc = 0; int bits = 0, o = 0;
    for (int i = 0; i < 26; i++) {
        acc = (acc << 5) | v[i]; bits += 5;
        if (bits >= 8) { bits -= 8; key[o++] = (uint8_t)(acc >> bits); }
    }
    return o == 16 && (acc & ((1u << bits) - 1)) == 0;
}
static inline void chq_hex(const uint8_t *b, int n, char *o) { static const char H[] = "0123456789abcdef"; for (int i = 0; i < n; i++) { o[2 * i] = H[b[i] >> 4]; o[2 * i + 1] = H[b[i] & 15]; } o[2 * n] = 0; }
