// Settings backup file format (.hxb). Header-only so the host tests use the same code.
//
// File:  "HXBK" ver=1 kdf=1 0 0 | iters u32 | salt[16] | nonce[12] | plain_len u32   (44-byte header, all of it
//        authenticated as GCM AAD) | ciphertext[plain_len] | tag[16]
//        Key = PBKDF2-HMAC-SHA256(passphrase, salt, iters, 32 bytes); AES-256-GCM.
// Plain: "HXBP" ver=1 | created u32 | firmware[32] | count u16 | entries:
//        ns_len u8, ns, key_len u8, key, type u8, len u32, value   (little-endian)
// Restore checks every entry before anything is written: namespace on the allow list, key names NVS accepts,
// known types, sane sizes. Wrong passphrase or any changed byte = the tag fails, nothing is restored.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#define BK_HDR 44
#define BK_TAG 16
#define BK_ITERS 100000u
#define BK_ITERS_MIN 10000u
#define BK_ITERS_MAX 2000000u
#define BK_PLAIN_MAX (160u * 1024u)
#define BK_VAL_MAX (64u * 1024u)
#define BK_PASS_MIN 8
#define BK_PASS_MAX 64

enum { BK_U8 = 1, BK_I8, BK_U16, BK_I16, BK_U32, BK_I32, BK_U64, BK_I64, BK_STR, BK_BLOB };

// Settings that travel in a backup. Left out on purpose: hxdiag (restart log, this board's history) and the GPS
// positions in hxarea (positions stay on the device).
static const char *const BK_NS[] = {"hx", "hxui", "hxnode", "hxtone", "hxnet", "hxmqtt", "hxrgn", "hxdev", "hxweb", "hxrs", "hxarea", "hxlink"};
#define BK_NS_N ((int)(sizeof BK_NS / sizeof BK_NS[0]))
static inline bool bk_ns_ok(const char *ns) { for (int i = 0; i < BK_NS_N; i++) if (!strcmp(ns, BK_NS[i])) return true; return false; }
static inline bool bk_key_skip(const char *ns, const char *key) { return !strcmp(ns, "hxarea") && (!strcmp(key, "pos") || !strcmp(key, "fix")); }
static inline bool bk_name_ok(const uint8_t *s, size_t n) {   // NVS names: 1..15 printable ASCII
    if (n < 1 || n > 15) return false;
    for (size_t i = 0; i < n; i++) if (s[i] < 0x21 || s[i] > 0x7E) return false;
    return true;
}
static inline int bk_int_size(uint8_t t) { return t == BK_U8 || t == BK_I8 ? 1 : t == BK_U16 || t == BK_I16 ? 2 : t == BK_U32 || t == BK_I32 ? 4 : t == BK_U64 || t == BK_I64 ? 8 : 0; }

static inline void bk_w32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }
static inline uint32_t bk_r32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

typedef struct { uint32_t iters, plain_len; uint8_t salt[16], nonce[12]; } bk_hdr_t;
static inline void bk_hdr_pack(const bk_hdr_t *h, uint8_t *b) {
    memcpy(b, "HXBK", 4); b[4] = 1; b[5] = 1; b[6] = b[7] = 0;
    bk_w32(b + 8, h->iters); memcpy(b + 12, h->salt, 16); memcpy(b + 28, h->nonce, 12); bk_w32(b + 40, h->plain_len);
}
// file_len = the whole file; false unless it is a backup this version can open
static inline bool bk_hdr_parse(const uint8_t *b, size_t file_len, bk_hdr_t *h) {
    if (file_len < BK_HDR + BK_TAG || memcmp(b, "HXBK", 4) || b[4] != 1 || b[5] != 1 || b[6] || b[7]) return false;
    h->iters = bk_r32(b + 8); memcpy(h->salt, b + 12, 16); memcpy(h->nonce, b + 28, 12); h->plain_len = bk_r32(b + 40);
    return h->iters >= BK_ITERS_MIN && h->iters <= BK_ITERS_MAX && h->plain_len >= 42 && h->plain_len <= BK_PLAIN_MAX &&
           file_len == (size_t)BK_HDR + h->plain_len + BK_TAG;
}

// ---- plain part: writer ----
typedef struct { uint8_t *b; size_t cap, n; uint16_t count; bool over; } bk_w_t;
static inline void bk_put(bk_w_t *w, const void *p, size_t n) {
    if (w->over || w->n + n > w->cap) { w->over = true; return; }
    memcpy(w->b + w->n, p, n); w->n += n;
}
static inline void bk_begin(bk_w_t *w, uint8_t *buf, size_t cap, uint32_t created, const char *fw) {
    w->b = buf; w->cap = cap; w->n = 0; w->count = 0; w->over = false;
    uint8_t h[42] = {'H', 'X', 'B', 'P', 1}; bk_w32(h + 5, created);
    size_t fl = strlen(fw); if (fl > 31) fl = 31; memcpy(h + 9, fw, fl);   // h[9..40] firmware, NUL padded; h[41] unused
    bk_put(w, h, 42); bk_put(w, "\0\0", 2);                                    // count, filled in by bk_end
}
static inline bool bk_entry(bk_w_t *w, const char *ns, const char *key, uint8_t type, const void *val, uint32_t len) {
    size_t nl = strlen(ns), kl = strlen(key);
    if (!bk_name_ok((const uint8_t *)ns, nl) || !bk_name_ok((const uint8_t *)key, kl) || len > BK_VAL_MAX || w->count == 65535) return false;
    uint8_t c = (uint8_t)nl; bk_put(w, &c, 1); bk_put(w, ns, nl);
    c = (uint8_t)kl; bk_put(w, &c, 1); bk_put(w, key, kl);
    uint8_t l[5] = {type}; bk_w32(l + 1, len); bk_put(w, l, 5); bk_put(w, val, len);
    if (w->over) return false;
    w->count++; return true;
}
static inline bool bk_end(bk_w_t *w) {
    if (w->over || w->n > BK_PLAIN_MAX) return false;
    w->b[42] = (uint8_t)w->count; w->b[43] = (uint8_t)(w->count >> 8); return true;
}

// ---- plain part: reader (call bk_check first; it validates everything bk_next relies on) ----
typedef struct { char ns[16], key[16]; uint8_t type; uint32_t len; const uint8_t *val; } bk_ent_t;
typedef struct { uint32_t created; char fw[32]; uint16_t count; } bk_info_t;
static inline bool bk_next(const uint8_t *p, size_t n, size_t *off, bk_ent_t *e) {
    size_t o = *off;
    if (o + 1 > n) return false;
    size_t nl = p[o++];
    if (o + nl + 1 > n || !bk_name_ok(p + o, nl)) return false;
    memcpy(e->ns, p + o, nl); e->ns[nl] = 0; o += nl;
    size_t kl = p[o++];
    if (o + kl + 5 > n || !bk_name_ok(p + o, kl)) return false;
    memcpy(e->key, p + o, kl); e->key[kl] = 0; o += kl;
    e->type = p[o]; e->len = bk_r32(p + o + 1); o += 5;
    if (e->len > BK_VAL_MAX || e->len > n - o) return false;
    e->val = p + o; o += e->len;
    if (e->type < BK_U8 || e->type > BK_BLOB) return false;
    if (bk_int_size(e->type) && e->len != (uint32_t)bk_int_size(e->type)) return false;
    if (e->type == BK_STR && (e->len < 1 || e->val[e->len - 1] != 0 || memchr(e->val, 0, e->len) != e->val + e->len - 1)) return false;
    *off = o; return true;
}
// every entry well-formed, on the allow list, nothing extra at the end
static inline bool bk_check(const uint8_t *p, size_t n, bk_info_t *info) {
    if (n < 44 || n > BK_PLAIN_MAX || memcmp(p, "HXBP", 4) || p[4] != 1) return false;
    info->created = bk_r32(p + 5); memcpy(info->fw, p + 9, 31); info->fw[31] = 0;
    for (int i = 0; info->fw[i]; i++) if (info->fw[i] < 0x20 || info->fw[i] > 0x7E) info->fw[i] = '?';
    info->count = (uint16_t)(p[42] | p[43] << 8);
    size_t off = 44; bk_ent_t e;
    for (unsigned i = 0; i < info->count; i++) {
        if (!bk_next(p, n, &off, &e) || !bk_ns_ok(e.ns) || bk_key_skip(e.ns, e.key)) return false;
    }
    return off == n;
}
