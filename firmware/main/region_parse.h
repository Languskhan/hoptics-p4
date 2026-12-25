// Region feed: parsers for the CoreScope (MeshCore analyzer) HTTP API, kept free of ESP-IDF calls so they run in
// the host tests. Every value from the network is hostile: each field is type-checked, range-checked and
// length-capped, names are copied UTF-8-safe, and nesting depth is limited before cJSON sees the text
// (cJSON recurses once per level, and its own limit of 1000 levels would overflow a task stack).
//
// Endpoints (CoreScope v3.x, checked against the source and live.sacmesh.org v3.19, Dec 2026):
//   /api/nodes/bulk-health?region=SMF&limit=N    bare array: nodes heard by the region's observers, newest first
//   /api/observers/metrics/summary?region=SMF&window=1h   {"observers":[...]}: observers that reported in the last hour
//   /api/analytics/rf?region=SMF                 {"packetsPerHour":[{"hour":"2026-12-16T09","count":116}], "snr":{...}}
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "cJSON.h"

#define RG_NAME_MAX   32       // bytes incl. NUL (UTF-8 safe cut)
#define RG_NODES_MAX  40       // repeaters / rooms kept from one response
#define RG_OBS_MAX    32       // observers kept for the observer list
#define RG_HOURS      24       // sparkline: the last 24 complete hours
#define RG_DEPTH_MAX  12       // deepest real response is 4 levels; anything past this is refused
#define RG_URL_MAX    96
#define RG_CODE_MAX   12
#define RG_LIST_LIMIT 100      // limit= asked of bulk-health (the server caps region results to it)

enum { RG_ROLE_UNKNOWN = 0, RG_ROLE_CHAT = 1, RG_ROLE_REPEATER = 2, RG_ROLE_ROOM = 3, RG_ROLE_SENSOR = 4 };   // MeshCore type numbers

typedef struct {
    char name[RG_NAME_MAX];
    char best_obs[RG_NAME_MAX];     // observer that heard it directly the most
    uint8_t pub[32];                // full public key
    uint8_t role;
    bool snr_ok, best_snr_ok, pos_ok;
    float snr, best_snr;            // average SNR over direct receptions (dB)
    uint32_t packets, today;        // transmissions in the server's store / since 00:00 UTC
    int64_t last_heard;             // unix seconds, 0 = unknown
    uint16_t observers, relay_obs;  // observers that heard it directly / only through relays
    float lat, lon;
} rg_node_t;

typedef struct {
    char name[RG_NAME_MAX];
    bool online, nf_ok, rx_ok;
    float nf, rx_pct;               // current noise floor (dBm), receive airtime last hour (%)
    char key[13];                   // observer key: first 12 hex digits, upper case ("" if the id isn't a key)
    bool pos_ok; float lat, lon;    // only if the server lists a place for it (Reach matches observers by key)
} rg_obs_t;

typedef struct {
    // node list (bulk-health)
    bool list_ok;
    uint16_t n, raw_n;              // kept (repeaters + rooms) / entries in the response
    bool saturated;                 // the reply (nearly) filled our limit, so it may have been cut: counts are "at least"
    uint16_t rpt_24h, nodes_24h;    // heard in the 24 h before the reference time
    rg_node_t nodes[RG_NODES_MAX];
    // observers (metrics summary)
    bool obs_ok;
    uint16_t obs_total, obs_online; uint8_t obs_n;
    bool obs_nf_ok; float obs_nf_avg;
    rg_obs_t obs[RG_OBS_MAX];
    // packets per hour (analytics/rf)
    bool rf_ok;
    uint8_t hours_n;                // valid entries in hours[] (oldest first, ending with the last complete hour)
    uint32_t hours[RG_HOURS];
    int64_t last_hour;              // unix start of hours[hours_n-1]
    uint32_t per_hour;              // packets in the last complete hour
    bool snr_ok; float snr_avg;
    // source
    char host[64]; char code[RG_CODE_MAX + 1];
} rg_snap_t;

// ---------------- small helpers ----------------
// Nesting depth outside strings; false past 'max' levels or on a stray closing bracket.
static inline bool rg_depth_ok(const char *s, size_t n, int max) {
    int d = 0; bool str = false, esc = false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (str) { if (esc) esc = false; else if (c == '\\') esc = true; else if (c == '"') str = false; continue; }
        if (c == '"') str = true;
        else if (c == '[' || c == '{') { if (++d > max) return false; }
        else if (c == ']' || c == '}') { if (--d < 0) return false; }
    }
    return true;
}
// Parse at most n bytes (no NUL needed). NULL on bad JSON, depth past RG_DEPTH_MAX, or empty input.
static inline cJSON *rg_parse(const char *s, size_t n) {
    if (!s || !n || !rg_depth_ok(s, n, RG_DEPTH_MAX)) return NULL;
    return cJSON_ParseWithLengthOpts(s, n, NULL, 0);
}
// Copy text UTF-8-safe: invalid or overlong sequences and surrogates become '?', control characters a space,
// and the cut never splits a character. Leading/trailing spaces are dropped.
static inline void rg_text(char *out, size_t n, const char *s) {
    if (!n) return;
    size_t k = 0;
    if (s) for (size_t i = 0; s[i] && k + 1 < n;) {
        const unsigned char *p = (const unsigned char *)s + i;
        unsigned c = p[0]; size_t l = 1; uint32_t cp = c;
        if (c >= 0x80) {
            if (c >= 0xC2 && c <= 0xDF) { l = 2; cp = c & 0x1F; }
            else if (c >= 0xE0 && c <= 0xEF) { l = 3; cp = c & 0x0F; }
            else if (c >= 0xF0 && c <= 0xF4) { l = 4; cp = c & 0x07; }
            else l = 0;                                                  // stray continuation or invalid lead
            for (size_t j = 1; l && j < l; j++) { if ((p[j] & 0xC0) != 0x80) { l = 0; break; } cp = cp << 6 | (p[j] & 0x3F); }
            if (l == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) l = 0;
            if (l == 4 && (cp < 0x10000 || cp > 0x10FFFF)) l = 0;
            if (!l) { out[k++] = '?'; i++; continue; }
            if (k + l + 1 > n) break;
            memcpy(out + k, p, l); k += l; i += l; continue;
        }
        out[k++] = (c < 0x20 || c == 0x7F) ? ' ' : (char)c; i++;
    }
    out[k] = 0;
    while (k && out[k - 1] == ' ') out[--k] = 0;
    size_t b = 0; while (out[b] == ' ') b++;
    if (b) memmove(out, out + b, k - b + 1);
}
// Number in [lo, hi] (finite); false for anything else, including null and strings.
static inline bool rg_num(const cJSON *o, const char *k, double lo, double hi, double *out) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble) || v->valuedouble < lo || v->valuedouble > hi) return false;
    *out = v->valuedouble; return true;
}
static inline uint32_t rg_u32(const cJSON *o, const char *k, uint32_t hi) {   // 0 when missing or out of range
    double d; return rg_num(o, k, 0, (double)hi, &d) ? (uint32_t)d : 0;
}
static inline const char *rg_str(const cJSON *o, const char *k, size_t maxlen) {   // NULL unless a string <= maxlen
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!cJSON_IsString(v) || !v->valuestring || strnlen(v->valuestring, maxlen + 1) > maxlen) return NULL;
    return v->valuestring;
}
static inline int64_t rg_days(int y, int m, int d) {           // days since 1970-01-01 (proleptic Gregorian)
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
static inline bool rg_digits(const char *s, int n, int *out) {
    int v = 0; for (int i = 0; i < n; i++) { if (s[i] < '0' || s[i] > '9') return false; v = v * 10 + (s[i] - '0'); }
    *out = v; return true;
}
// "YYYY-MM-DDTHH" (an hour bucket) or "YYYY-MM-DDTHH:MM:SS[.fff][Z|+hh:mm|-hh:mm]" to unix seconds.
static inline bool rg_iso(const char *s, int64_t *out) {
    if (!s) return false;
    size_t n = strnlen(s, 40); if (n < 13 || n > 35) return false;
    int Y, M, D, h, mi = 0, se = 0;
    if (!rg_digits(s, 4, &Y) || s[4] != '-' || !rg_digits(s + 5, 2, &M) || s[7] != '-' || !rg_digits(s + 8, 2, &D) ||
        (s[10] != 'T' && s[10] != ' ') || !rg_digits(s + 11, 2, &h)) return false;
    const char *p = s + 13;
    if (*p == ':') {
        if (!rg_digits(p + 1, 2, &mi) || p[3] != ':' || !rg_digits(p + 4, 2, &se)) return false;
        p += 6;
        if (*p == '.') { p++; int k = 0; while (*p >= '0' && *p <= '9' && k < 9) { p++; k++; } if (!k) return false; }
    }
    int off = 0;
    if (*p == 'Z') p++;
    else if (*p == '+' || *p == '-') {
        int oh, om; if (!rg_digits(p + 1, 2, &oh) || p[3] != ':' || !rg_digits(p + 4, 2, &om) || oh > 14 || om > 59) return false;
        off = (oh * 60 + om) * 60 * (*p == '-' ? -1 : 1); p += 6;
    }
    if (*p) return false;
    static const int dim[12] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (Y < 2000 || Y > 2100 || M < 1 || M > 12 || D < 1 || D > dim[M - 1] || h > 23 || mi > 59 || se > 60) return false;
    if (M == 2 && D == 29 && !((Y % 4 == 0 && Y % 100) || Y % 400 == 0)) return false;
    *out = rg_days(Y, M, D) * 86400 + h * 3600 + mi * 60 + se - off;
    return true;
}
static inline bool rg_hex32(const char *s, uint8_t out[32]) {   // exactly 64 hex digits
    if (!s || strnlen(s, 65) != 64) return false;
    for (int i = 0; i < 32; i++) {
        int v = 0;
        for (int j = 0; j < 2; j++) {
            char c = s[i * 2 + j]; int d;
            if (c >= '0' && c <= '9') d = c - '0'; else if (c >= 'a' && c <= 'f') d = c - 'a' + 10; else if (c >= 'A' && c <= 'F') d = c - 'A' + 10; else return false;
            v = v * 16 + d;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}
// Observer id -> its 12-digit key prefix, upper case. Some servers add a group and region ("<key>@g3909@SMF"); the
// part before '@' must be 12..64 hex digits. false (out = "") for anything else.
static inline bool rg_obs_key(const char *s, char out[13]) {
    out[0] = 0;
    if (!s) return false;
    size_t n = 0;
    while (n <= 64 && s[n] && s[n] != '@') {
        char c = s[n];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
        n++;
    }
    if (n < 12 || n > 64) return false;
    for (int i = 0; i < 12; i++) out[i] = (char)(s[i] >= 'a' ? s[i] - 32 : s[i]);
    out[12] = 0;
    return true;
}
static inline uint8_t rg_role(const char *r) {
    if (!r) return RG_ROLE_UNKNOWN;
    if (!strcmp(r, "repeater")) return RG_ROLE_REPEATER;
    if (!strcmp(r, "room")) return RG_ROLE_ROOM;
    if (!strcmp(r, "companion")) return RG_ROLE_CHAT;
    if (!strcmp(r, "sensor")) return RG_ROLE_SENSOR;
    return RG_ROLE_UNKNOWN;
}

// ---------------- refresh schedule ----------------
#define RG_OPEN_S   300        // refresh every 5 min while the Region page is open
#define RG_BG_S     1800       // every 30 min otherwise
// Doubling back-off after failures in a row: 1, 2, 4 ... min, capped at RG_BG_S.
static inline uint32_t rg_backoff_s(uint32_t fails) {
    uint32_t s = fails ? 60u << (fails > 6 ? 5 : fails - 1) : 60u;
    return s > RG_BG_S ? RG_BG_S : s;
}
// When the next automatic refresh is due (esp_timer us). last_try: start of the last refresh (0 = none yet);
// wifi_since: when Wi-Fi last came up. The first fetch waits 20 s after Wi-Fi is up (none while the page is open).
// A failure is often the Wi-Fi going down mid-fetch, so after a rejoin a failed feed retries 20 s later instead of
// waiting out the back-off, but never sooner than a minute after the last try however often the Wi-Fi flaps.
static inline int64_t rg_due(int64_t last_try, int64_t wifi_since, uint32_t fails, bool vis) {
    if (!last_try) return wifi_since + (vis ? 0 : 20000000);
    int64_t due = last_try + (int64_t)(fails ? rg_backoff_s(fails) : (vis ? RG_OPEN_S : RG_BG_S)) * 1000000;
    if (fails && wifi_since > last_try) {
        int64_t soon = wifi_since + 20000000 > last_try + 60000000 ? wifi_since + 20000000 : last_try + 60000000;
        if (soon < due) due = soon;
    }
    return due;
}

// ---------------- settings validation ----------------
// Base URL: https only, plain host name (letters, digits, '.', '-'), optional port, optional simple path; no
// user info, query, fragment, '%' escapes or "..". Writes the normalised form (lower-case host, no trailing '/').
static inline bool rg_url_ok(const char *in, char *out, size_t n) {
    if (!in || !out || n < 12) return false;
    size_t L = strnlen(in, RG_URL_MAX + 1);
    if (L > RG_URL_MAX || L >= n || strncmp(in, "https://", 8)) return false;
    size_t i = 8, k = 0; char tmp[RG_URL_MAX + 1];
    memcpy(tmp, "https://", 8); k = 8;
    size_t hs = i; char prev = '.';
    for (; i < L && in[i] != ':' && in[i] != '/'; i++) {
        char c = in[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        bool al = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!al && c != '.' && c != '-') return false;
        if ((c == '.' || c == '-') && prev == '.') return false;        // empty label, label starting with '-'
        if (c == '.' && prev == '-') return false;                      // label ending with '-'
        tmp[k++] = c; prev = c;
    }
    if (i - hs < 3 || prev == '.' || prev == '-' || !memchr(in + hs, '.', i - hs)) return false;   // needs a dot: no bare names
    if (i < L && in[i] == ':') {
        tmp[k++] = in[i++]; unsigned port = 0; size_t d = 0;
        for (; i < L && in[i] >= '0' && in[i] <= '9' && d < 5; i++, d++) { port = port * 10 + (unsigned)(in[i] - '0'); tmp[k++] = in[i]; }
        if (!d || !port || port > 65535 || (i < L && in[i] != '/')) return false;
    }
    for (; i < L; i++) {
        char c = in[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '_' || c == '.';
        if (!ok) return false;
        if (c == '/' && tmp[k - 1] == '/') return false;
        if (c == '.' && tmp[k - 1] == '.') return false;
        tmp[k++] = c;
    }
    while (k > 8 && tmp[k - 1] == '/') k--;
    tmp[k] = 0;
    memcpy(out, tmp, k + 1);
    return true;
}
// Region code: 2-12 letters/digits (IATA "SMF", or a name like "SACMESH"); written upper-case.
static inline bool rg_code_ok(const char *in, char *out, size_t n) {
    if (!in || !out) return false;
    size_t L = strnlen(in, RG_CODE_MAX + 1);
    if (L < 2 || L > RG_CODE_MAX || L >= n) return false;
    for (size_t i = 0; i < L; i++) {
        char c = in[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
        out[i] = c;
    }
    out[L] = 0;
    return true;
}
// Public CoreScope servers the owner can pick from on the Region page. None is ever set for you: picking one only
// fills the address box; the owner types the region code and presses Save. Each shares its packets publicly (checked
// 24 Dec 2026). code: the region code its observers use when that server's own public info makes it plain, else ""
// (the owner asks that server's group). Same order as the list people see.
typedef struct { const char *area, *name, *url, *code; } rg_server_t;
static const rg_server_t RG_SERVERS[] = {
    { "Australia",            "EastMesh",         "https://core.eastmesh.au",              "" },
    { "Belgium",              "ON8AR",            "https://analyzer.on8ar.eu",             "" },
    { "Czechia",              "MeshCore CZ",      "https://analyzer.meshcore.cz",          "" },
    { "Germany (Rhineland)",  "Mesh Rheinland",   "https://corescope.meshrheinland.de",    "" },
    { "United Kingdom",       "NE Mesh",          "https://corescope.nemesh.uk",           "" },
    { "USA: Chicago",         "Chicagoland Mesh", "https://corescope.chicagolandmesh.org", "" },
    { "USA: Northern California", "SacMesh",      "https://scope.sacmesh.org",             "SMF" },
};
#define RG_SERVERS_N ((int)(sizeof RG_SERVERS / sizeof RG_SERVERS[0]))

// Saved source (NVS blob "cfg"): both strings in one record, so a failed write never pairs one server's address
// with another's region code. A blob of the wrong size or version, or with a field that fails the checks above,
// is refused as a whole (the caller then uses the defaults).
#define RG_CFG_VER 1
typedef struct { uint8_t ver; char url[RG_URL_MAX + 1]; char code[RG_CODE_MAX + 1]; } rg_cfg_blob_t;
static inline void rg_cfg_pack(const char *url, const char *code, rg_cfg_blob_t *b) {
    memset(b, 0, sizeof *b);
    b->ver = RG_CFG_VER;
    snprintf(b->url, sizeof b->url, "%s", url); snprintf(b->code, sizeof b->code, "%s", code);
}
static inline bool rg_cfg_unpack(const void *p, size_t n, char *url, size_t un, char *code, size_t cn) {
    rg_cfg_blob_t b; char u[RG_URL_MAX + 1], c[RG_CODE_MAX + 1];
    if (!p || n != sizeof b || un < sizeof u || cn < sizeof c) return false;
    memcpy(&b, p, sizeof b);
    if (b.ver != RG_CFG_VER || !memchr(b.url, 0, sizeof b.url) || !memchr(b.code, 0, sizeof b.code)) return false;
    if (!rg_url_ok(b.url, u, sizeof u) || !rg_code_ok(b.code, c, sizeof c)) return false;
    memcpy(url, u, sizeof u); memcpy(code, c, sizeof c);
    return true;
}
// Host part of a validated base URL, for the "source" line.
static inline void rg_host(const char *url, char *out, size_t n) {
    const char *h = strncmp(url, "https://", 8) ? url : url + 8;
    size_t l = strcspn(h, "/:");
    snprintf(out, n, "%.*s", (int)(l < 63 ? l : 63), h);
}

// ---------------- endpoint parsers ----------------
// /api/nodes/bulk-health: keeps repeaters and rooms (busiest first), counts everyone heard in the 24 h before
// 'now' (unix; 0 = use the newest last-heard in the response, i.e. the server's own clock).
static inline bool rg_parse_nodes(const char *buf, size_t len, int64_t now, rg_snap_t *s) {
    cJSON *root = rg_parse(buf, len);
    if (!cJSON_IsArray(root)) { cJSON_Delete(root); return false; }
    s->n = 0; s->raw_n = 0; s->rpt_24h = 0; s->nodes_24h = 0;
    int64_t newest = 0;
    const cJSON *e;
    int seen = 0;
    cJSON_ArrayForEach(e, root) {                                 // pass 1: reference time
        if (++seen > 1000) break;
        const cJSON *st = cJSON_GetObjectItemCaseSensitive(e, "stats");
        int64_t t; if (cJSON_IsObject(st) && rg_iso(rg_str(st, "lastHeard", 40), &t) && t > newest) newest = t;
    }
    int64_t ref = now > 0 ? now : newest;
    seen = 0;
    cJSON_ArrayForEach(e, root) {
        if (++seen > 1000) break;                                 // the server caps at 200; never loop on more
        if (!cJSON_IsObject(e)) continue;
        rg_node_t nd; memset(&nd, 0, sizeof nd);
        if (!rg_hex32(rg_str(e, "public_key", 64), nd.pub)) continue;
        s->raw_n++;
        nd.role = rg_role(rg_str(e, "role", 16));
        const char *nm = rg_str(e, "name", 256);
        rg_text(nd.name, sizeof nd.name, nm);
        if (!nd.name[0]) snprintf(nd.name, sizeof nd.name, "%02X%02X%02X%02X", nd.pub[0], nd.pub[1], nd.pub[2], nd.pub[3]);
        double la, lo;
        if (rg_num(e, "lat", -90, 90, &la) && rg_num(e, "lon", -180, 180, &lo) && (la != 0 || lo != 0)) { nd.pos_ok = true; nd.lat = (float)la; nd.lon = (float)lo; }
        const cJSON *st = cJSON_GetObjectItemCaseSensitive(e, "stats");
        if (cJSON_IsObject(st)) {
            nd.packets = rg_u32(st, "totalPackets", 100000000u);
            nd.today = rg_u32(st, "packetsToday", 100000000u);
            double v; if (rg_num(st, "avgSnr", -40, 40, &v)) { nd.snr_ok = true; nd.snr = (float)v; }
            int64_t t; if (rg_iso(rg_str(st, "lastHeard", 40), &t)) nd.last_heard = t;
        }
        nd.relay_obs = (uint16_t)rg_u32(e, "relayObserverCount", 10000);
        const cJSON *ob = cJSON_GetObjectItemCaseSensitive(e, "observers");
        if (cJSON_IsArray(ob)) {
            uint32_t best = 0; int k = 0; const cJSON *o;
            cJSON_ArrayForEach(o, ob) {
                if (++k > 500) break;
                if (!cJSON_IsObject(o)) continue;
                nd.observers++;
                uint32_t pc = rg_u32(o, "packetCount", 100000000u);
                if (pc >= best && (pc > best || !nd.best_obs[0])) {
                    const char *on = rg_str(o, "observer_name", 256);
                    if (!on) on = rg_str(o, "observer_id", 64);
                    if (on) {
                        best = pc; rg_text(nd.best_obs, sizeof nd.best_obs, on);
                        double v; nd.best_snr_ok = rg_num(o, "avgSnr", -40, 40, &v); nd.best_snr = nd.best_snr_ok ? (float)v : 0;
                    }
                }
            }
        }
        bool recent = nd.last_heard && ref && nd.last_heard <= ref + 300 && ref - nd.last_heard <= 86400;
        if (recent) {
            if (s->nodes_24h < 65535) s->nodes_24h++;
            if ((nd.role == RG_ROLE_REPEATER || nd.role == RG_ROLE_ROOM) && s->rpt_24h < 65535) s->rpt_24h++;
        }
        if (nd.role != RG_ROLE_REPEATER && nd.role != RG_ROLE_ROOM) continue;
        // keep the busiest RG_NODES_MAX (insertion into a list sorted by today's packets)
        int pos = s->n;
        while (pos > 0 && (s->nodes[pos - 1].today < nd.today || (s->nodes[pos - 1].today == nd.today && s->nodes[pos - 1].packets < nd.packets))) pos--;
        if (pos >= RG_NODES_MAX) continue;
        int last = s->n < RG_NODES_MAX ? s->n : RG_NODES_MAX - 1;
        memmove(&s->nodes[pos + 1], &s->nodes[pos], (size_t)(last - pos) * sizeof nd);
        s->nodes[pos] = nd;
        if (s->n < RG_NODES_MAX) s->n++;
    }
    // The server stops at our limit and only then drops blacklisted / hidden nodes, so a reply that fills most of the
    // limit may have been cut: show the counts as "at least". (Its order is the database's last-seen, which can differ
    // from stats.lastHeard, so the window can't prove the cut nodes are old.) Every entry counts, valid or not.
    s->saturated = seen >= RG_LIST_LIMIT * 9 / 10;
    cJSON_Delete(root);
    return true;
}

// /api/observers/metrics/summary?window=1h: every observer in the region; one with samples in the window is online.
static inline bool rg_parse_observers(const char *buf, size_t len, rg_snap_t *s) {
    cJSON *root = rg_parse(buf, len);
    const cJSON *arr = cJSON_IsObject(root) ? cJSON_GetObjectItemCaseSensitive(root, "observers") : NULL;
    if (!cJSON_IsArray(arr)) { cJSON_Delete(root); return false; }
    s->obs_total = s->obs_online = 0; s->obs_n = 0; s->obs_nf_ok = false;
    double nfsum = 0; int nfk = 0, k = 0;
    const cJSON *o;
    cJSON_ArrayForEach(o, arr) {
        if (++k > 1000) break;
        if (!cJSON_IsObject(o)) continue;
        const char *id = rg_str(o, "observer_id", 64);
        if (!id || !id[0]) continue;
        rg_obs_t ob; memset(&ob, 0, sizeof ob);
        const char *nm = rg_str(o, "observer_name", 256);
        rg_text(ob.name, sizeof ob.name, nm && nm[0] ? nm : id);
        rg_obs_key(id, ob.key);
        double la, lo;
        if (rg_num(o, "lat", -90, 90, &la) && rg_num(o, "lon", -180, 180, &lo) && (la != 0 || lo != 0)) { ob.pos_ok = true; ob.lat = (float)la; ob.lon = (float)lo; }
        ob.online = rg_u32(o, "sample_count", 1000000u) > 0;
        double v;
        if (rg_num(o, "current_noise_floor", -160, 0, &v)) { ob.nf_ok = true; ob.nf = (float)v; if (ob.online) { nfsum += v; nfk++; } }
        if (rg_num(o, "rx_airtime_pct_1h", 0, 100, &v)) { ob.rx_ok = true; ob.rx_pct = (float)v; }
        s->obs_total++;
        if (ob.online) s->obs_online++;
        if (s->obs_n < RG_OBS_MAX) s->obs[s->obs_n++] = ob;
    }
    if (nfk) { s->obs_nf_ok = true; s->obs_nf_avg = (float)(nfsum / nfk); }
    // online first, then by name, so the list reads well
    for (int i = 1; i < s->obs_n; i++) {
        rg_obs_t t = s->obs[i]; int j = i;
        while (j > 0 && ((t.online && !s->obs[j - 1].online) || (t.online == s->obs[j - 1].online && strcmp(t.name, s->obs[j - 1].name) < 0))) { s->obs[j] = s->obs[j - 1]; j--; }
        s->obs[j] = t;
    }
    cJSON_Delete(root);
    return true;
}

// /api/analytics/rf: hourly packet counts and the average SNR. The newest bucket is the hour in progress (when
// 'now' is unknown it is assumed to be, since a busy region always has traffic in the current hour); the sparkline
// holds the RG_HOURS complete hours before it, with missing hours as zero.
static inline bool rg_parse_rf(const char *buf, size_t len, int64_t now, rg_snap_t *s) {
    cJSON *root = rg_parse(buf, len);
    const cJSON *pph = cJSON_IsObject(root) ? cJSON_GetObjectItemCaseSensitive(root, "packetsPerHour") : NULL;
    if (!cJSON_IsArray(pph)) { cJSON_Delete(root); return false; }
    // newest bucket first
    int64_t newest = 0; const cJSON *e; int k = 0;
    cJSON_ArrayForEach(e, pph) {
        if (++k > 2000) break;
        int64_t t; if (cJSON_IsObject(e) && rg_iso(rg_str(e, "hour", 40), &t) && t > newest) newest = t;
    }
    uint32_t hours[RG_HOURS] = {0}; int64_t last = 0;
    if (newest) {
        int64_t cur = now > 0 ? now - now % 3600 : newest;          // the hour in progress
        last = cur - 3600;                                          // last complete hour
        if (newest < cur && cur - newest <= 3 * 3600) last = newest;  // server's data ends a little before our clock
        k = 0;
        cJSON_ArrayForEach(e, pph) {
            if (++k > 2000) break;
            int64_t t; double c;
            if (!cJSON_IsObject(e) || !rg_iso(rg_str(e, "hour", 40), &t) || !rg_num(e, "count", 0, 1e9, &c)) continue;
            if (t % 3600) continue;
            int64_t idx = (t - (last - (RG_HOURS - 1) * 3600)) / 3600;
            if (idx < 0 || idx >= RG_HOURS) continue;
            uint64_t sum = (uint64_t)hours[idx] + (uint64_t)c;        // duplicate buckets add up, saturating
            hours[idx] = sum > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)sum;
        }
    }
    const cJSON *snr = cJSON_GetObjectItemCaseSensitive(root, "snr");
    double v; bool snr_ok = cJSON_IsObject(snr) && rg_num(snr, "avg", -40, 40, &v);
    cJSON_Delete(root);
    if (!newest && !snr_ok) return false;                           // nothing usable: the caller keeps its old values
    memcpy(s->hours, hours, sizeof hours);
    s->hours_n = newest ? RG_HOURS : 0; s->last_hour = last; s->per_hour = newest ? hours[RG_HOURS - 1] : 0;
    s->snr_ok = snr_ok; s->snr_avg = snr_ok ? (float)v : 0;
    return true;
}
