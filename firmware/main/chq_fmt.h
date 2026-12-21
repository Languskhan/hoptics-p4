// Hoptics Chasqui v1: team messages on a private MeshCore channel. Header-only (host tests use it too).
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
enum { CQ_NONE = 0, CQ_POS, CQ_STAT, CQ_HELP, CQ_ROLL, CQ_ANS, CQ_MARK, CQ_UNMARK, CQ_REPORT, CQ_LABELS };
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

typedef struct {
    uint8_t type, st, kind;
    bool has_pos;
    double lat, lon;
    uint16_t seq;
    char id[4];
    char note[CHQ_NOTE + 32];      // report text may be longer than a note
    char labels[CHQ_LABELS][CHQ_LABEL + 1]; // ^L: the status buttons' names, in CHQ_LABEL_ST order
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
    // split into at most 4 leading words; the rest (note/label/text) stays whole
    char *w[4] = {0}; char *rest = NULL; char *p = b; int nw = 0;
    int want = text[1] == 'P' ? 2 : text[1] == 'S' ? 1 : text[1] == 'H' ? 1 : text[1] == 'R' ? 1 : text[1] == 'A' ? 3 : text[1] == 'M' ? 3 : text[1] == 'T' ? 1 : 0;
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
        if (nw != 1 || rest || strlen(w[0]) > 3) return false;
        for (const char *q = w[0]; *q; q++) if (*q < '0' || *q > '9') return false;
        int s = atoi(w[0]); if (s < 1 || s > 999) return false;
        m->type = CQ_ROLL; m->seq = (uint16_t)s; return true;
    }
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
    case CQ_ROLL: snprintf(o, n, "[Chasqui] Roll call #%u: answer with your status", m->seq); break;
    case CQ_ANS: snprintf(o, n, "[Chasqui] Roll call #%u answer: %s", m->seq, CHQ_ST[m->st]); break;
    case CQ_MARK: snprintf(o, n, "[Chasqui] Marker %s%s%s at %s", CHQ_MK[m->kind], m->note[0] ? " " : "", m->note, ll); break;
    case CQ_UNMARK: snprintf(o, n, "[Chasqui] Marker removed"); break;
    case CQ_REPORT: snprintf(o, n, "[Chasqui] %s report: %s", CHQ_RP[m->kind], m->note); break;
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
