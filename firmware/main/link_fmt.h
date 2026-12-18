// Hoptics Link v1: wire format shared by the console (link.cpp) and the host tests. Spec: docs/hoptics-link.md.
//
// Discovery  UDP 47474 broadcast "HXL1?" -> each board answers (unicast) with JSON
//            {"hxl":1,"id":"<12 hex>","name":"...","kind":"repeater|companion|scope|...","fw":"...","port":<tcp>}
// Pairing    the console makes a 16-character code (80 random bits, Crockford base32, shown as 4 groups);
//            the user types it on the board. Both derive key = HMAC-SHA256("hoptics-link-v1", code).
// Status     GET /hxlink/v1/status?c=<console id>&n=<nonce, 32 hex>&m=<HMAC(key, "req|" c "|" n), 64 hex>
//            200, JSON body (link_stat_t fields), header X-HXL-Mac: HMAC(key, "rsp|" n "|" body), 64 hex.
//            Read-only: there are no commands in v1.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <strings.h>
#include "mbedtls/md.h"
#include "cJSON.h"

#define LINK_PORT 47474
#define LINK_BODY_MAX 4096
#define LINK_NAME 32

static const char LINK_B32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";   // Crockford: no I L O U

// 10 random bytes -> "XXXX-XXXX-XXXX-XXXX" (out >= 20)
static inline void link_code_make(const uint8_t r[10], char *out) {
    int o = 0, bits = 0; uint32_t acc = 0, k = 0;
    for (int i = 0; i < 10; i++) {
        acc = (acc << 8) | r[i]; bits += 8;
        while (bits >= 5) { bits -= 5; if (k && k % 4 == 0) out[o++] = '-'; out[o++] = LINK_B32[(acc >> bits) & 31]; k++; }
    }
    out[o] = 0;
}
// typed code -> 16 canonical characters (out >= 17); false if it can't be one. Dashes and spaces are ignored,
// lower case accepted, O read as 0 and I/L as 1 (as Crockford base32 does).
static inline bool link_code_norm(const char *in, char *out) {
    int n = 0;
    for (const char *p = in; *p; p++) {
        char c = *p;
        if (c == '-' || c == ' ') continue;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c == 'O') c = '0'; else if (c == 'I' || c == 'L') c = '1';
        if (!strchr(LINK_B32, c) || !c || n >= 16) return false;
        out[n++] = c;
    }
    out[n] = 0;
    return n == 16;
}
static inline bool link_hmac(const uint8_t *key, size_t kn, const void *msg, size_t mn, uint8_t out[32]) {
    return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, kn, (const unsigned char *)msg, mn, out) == 0;
}
static inline bool link_key(const char *code_norm, uint8_t key[32]) {
    static const char L[] = "hoptics-link-v1";
    return strlen(code_norm) == 16 && link_hmac((const uint8_t *)L, sizeof L - 1, code_norm, 16, key);
}
static inline void link_hex(const uint8_t *b, size_t n, char *out) { static const char H[] = "0123456789abcdef"; for (size_t i = 0; i < n; i++) { out[2 * i] = H[b[i] >> 4]; out[2 * i + 1] = H[b[i] & 15]; } out[2 * n] = 0; }
// constant-time: does hex text (64 chars, any case) equal the 32-byte mac?
static inline bool link_mac_eq(const char *hex, const uint8_t mac[32]) {
    if (!hex || strlen(hex) != 64) return false;
    uint8_t d = 0;
    for (int i = 0; i < 32; i++) {
        uint8_t v = 0;
        for (int j = 0; j < 2; j++) {
            char c = hex[2 * i + j]; uint8_t x;
            if (c >= '0' && c <= '9') x = (uint8_t)(c - '0'); else if (c >= 'a' && c <= 'f') x = (uint8_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') x = (uint8_t)(c - 'A' + 10); else return false;
            v = (uint8_t)(v << 4 | x);
        }
        d |= (uint8_t)(v ^ mac[i]);
    }
    return d == 0;
}
static inline bool link_id_ok(const char *s) {          // 12 lower-case hex
    if (!s || strlen(s) != 12) return false;
    for (int i = 0; i < 12; i++) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return true;
}
// text for the screen: control characters become spaces, cut on a UTF-8 character boundary
static inline void link_clean(const char *src, char *out, size_t n) {
    size_t i = 0;
    if (n < 1) return;
    for (const unsigned char *p = (const unsigned char *)src; p && *p && i < n - 1; p++) out[i++] = *p < 0x20 || *p == 0x7F ? ' ' : (char)*p;
    if (i == n - 1 && src[i]) {                                                        // cut: drop a partial character
        size_t k = i; while (k && ((unsigned char)out[k - 1] & 0xC0) == 0x80) k--;
        if (k && ((unsigned char)out[k - 1] & 0x80)) {
            unsigned char lead = (unsigned char)out[k - 1]; size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
            if (i - (k - 1) < need) i = k - 1;
        }
    }
    out[i] = 0;
}
static inline void link_str(const cJSON *o, const char *k, char *out, size_t n) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (n) out[0] = 0;
    if (cJSON_IsString(v) && v->valuestring) link_clean(v->valuestring, out, n);
}

// cJSON parses nested arrays by recursion: refuse deep nesting before it can run a task's stack out
static inline bool link_shallow(const char *js, size_t n, int max) {
    int d = 0; bool str = false, esc = false;
    for (size_t i = 0; i < n; i++) {
        char c = js[i];
        if (str) { if (esc) esc = false; else if (c == '\\') esc = true; else if (c == '"') str = false; continue; }
        if (c == '"') str = true;
        else if (c == '[' || c == '{') { if (++d > max) return false; }
        else if (c == ']' || c == '}') d--;
    }
    return true;
}

typedef struct { char id[13], name[LINK_NAME], kind[16], fw[32]; uint16_t port; } link_hello_t;
static inline bool link_parse_hello(const char *js, size_t n, link_hello_t *h) {
    memset(h, 0, sizeof *h);
    if (n > 1024 || !link_shallow(js, n, 4)) return false;
    cJSON *o = cJSON_ParseWithLength(js, n);
    if (!o) return false;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, "hxl"), *pt = cJSON_GetObjectItemCaseSensitive(o, "port");
    bool ok = cJSON_IsObject(o) && cJSON_IsNumber(v) && v->valuedouble == 1 && cJSON_IsNumber(pt) && pt->valuedouble >= 1 && pt->valuedouble <= 65535 &&
              pt->valuedouble == (int)pt->valuedouble;
    if (ok) {
        link_str(o, "id", h->id, sizeof h->id); link_str(o, "name", h->name, sizeof h->name);
        link_str(o, "kind", h->kind, sizeof h->kind); link_str(o, "fw", h->fw, sizeof h->fw);
        h->port = (uint16_t)pt->valuedouble;
        ok = link_id_ok(h->id) && h->name[0];
    }
    cJSON_Delete(o);
    return ok;
}

// status: every field optional; LS_* bits say which came
enum { LS_UP = 1, LS_BATT = 2, LS_MV = 4, LS_TEMP = 8, LS_RXTX = 16, LS_NOISE = 32, LS_NB = 64, LS_RADIO = 128, LS_AIR = 256, LS_LAST = 512 };
typedef struct {
    uint32_t has;
    char name[LINK_NAME], kind[16], fw[32];
    uint32_t uptime_s, rx, tx;
    int batt_pct, batt_mv, noise_dbm, neighbors, sf, last_rssi;
    float temp_c, freq_mhz, bw_khz, airtime_pct, last_snr;
    int nalerts; char alerts[3][72];
} link_stat_t;
static inline bool link_num(const cJSON *o, const char *k, double lo, double hi, double *out) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble) || v->valuedouble < lo || v->valuedouble > hi) return false;
    *out = v->valuedouble; return true;
}
static inline bool link_parse_status(const char *js, size_t n, link_stat_t *s) {
    memset(s, 0, sizeof *s);
    if (n > LINK_BODY_MAX || !link_shallow(js, n, 4)) return false;
    cJSON *o = cJSON_ParseWithLength(js, n);
    if (!o || !cJSON_IsObject(o)) { cJSON_Delete(o); return false; }
    double a, b;
    link_str(o, "name", s->name, sizeof s->name); link_str(o, "kind", s->kind, sizeof s->kind); link_str(o, "fw", s->fw, sizeof s->fw);
    if (link_num(o, "uptime_s", 0, 4e9, &a)) { s->uptime_s = (uint32_t)a; s->has |= LS_UP; }
    if (link_num(o, "batt_pct", 0, 100, &a)) { s->batt_pct = (int)a; s->has |= LS_BATT; }
    if (link_num(o, "batt_mv", 0, 60000, &a)) { s->batt_mv = (int)a; s->has |= LS_MV; }
    if (link_num(o, "temp_c", -60, 150, &a)) { s->temp_c = (float)a; s->has |= LS_TEMP; }
    if (link_num(o, "rx", 0, 4e9, &a) && link_num(o, "tx", 0, 4e9, &b)) { s->rx = (uint32_t)a; s->tx = (uint32_t)b; s->has |= LS_RXTX; }
    if (link_num(o, "noise_dbm", -160, 0, &a)) { s->noise_dbm = (int)a; s->has |= LS_NOISE; }
    if (link_num(o, "neighbors", 0, 10000, &a)) { s->neighbors = (int)a; s->has |= LS_NB; }
    double f, sf, bw;
    if (link_num(o, "freq_mhz", 100, 3000, &f) && link_num(o, "sf", 5, 12, &sf) && link_num(o, "bw_khz", 7, 1700, &bw)) {
        s->freq_mhz = (float)f; s->sf = (int)sf; s->bw_khz = (float)bw; s->has |= LS_RADIO;
    }
    if (link_num(o, "airtime_pct", 0, 100, &a)) { s->airtime_pct = (float)a; s->has |= LS_AIR; }
    if (link_num(o, "last_rssi", -200, 20, &a) && link_num(o, "last_snr", -40, 40, &b)) { s->last_rssi = (int)a; s->last_snr = (float)b; s->has |= LS_LAST; }
    const cJSON *al = cJSON_GetObjectItemCaseSensitive(o, "alerts"), *it;
    if (cJSON_IsArray(al)) cJSON_ArrayForEach(it, al) {
        if (s->nalerts >= 3) break;
        if (!cJSON_IsString(it) || !it->valuestring) continue;
        link_clean(it->valuestring, s->alerts[s->nalerts], sizeof s->alerts[0]);
        if (s->alerts[s->nalerts][0]) s->nalerts++;
    }
    cJSON_Delete(o);
    return true;
}

// An HTTP/1.x reply (Connection: close) read whole into buf[0..n), buf[n] == 0. Returns the status code or -1.
// Body and the X-HXL-Mac header out. Chunked replies, a Content-Length that doesn't match and bodies over
// LINK_BODY_MAX are refused (-1). buf is changed (the header end is cut).
static inline int link_http_parse(char *buf, size_t n, const char **body, size_t *blen, char mac[65]) {
    *body = NULL; *blen = 0; mac[0] = 0;
    char *hend = strstr(buf, "\r\n\r\n");
    int code = 0;
    if (!hend || (size_t)(hend - buf) > n || sscanf(buf, "HTTP/1.%*1[01] %3d", &code) != 1 || code < 100 || code > 599) return -1;
    *hend = 0;
    long clen = -1;
    for (char *ln = strstr(buf, "\r\n"); ln; ln = strstr(ln + 2, "\r\n")) {
        char *v = ln + 2;
        if (!strncasecmp(v, "x-hxl-mac:", 10)) { v += 10; while (*v == ' ') v++; size_t k = strcspn(v, "\r"); if (k == 64) { memcpy(mac, v, 64); mac[64] = 0; } }
        else if (!strncasecmp(v, "content-length:", 15)) { char *e; clen = strtol(v + 15, &e, 10); if (clen < 0) return -1; }
        else if (!strncasecmp(v, "transfer-encoding:", 18)) return -1;     // v1 replies are never chunked
    }
    *body = hend + 4; *blen = n - (size_t)(*body - buf);
    if ((clen >= 0 && (size_t)clen != *blen) || *blen > LINK_BODY_MAX) return -1;
    return code;
}
