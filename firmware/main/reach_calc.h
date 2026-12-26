// Small pure helpers for the packet "reach" view (no LVGL, no MeshCore), so the host tests can check them.
#pragma once
#include <math.h>
#include <stdint.h>

// LoRa time on air in ms (Semtech AN1200.13 / SX1262 datasheet formula, same as RadioLib's getTimeOnAir for SF7-12):
// explicit header, CRC on, coding rate 4/cr (cr 5..8), low-data-rate optimisation when a symbol lasts >= 16 ms.
// MeshCore uses a 16-symbol preamble at SF9 and up (32 below), see RadioLibWrapper::preambleLengthForSF.
static inline double hx_lora_toa_ms(int len, int sf, double bw_khz, int cr, int preamble) {
    if (len < 0 || sf < 7 || sf > 12 || bw_khz <= 0 || cr < 5 || cr > 8 || preamble < 0) return 0;
    double tsym = (double)(1 << sf) / bw_khz;                           // ms
    int de = tsym >= 16.0 ? 1 : 0;
    int num = 8 * len - 4 * sf + 28 + 16;                                // + 16 for CRC, header explicit (IH = 0)
    int den = 4 * (sf - 2 * de);
    int blocks = num > 0 ? (num + den - 1) / den : 0;
    double nsym = 8 + blocks * cr;                                       // each block is (CR + 4) = cr symbols
    return (preamble + 4.25) * tsym + nsym * tsym;
}

// SNR margin above the demodulation floor for a spreading factor (Semtech: SF7 -7.5 dB ... SF12 -20 dB).
static inline double hx_snr_floor(int sf) { return sf < 7 ? -5.0 : sf > 12 ? -20.0 : -7.5 - 2.5 * (sf - 7); }
// Plain-language word for a received SNR at a spreading factor.
static inline const char *hx_snr_word(double snr, int sf) {
    double m = snr - hx_snr_floor(sf);
    // at SF9 the first two steps are the SNR colour thresholds used elsewhere (snr_color: 0 and -7 dB): "good" >= 0,
    // "okay" -7..0; below -7 is split into "weak" (down to -10.5) and "at the edge"
    return m >= 12.5 ? "good" : m >= 5.5 ? "okay" : m >= 2 ? "weak" : "at the edge";
}

// ======================= Reach page (reach.h): distances, the Test verdict, the test store, the sent log =======================
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "reach.h"

// ---- distances: every one shown is "at least this much" ----
// A real place: finite, on the map, and not the 0,0 a node without a location sends.
static inline bool rx_placed(double lat, double lon) {
    return isfinite(lat) && isfinite(lon) && fabs(lat) <= 85 && fabs(lon) <= 180 && !(fabs(lat) < 0.01 && fabs(lon) < 0.01);
}
// Great-circle km (haversine, mean Earth radius 6371 km); -1 when either end isn't placed.
static inline double rx_km(double la1, double lo1, double la2, double lo2) {
    if (!rx_placed(la1, lo1) || !rx_placed(la2, lo2)) return -1;
    const double R = M_PI / 180;
    double a = sin((la2 - la1) * R / 2), b = sin((lo2 - lo1) * R / 2);
    double s = a * a + cos(la1 * R) * cos(la2 * R) * b * b;
    return 12742.0 * asin(sqrt(s < 1 ? s : 1));
}
static inline double rx_km_to_mi(double km) { return km * 0.621371; }
// "12.3 mi" / "41 mi" (km: "8.2 km" / "41 km"), the same steps as Scope's dist(); plus = cut: "41+ mi".
// Rounded down, never up: it is the least it got (41.9 mi shows "41+ mi", not "42+").
static inline void rx_dist(char *out, size_t n, double km, bool miles, bool plus) {
    if (!out || !n) return;
    if (!isfinite(km) || km < 0) { snprintf(out, n, "-"); return; }
    double v = miles ? rx_km_to_mi(km) : km; bool dec = miles ? km < 16 : km < 10;
    v = dec ? floor(v * 10) / 10 : floor(v);
    snprintf(out, n, dec ? "%.1f%s %s" : "%.0f%s %s", v, plus ? "+" : "", miles ? "mi" : "km");
}
// A count that may have been cut: 5 -> "5", cut -> "5+".
static inline void rx_atleast(char *out, size_t n, unsigned v, bool cut) { if (out && n) snprintf(out, n, cut ? "%u+" : "%u", v); }

// ---- the Test verdict: a port of Scope's reachlib.js testVerdict() / testLine(), same words ----
// The weakest SNR LoRa can still read, by spreading factor (Semtech SX1276/SX1262 datasheets); -12.5 if unknown.
static inline double rx_snr_limit(int sf) { return sf >= 5 && sf <= 12 ? -2.5 * (sf - 4) : -12.5; }
typedef struct {
    bool have;                 // the server answered with the packet (Scope's f != null)
    int direct;                // f.direct.length: repeaters and observers that heard it straight from the node
    bool has_best; double best;   // best SNR among those direct ones that carry one
    int repeats, observers;    // f.hops.length, f.observers.length
    int hs;                    // f.size: path code bytes (0 unknown)
    bool has_km; double km;    // f.farKm
    bool local; int local_hops; bool local_has_snr; double local_snr;   // this console heard it itself
    bool server;               // a CoreScope server is set
    int beside;                // direct hearers within ~250 m: your own other boards, they prove nothing
    int sf;
} rx_test_in_t;
enum { RX_TONE_GOOD = 0, RX_TONE_WARN, RX_TONE_BAD };
enum { RX_TIP_FREQ = 0, RX_TIP_ANT, RX_TIP_FLOOD, RX_TIP_SERVER, RX_TIP_NOSERVER, RX_TIP_SNR, RX_TIP_BESIDE, RX_TIP_ONE, RX_TIP_HS1,
       RX_TIP_LOCAL };            // (not Scope's: the page's, for a test the set server wasn't asked about)
typedef struct { uint8_t tone; const char *title; uint8_t n; uint8_t tip[4]; char snr[176]; } rx_verdict_t;
static inline const char *rx_tip(const rx_verdict_t *v, int i) {     // the i-th tip's words (i < v->n); safe after a copy
    static const char *const T[] = {
        "Check that its frequency, bandwidth and spreading factor match your mesh exactly. (Coding rate can differ.)",
        "Make sure the antenna is on tight, and is made for your band.",
        "Send a flood advert, not a zero-hop one, then test again.",
        "It may still be getting out: only repeaters, and observers on your chosen server, can show up here.",
        "No server is set, so only this console could show up here.",
        "",
        "Only radios right next to it heard it directly. Test it from where it will live, or raise the antenna.",
        "Only one radio heard it directly. If that one goes down, this node is cut off. A higher or clearer antenna spot usually finds a second.",
        "It uses 1-byte path codes, which many repeaters share, so some names here are guesses. 2-byte codes make its routes clear (on a repeater: set path.hash.mode 1, MeshCore 1.14 or newer), but repeaters older than 1.14 drop them, so check with your local group first.",
        "The server wasn't asked, so only this console could show up here.",
    };
    if (!v || i < 0 || i >= v->n || i >= 4 || v->tip[i] >= sizeof T / sizeof T[0]) return "";
    return v->tip[i] == RX_TIP_SNR ? v->snr : T[v->tip[i]];
}
static inline void rx_num1(char *o, size_t n, double v) {            // JS number text for x.5 steps: -10, -12.5
    if (v == (double)(long)v) snprintf(o, n, "%ld", (long)v); else snprintf(o, n, "%.1f", v);
}
static inline void rx_test_verdict(const rx_test_in_t *in, rx_verdict_t *v) {
    memset(v, 0, sizeof *v);
    int dir = in->have && in->direct > 0 ? in->direct : 0, beside = in->beside > 0 ? in->beside : 0;
    int n = dir - beside > 0 ? dir - beside : 0;
    bool local0 = in->local && in->local_hops == 0;
    int heard = n + (local0 ? 1 : 0);
    int obs = in->have ? in->observers : 0, hops = in->have ? in->repeats : 0;
    double limit = rx_snr_limit(in->sf);
    if (!heard && !beside && obs <= 0 && hops <= 0 && !in->local) {
        v->tone = RX_TONE_BAD; v->title = "Nobody heard it";
        v->tip[0] = RX_TIP_FREQ; v->tip[1] = RX_TIP_ANT; v->tip[2] = RX_TIP_FLOOD; v->tip[3] = in->server ? RX_TIP_SERVER : RX_TIP_NOSERVER; v->n = 4;
        return;
    }
    double best = -99;
    if (local0 && in->local_has_snr && isfinite(in->local_snr) && in->local_snr > best) best = in->local_snr;
    if (in->have && dir && in->has_best && isfinite(in->best) && in->best > best) best = in->best;
    bool near = best > -99 && best < limit + 3;
    if (near) {
        char b[16], l[16]; snprintf(b, sizeof b, "%.1f", best); rx_num1(l, sizeof l, limit);
        snprintf(v->snr, sizeof v->snr, "The best direct signal was %s dB. SF%d stops working near %s dB, so there is little to spare. Move the antenna higher or outside.",
                 b, in->sf, l);
        v->tip[v->n++] = RX_TIP_SNR;
    }
    if (beside && !heard) v->tip[v->n++] = RX_TIP_BESIDE;
    if (heard == 1) v->tip[v->n++] = RX_TIP_ONE;
    if (in->have && in->hs == 1) v->tip[v->n++] = RX_TIP_HS1;
    bool good = heard >= 3 && !near;
    v->tone = good ? RX_TONE_GOOD : RX_TONE_WARN;
    v->title = good ? "Working well" : heard >= 2 && !near ? "Getting out" : heard ? "Getting out, barely" : beside ? "Only heard right next to it" : "Heard, but not directly by anyone we can name";
}
// The one-line summary kept for comparing tests (testLine).
typedef struct { unsigned direct, repeats, observers; bool has_km; double km; } rx_line_t;
static inline rx_line_t rx_test_line(const rx_test_in_t *in) {
    rx_line_t l; memset(&l, 0, sizeof l);
    int dir = in->have && in->direct > 0 ? in->direct : 0, b = in->beside > 0 ? in->beside : 0;
    l.direct = (unsigned)(dir - b > 0 ? dir - b : 0) + (in->local && in->local_hops == 0 ? 1u : 0u);
    l.repeats = in->have && in->repeats > 0 ? (unsigned)in->repeats : 0;
    l.observers = in->have && in->observers > 0 ? (unsigned)in->observers : 0;
    l.has_km = in->have && in->has_km && isfinite(in->km) && in->km >= 0; l.km = l.has_km ? in->km : 0;
    return l;
}

// ---- the test store: one record per node, newest first, packed into one checked blob ----
typedef struct { uint8_t n; rx_test_rec_t r[RX_TESTS_MAX]; } rx_tests_t;
#define RX_TESTS_MAGIC 0x52                  // 'R'
#define RX_TESTS_VER   2                     // 2 added the note and the flags; a version 1 blob still loads (notes empty)
#define RX_TREC_V1     (6 + 4 + 2 + 2 + 2 + 4 + RX_NAME_MAX)
#define RX_TREC_BYTES  (RX_TREC_V1 + RX_NOTE_MAX + 1)   // + note + flags (RX_TREC_ASKED)
#define RX_TESTS_BLOB  (4 + RX_TESTS_MAX * RX_TREC_BYTES + 4)
static inline uint32_t rx_fnv(const uint8_t *b, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; } return h; }
// Valid UTF-8 with no control characters (what clean_text / rg_text produce); a NUL ends it.
static inline bool rx_utf8_ok(const char *s, size_t cap) {
    const unsigned char *p = (const unsigned char *)s; size_t i = 0;
    while (i < cap && p[i]) {
        unsigned c = p[i];
        if (c < 0x80) { if (c < 0x20 || c == 0x7F) return false; i++; continue; }
        int k = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (!k || i + k > cap) return false;
        uint32_t cp = k == 2 ? c & 0x1F : k == 3 ? c & 0x0F : c & 0x07;
        for (int j = 1; j < k; j++) { if ((p[i + j] & 0xC0) != 0x80) return false; cp = cp << 6 | (p[i + j] & 0x3F); }
        if ((k == 2 && cp < 0x80) || (k == 3 && cp < 0x800) || (k == 4 && cp < 0x10000) || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += k;
    }
    return i < cap;                                    // NUL inside the buffer
}
// A note: printable ASCII only (no control characters, no UTF-8 the fonts may lack), a NUL inside the buffer.
static inline bool rx_note_ok(const char *s, size_t cap) {
    for (size_t i = 0; i < cap; i++) { unsigned char c = (unsigned char)s[i]; if (!c) return true; if (c < 0x20 || c > 0x7E) return false; }
    return false;
}
// Typed text -> a note: printable ASCII kept (anything else dropped), no leading or trailing spaces, cut to fit.
static inline void rx_note_clean(char *out, size_t cap, const char *in) {
    if (!out || !cap) return;
    size_t k = 0;
    for (size_t i = 0; in && in[i] && i < 256 && k + 1 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x20 || c > 0x7E || (c == ' ' && !k)) continue;
        out[k++] = (char)c;
    }
    while (k && out[k - 1] == ' ') k--;
    out[k] = 0;
}
static inline bool rx_key_zero(const uint8_t k[6]) { for (int i = 0; i < 6; i++) if (k[i]) return false; return true; }
// A record fit to keep: a key, a clean name, counts and distance in range (20,038 km is half way round the Earth).
static inline bool rx_test_rec_ok(const rx_test_rec_t *r) {
    return r && !rx_key_zero(r->key) && rx_utf8_ok(r->name, sizeof r->name) && r->direct <= 9999 && r->repeats <= 9999 &&
           r->observers <= 9999 && r->km_m >= -1 && r->km_m <= 20038000 && !(r->flags & ~RX_TREC_ASKED) && rx_note_ok(r->note, sizeof r->note);
}
static inline int rx_tests_find(const rx_tests_t *s, const uint8_t key6[6]) {
    if (!s || !key6) return -1;
    for (int i = 0; i < s->n && i < RX_TESTS_MAX; i++) if (!memcmp(s->r[i].key, key6, 6)) return i;
    return -1;
}
// Put a node's newest test first (replacing its old one; when full the oldest goes). false: record not fit to keep.
static inline bool rx_tests_put(rx_tests_t *s, const rx_test_rec_t *r) {
    if (!s || !rx_test_rec_ok(r)) return false;
    if (s->n > RX_TESTS_MAX) s->n = RX_TESTS_MAX;
    int i = rx_tests_find(s, r->key);
    int last = i >= 0 ? i : s->n < RX_TESTS_MAX ? s->n : RX_TESTS_MAX - 1;   // the slot that goes
    memmove(&s->r[1], &s->r[0], (size_t)last * sizeof s->r[0]);
    s->r[0] = *r;
    if (i < 0 && s->n < RX_TESTS_MAX) s->n++;
    return true;
}
static inline void rx_put16(uint8_t *b, unsigned v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static inline void rx_put32(uint8_t *b, uint32_t v) { for (int i = 0; i < 4; i++) b[i] = (uint8_t)(v >> (8 * i)); }
static inline unsigned rx_get16(const uint8_t *b) { return (unsigned)b[0] | (unsigned)b[1] << 8; }
static inline uint32_t rx_get32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
// Blob: 'R', version, count, 0, then count records (little-endian), then FNV-1a of all before. Returns bytes (0: no room).
static inline size_t rx_tests_pack(const rx_tests_t *s, uint8_t *out, size_t cap) {
    if (!s || !out) return 0;
    int n = s->n < RX_TESTS_MAX ? s->n : RX_TESTS_MAX;
    size_t len = 4 + (size_t)n * RX_TREC_BYTES + 4;
    if (cap < len) return 0;
    out[0] = RX_TESTS_MAGIC; out[1] = RX_TESTS_VER; out[2] = (uint8_t)n; out[3] = 0;
    uint8_t *b = out + 4;
    for (int i = 0; i < n; i++, b += RX_TREC_BYTES) {
        const rx_test_rec_t *r = &s->r[i];
        memcpy(b, r->key, 6); rx_put32(b + 6, r->t); rx_put16(b + 10, r->direct); rx_put16(b + 12, r->repeats);
        rx_put16(b + 14, r->observers); rx_put32(b + 16, (uint32_t)r->km_m);
        memset(b + 20, 0, RX_NAME_MAX); size_t k = strnlen(r->name, RX_NAME_MAX - 1); memcpy(b + 20, r->name, k);
        memset(b + RX_TREC_V1, 0, RX_NOTE_MAX); k = strnlen(r->note, RX_NOTE_MAX - 1); memcpy(b + RX_TREC_V1, r->note, k);
        b[RX_TREC_V1 + RX_NOTE_MAX] = r->flags & RX_TREC_ASKED;
    }
    rx_put32(b, rx_fnv(out, len - 4));
    return len;
}
// Saved bytes are checked like anything else: exact size, magic, version, checksum, and every record (a bad or
// repeated one is dropped; a bad note is only cleared, the test itself is still worth comparing with). false: the
// blob is no good and the store is left empty. Version 1 had no flags: a test with observers must have asked the
// server; one with none is taken as not asked (so its 0 is never compared as a real count).
static inline bool rx_tests_unpack(rx_tests_t *s, const uint8_t *in, size_t len) {
    if (!s) return false;
    memset(s, 0, sizeof *s);
    if (!in || len < 8 || len > RX_TESTS_BLOB || in[0] != RX_TESTS_MAGIC || (in[1] != 1 && in[1] != RX_TESTS_VER) || in[3] != 0) return false;
    int n = in[2]; size_t rb = in[1] == 1 ? RX_TREC_V1 : RX_TREC_BYTES;
    if (n > RX_TESTS_MAX || len != 4 + (size_t)n * rb + 4 || rx_get32(in + len - 4) != rx_fnv(in, len - 4)) return false;
    const uint8_t *b = in + 4;
    for (int i = 0; i < n; i++, b += rb) {
        rx_test_rec_t r; memset(&r, 0, sizeof r);
        memcpy(r.key, b, 6); r.t = rx_get32(b + 6); r.direct = (uint16_t)rx_get16(b + 10); r.repeats = (uint16_t)rx_get16(b + 12);
        r.observers = (uint16_t)rx_get16(b + 14); r.km_m = (int32_t)rx_get32(b + 16); memcpy(r.name, b + 20, RX_NAME_MAX);
        if (rb == RX_TREC_BYTES) { memcpy(r.note, b + RX_TREC_V1, RX_NOTE_MAX); r.flags = b[RX_TREC_V1 + RX_NOTE_MAX]; }
        else r.flags = r.observers ? RX_TREC_ASKED : 0;
        if (!rx_note_ok(r.note, sizeof r.note)) r.note[0] = 0;
        if (!rx_test_rec_ok(&r) || rx_tests_find(s, r.key) >= 0) continue;
        s->r[s->n++] = r;                                // saved newest first: keep the order
    }
    return true;
}
// A record from a test's line (name cut to fit; the caller passes a cleaned name).
static inline void rx_test_rec_set(rx_test_rec_t *r, const uint8_t key6[6], const char *name, uint32_t t, const rx_line_t *l, bool asked) {
    memset(r, 0, sizeof *r); memcpy(r->key, key6, 6);
    if (name) { size_t k = strnlen(name, RX_NAME_MAX - 1); while (k && ((unsigned char)name[k] & 0xC0) == 0x80) k--; memcpy(r->name, name, k); }   // whole UTF-8 only
    r->t = t;
    r->direct = (uint16_t)(l->direct > 9999 ? 9999 : l->direct); r->repeats = (uint16_t)(l->repeats > 9999 ? 9999 : l->repeats);
    r->observers = (uint16_t)(l->observers > 9999 ? 9999 : l->observers);
    r->km_m = l->has_km ? (int32_t)(l->km > 20038 ? 20038000 : l->km * 1000) : -1;   // metres, cut down (at least)
    r->flags = asked ? RX_TREC_ASKED : 0;
}
// The note on a node's newest test (typed text, cleaned here). false: that node was never tested.
static inline bool rx_tests_note(rx_tests_t *s, const uint8_t key6[6], const char *note) {
    int i = rx_tests_find(s, key6);
    if (i < 0) return false;
    rx_note_clean(s->r[i].note, sizeof s->r[i].note, note);
    return true;
}
// ---- compared with the last test of the same node ----
// Plain and a little forgiving, because two tests of the same node vary by a radio or two: heard directly weighs 1 for
// a change of 1 and 2 for 2 or more (so one radio alone never decides it), repeaters and observers 1 each for 2 or more
// (observers only when both tests asked the server), farthest 1 for 20% and at least 1 km (only when both are known).
// Sum >= 2: better, <= -2: worse, else about the same. A test that asked the server and one that didn't can't be
// compared at all (the server's observers add radios this console never hears): RX_CMP_NA. Returns RX_CMP_*.
enum { RX_CMP_WORSE = -1, RX_CMP_SAME = 0, RX_CMP_BETTER = 1, RX_CMP_NA = 2 };
static inline int rx_test_cmp(const rx_test_rec_t *was, const rx_line_t *now, bool now_asked) {
    if (!was || !now) return RX_CMP_SAME;
    bool asked = (was->flags & RX_TREC_ASKED) != 0;
    if (asked != now_asked) return RX_CMP_NA;
    long d = (long)now->direct - (long)was->direct, r = (long)now->repeats - (long)was->repeats, o = (long)now->observers - (long)was->observers;
    int s = d >= 2 ? 2 : d <= -2 ? -2 : (int)d;
    s += r >= 2 ? 1 : r <= -2 ? -1 : 0;
    if (asked) s += o >= 2 ? 1 : o <= -2 ? -1 : 0;
    if (now->has_km && isfinite(now->km) && now->km >= 0 && was->km_m >= 0) {
        double w = was->km_m / 1000.0, dk = now->km - w, need = fmax(1.0, 0.2 * w);
        s += dk >= need ? 1 : dk <= -need ? -1 : 0;
    }
    return s >= 2 ? RX_CMP_BETTER : s <= -2 ? RX_CMP_WORSE : RX_CMP_SAME;
}
// Signal colour for a received SNR at a spreading factor, by its margin over the weakest SNR that SF can read
// (rx_snr_limit): RX_TONE_GOOD 10 dB or more, RX_TONE_WARN 5 to 10, RX_TONE_BAD under 5 (Scope's README).
static inline int rx_margin_tone(double snr, int sf) {
    double m = snr - rx_snr_limit(sf);
    return !isfinite(m) ? RX_TONE_BAD : m >= 10 ? RX_TONE_GOOD : m >= 5 ? RX_TONE_WARN : RX_TONE_BAD;
}

// 12 hex digits (CoreScope's key, any case) -> 6-byte prefix. false: not hex.
static inline bool rx_hex_key6(const char *hex, uint8_t out[6]) {
    if (!hex) return false;
    for (int i = 0; i < 12; i++) {
        char c = hex[i]; int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return false;
        if (i & 1) out[i / 2] |= (uint8_t)v; else out[i / 2] = (uint8_t)(v << 4);
    }
    return true;
}

// ---- Verified mark: when to ask the server about a message we sent, and who counts ----
// Asked at 20 s, 1, 3, 7 and 14 min after the send (reports trickle in), and no more once enough observers have it.
static inline uint32_t rx_vfy_due_ms(int tries) { static const uint16_t S[] = {20, 60, 180, 420, 840}; return tries >= 0 && tries < 5 ? S[tries] * 1000u : 0; }   // 0 = no more
// Different observers in the reports; 'skip' holds the 12-hex keys of this console and the owner's own nodes.
static inline int rx_vfy_count(const rx_report_t *r, int n, const char (*skip)[13], int ns) {
    int c = 0;
    for (int i = 0; i < n && i < RX_REPORTS_MAX; i++) {
        bool no = !r[i].key[0];
        for (int k = 0; k < ns && !no; k++) no = !strncmp(r[i].key, skip[k], 12);
        for (int k = 0; k < i && !no; k++) no = !strncmp(r[i].key, r[k].key, 12);
        c += !no;
    }
    return c;
}

// ---- the sent log (node.cpp keeps one ring under its lock; mesh task writes, the UI copies) ----
typedef struct { rx_sent_t e[RX_SENT_MAX]; uint8_t head, count; uint32_t next_id; } rx_sent_ring_t;
// A new entry (zeroed, id given), the oldest dropped when full.
static inline rx_sent_t *rx_sent_add(rx_sent_ring_t *r) {
    if (r->head >= RX_SENT_MAX) r->head = 0;
    if (r->count > RX_SENT_MAX) r->count = RX_SENT_MAX;
    rx_sent_t *e = &r->e[r->head];
    memset(e, 0, sizeof *e);
    if (!r->next_id) r->next_id = 1;
    e->id = r->next_id++;
    r->head = (uint8_t)((r->head + 1) % RX_SENT_MAX);
    if (r->count < RX_SENT_MAX) r->count++;
    return e;
}
static inline rx_sent_t *rx_sent_find(rx_sent_ring_t *r, uint32_t id) {
    for (int k = 0; k < r->count && k < RX_SENT_MAX; k++) { rx_sent_t *e = &r->e[(r->head + RX_SENT_MAX - 1 - k) % RX_SENT_MAX]; if (e->id == id) return e; }
    return NULL;
}
static inline int rx_sent_copy(const rx_sent_ring_t *r, rx_sent_t *out, int max) {   // newest first
    int n = 0;
    for (int k = 0; k < r->count && k < RX_SENT_MAX && n < max; k++) out[n++] = r->e[(r->head + RX_SENT_MAX - 1 - k) % RX_SENT_MAX];
    return n;
}
// One repeat heard: 'heard' counts every one; a repeater not seen yet is added (up to RX_BY_MAX), else its best SNR kept.
// code = the first path code (the repeater that heard us directly), hs its size; hs 3 is kept as its first 2 bytes.
static inline void rx_sent_heard(rx_sent_t *e, const uint8_t *code, int hs, int8_t snr4) {
    if (!e) return;
    if (e->heard < 255) e->heard++;
    if (!code || hs < 1 || hs > 3) return;
    uint8_t k = (uint8_t)(hs >= 2 ? 2 : 1);
    if (e->n_by > RX_BY_MAX) e->n_by = RX_BY_MAX;
    for (int i = 0; i < e->n_by; i++) {
        rx_by_t *b = &e->by[i];
        if (b->hs == k && b->code[0] == code[0] && (k == 1 || b->code[1] == code[1])) { if (snr4 > b->snr4) b->snr4 = snr4; return; }
    }
    if (e->n_by >= RX_BY_MAX) return;
    rx_by_t *b = &e->by[e->n_by++];
    b->code[0] = code[0]; b->code[1] = k == 2 ? code[1] : 0; b->hs = k; b->snr4 = snr4;
}
static inline int8_t rx_snr4(float snr) {             // dB -> x4, clamped
    if (!isfinite(snr)) return -128;
    float v = snr * 4; return (int8_t)(v >= 127 ? 127 : v <= -128 ? -128 : v < 0 ? v - 0.5f : v + 0.5f);
}
// What a packet we sent was, when nothing better is known (a send from the companion app, an ACK, a route reply...).
static inline const char *rx_sent_kind(uint8_t ptype, bool flood) {
    switch (ptype) {
    case 0: return "Request";
    case 1: return "Reply";
    case 2: return "Direct message";
    case 3: return "ACK";
    case 4: return flood ? "Advert (flood)" : "Advert (zero-hop)";
    case 5: return "Channel message";
    case 6: return "Channel data";
    case 7: return "Login request";
    case 8: return "Route reply";
    case 9: return "Trace";
    case 10: return "Multipart";
    case 11: return "Who hears me";
    default: return "Packet";
    }
}
// Labels: what the console's own command code says it is sending, picked up when the packet really goes out (logTx).
// The packet waits in MeshCore's queue meanwhile, so it is matched by payload type, oldest first, within 30 s.
#define RX_LABELS 4
#define RX_LABEL_MS 30000u
typedef struct { uint8_t ptype; bool used; uint32_t t_ms, msg_id; char what[24]; } rx_label_t;
static inline int rx_label_put(rx_label_t *l, uint8_t ptype, uint32_t now, const char *what) {
    int k = -1;
    for (int i = 0; i < RX_LABELS && k < 0; i++) if (!l[i].used) k = i;                  // a free slot
    if (k < 0) { k = 0; for (int i = 1; i < RX_LABELS; i++) if (now - l[i].t_ms > now - l[k].t_ms) k = i; }   // else the oldest
    memset(&l[k], 0, sizeof l[k]); l[k].used = true; l[k].ptype = ptype; l[k].t_ms = now;
    if (what) { size_t n = strnlen(what, sizeof l[k].what - 1); while (n && ((unsigned char)what[n] & 0xC0) == 0x80) n--; memcpy(l[k].what, what, n); }
    return k;
}
static inline int rx_label_take(rx_label_t *l, uint8_t ptype, uint32_t now) {        // -1: none; else index (now unused)
    int k = -1;
    for (int i = 0; i < RX_LABELS; i++) {
        if (!l[i].used) continue;
        if (now - l[i].t_ms > RX_LABEL_MS) { l[i].used = false; continue; }             // stale: its send never went out
        if (l[i].ptype == ptype && (k < 0 || now - l[i].t_ms > now - l[k].t_ms)) k = i;
    }
    if (k >= 0) l[k].used = false;
    return k;
}
