// Notification tones as RTTTL text ("name:d=8,o=5,b=120:c,e,g,p,c6"). Pure: host-tested in test/tone_test.cpp.
// A tone string can come from someone else (pasted, shared), so the parser is strict and bounded: at most
// HX_TONE_LEN characters, HX_TONE_NOTES notes, HX_TONE_MS total, tempo 25..900, octaves 3..8.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#define HX_TONE_LEN 160              // characters, without the NUL
#define HX_TONE_NOTES 32
#define HX_TONE_MS 4000              // whole tone at most this long
#define HX_TONE_NAME 16

typedef struct { uint16_t hz, ms; } hx_note_t;   // hz 0 = rest

// Semitones from A4 -> Hz, rounded. c=0 .. b=11 within an octave.
static inline uint16_t hx_note_hz(int idx, int octave) {
    int n = (octave - 4) * 12 + idx - 9;
    double f = 440.0 * pow(2.0, n / 12.0);
    return (uint16_t)(f + 0.5);
}
static inline int hx_t_num(const char *s, size_t len, size_t *i, int maxv) {   // -1: no digits; caps at maxv+1
    int v = -1;
    while (*i < len && s[*i] >= '0' && s[*i] <= '9') { v = (v < 0 ? 0 : v) * 10 + (s[*i] - '0'); if (v > maxv) v = maxv + 1; (*i)++; }
    return v;
}
// Returns the number of notes (>= 1), or -1 if the text isn't a valid tone. name may be NULL.
static inline int hx_rtttl_parse(const char *s, size_t len, char *name, size_t nn, hx_note_t *out, int max) {
    if (!s || !out || max <= 0) return -1;
    size_t L = strnlen(s, len < HX_TONE_LEN + 1 ? len : HX_TONE_LEN + 1);
    if (L == 0 || L > HX_TONE_LEN) return -1;
    size_t i = 0, k = 0;
    while (i < L && s[i] != ':') i++;
    if (i >= L || i > HX_TONE_NAME) return -1;
    if (name && nn) {
        size_t c = 0;
        for (k = 0; k < i && c + 1 < nn; k++) { char ch = s[k]; if (ch >= 0x20 && ch < 0x7F) name[c++] = ch; }
        name[c] = 0;
    }
    i++;
    int d = 4, o = 6, b = 63;                               // RTTTL defaults
    while (i < L && s[i] != ':') {                          // "d=8,o=5,b=120"
        while (i < L && s[i] == ' ') i++;
        char key = s[i] | 0x20; i++;
        if (i >= L || s[i] != '=') return -1;
        i++;
        int v = hx_t_num(s, L, &i, 999);
        if (v < 0) return -1;
        if (key == 'd') { if (v != 1 && v != 2 && v != 4 && v != 8 && v != 16 && v != 32) return -1; d = v; }
        else if (key == 'o') { if (v < 3 || v > 8) return -1; o = v; }
        else if (key == 'b') { if (v < 25 || v > 900) return -1; b = v; }
        else return -1;
        while (i < L && s[i] == ' ') i++;
        if (i < L && s[i] == ',') i++;
    }
    if (i >= L) return -1;
    i++;
    int n = 0; uint32_t total = 0;
    while (i < L) {
        while (i < L && (s[i] == ' ' || s[i] == ',')) i++;
        if (i >= L) break;
        if (n >= max || n >= HX_TONE_NOTES) return -1;
        int dur = hx_t_num(s, L, &i, 99); if (dur < 0) dur = d;
        if (dur != 1 && dur != 2 && dur != 4 && dur != 8 && dur != 16 && dur != 32) return -1;
        if (i >= L) return -1;
        char ch = s[i] | 0x20; i++;
        static const int8_t base[7] = { 9, 11, 0, 2, 4, 5, 7 };   // a b c d e f g
        int idx;
        if (ch == 'p') idx = -1; else if (ch >= 'a' && ch <= 'g') idx = base[ch - 'a']; else if (ch == 'h') idx = 11; else return -1;
        if (i < L && s[i] == '#') { if (idx < 0) return -1; idx++; i++; }
        bool dot = false;
        if (i < L && s[i] == '.') { dot = true; i++; }
        int oct = hx_t_num(s, L, &i, 9); if (oct < 0) oct = o;
        if (oct < 3 || oct > 8) return -1;
        if (i < L && s[i] == '.') { dot = true; i++; }   // both "c.6" and "c6." are in use
        if (i < L && s[i] != ',' && s[i] != ' ') return -1;
        uint32_t ms = 240000u / ((uint32_t)b * (uint32_t)dur);
        if (dot) ms += ms / 2;
        if (ms == 0) ms = 1;
        total += ms;
        if (total > HX_TONE_MS) return -1;
        out[n].hz = idx < 0 ? 0 : hx_note_hz(idx % 12, oct + idx / 12);
        out[n].ms = (uint16_t)ms;
        n++;
    }
    return n > 0 ? n : -1;
}

// ---- the on-screen editor: 16 steps, each a rest or one note of the C major scale C5..C6 (8 rows), all 8ths ----
#define HX_ED_STEPS 16
#define HX_ED_ROWS 8
static const char *const HX_ED_TOK[HX_ED_ROWS] = { "c", "d", "e", "f", "g", "a", "b", "c6" };   // row 0 = C5
// steps[i]: -1 rest, 0..7 row. Trailing rests are dropped. false if there's nothing to play or it doesn't fit.
static inline bool hx_rtttl_make(const char *name, int bpm, const int8_t *steps, char *out, size_t n) {
    if (!out || n == 0) return false;
    out[0] = 0;
    int last = -1;
    for (int i = 0; i < HX_ED_STEPS; i++) if (steps[i] >= 0 && steps[i] < HX_ED_ROWS) last = i;
    if (last < 0 || bpm < 25 || bpm > 900) return false;
    char nm[HX_TONE_NAME + 1]; size_t c = 0;
    for (const char *p = name ? name : ""; *p && c < HX_TONE_NAME; p++)
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == ' ' || *p == '-') nm[c++] = *p;
    nm[c] = 0;
    if (!c) { strcpy(nm, "Mine"); }
    int w = snprintf(out, n, "%s:d=8,o=5,b=%d:", nm, bpm);
    if (w < 0 || (size_t)w >= n) { out[0] = 0; return false; }
    size_t o = (size_t)w;
    for (int i = 0; i <= last; i++) {
        const char *t = steps[i] >= 0 && steps[i] < HX_ED_ROWS ? HX_ED_TOK[steps[i]] : "p";
        int k = snprintf(out + o, n - o, "%s%s", i ? "," : "", t);
        if (k < 0 || (size_t)k >= n - o) { out[0] = 0; return false; }
        o += (size_t)k;
    }
    return o <= HX_TONE_LEN;
}
// Back from a tone to editor steps: only tones the editor itself could have made (all 8ths of that scale).
static inline bool hx_rtttl_to_steps(const hx_note_t *nt, int n, int8_t *steps) {
    if (n < 1 || n > HX_ED_STEPS) return false;
    for (int i = 0; i < HX_ED_STEPS; i++) steps[i] = -1;
    uint16_t eighth = nt[0].ms;
    for (int i = 0; i < n; i++) {
        if (nt[i].ms != eighth) return false;
        if (!nt[i].hz) continue;
        int r = -1;
        static const int8_t semi[HX_ED_ROWS] = { 0, 2, 4, 5, 7, 9, 11, 12 };
        for (int k = 0; k < HX_ED_ROWS; k++) if (hx_note_hz(semi[k] % 12, 5 + semi[k] / 12) == nt[i].hz) r = k;
        if (r < 0) return false;
        steps[i] = (int8_t)r;
    }
    return true;
}
static inline int hx_rtttl_bpm(uint16_t eighth_ms) { return eighth_ms ? (int)(30000u / eighth_ms) : 120; }
