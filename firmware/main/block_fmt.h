// Blocked senders: whose messages the console drops (no line, no chime, no notice). The same rules as Hoptics-MC and
// Hoptics Zero: a direct-message contact is blocked by its key, and a channel sender by name (channel posts carry only
// a name). Blocking from a direct chat records both, so that person's channel posts under the same name go too.
// At most HX_BLOCK_MAX; adding one more drops the oldest. Header-only (host tests use it too). No locking here.
//
// Saved as one NVS blob: "HXB1", then each entry: has-key byte (0/1), 6 key bytes, name length byte (0..31), name.
// Anything that doesn't parse exactly is ignored from that entry on (a damaged blob can only shorten the list).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stddef.h>

#define HX_BLOCK_MAX 32
#define HX_BLOCK_NAME 32                                   // with the NUL
#define HX_BLOCK_BLOB (4 + HX_BLOCK_MAX * (1 + 6 + 1 + HX_BLOCK_NAME - 1))

typedef struct { bool has_key; uint8_t key[6]; char name[HX_BLOCK_NAME]; } hx_block_t;
typedef struct { hx_block_t e[HX_BLOCK_MAX]; int n; } hx_block_list_t;

// a name as it is kept: printable ASCII and UTF-8 bytes only, cut to fit, never split inside a UTF-8 character
static inline void hx_block_name(char out[HX_BLOCK_NAME], const char *in) {
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)(in ? in : ""); *p && o < HX_BLOCK_NAME - 1; p++)
        if (*p >= 0x20 && *p != 0x7F) out[o++] = (char)*p;
    // the last character may have been cut: find its lead byte and drop it if its bytes don't all fit
    size_t s = o, k = 0;
    while (s && k < 3 && ((unsigned char)out[s - 1] & 0xC0) == 0x80) { s--; k++; }
    if (s && (unsigned char)out[s - 1] >= 0xC0) {
        unsigned char lead = (unsigned char)out[s - 1];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
        if (o - (s - 1) < need) o = s - 1;
    }
    out[o] = 0;
}

static inline bool hx_block_dm(const hx_block_list_t *l, const uint8_t key[6]) {
    for (int i = 0; i < l->n; i++) if (l->e[i].has_key && !memcmp(l->e[i].key, key, 6)) return true;
    return false;
}
static inline bool hx_block_chan(const hx_block_list_t *l, const char *from) {
    if (!from || !from[0]) return false;                   // an unsigned post can't be matched to anyone
    for (int i = 0; i < l->n; i++) if (l->e[i].name[0] && !strcmp(l->e[i].name, from)) return true;
    return false;
}

// add, or fill in what an existing entry for the same key or name lacks. false: nothing to block by.
static inline bool hx_block_add(hx_block_list_t *l, const char *name, const uint8_t *key) {
    char nm[HX_BLOCK_NAME]; hx_block_name(nm, name);
    if (!nm[0] && !key) return false;
    for (int i = 0; i < l->n; i++) {
        hx_block_t *b = &l->e[i];
        if ((key && b->has_key && !memcmp(b->key, key, 6)) || (nm[0] && !strcmp(b->name, nm))) {
            if (key && !b->has_key) { memcpy(b->key, key, 6); b->has_key = true; }
            if (!b->name[0]) memcpy(b->name, nm, sizeof nm);
            return true;
        }
    }
    if (l->n >= HX_BLOCK_MAX) { memmove(&l->e[0], &l->e[1], sizeof l->e[0] * (HX_BLOCK_MAX - 1)); l->n = HX_BLOCK_MAX - 1; }
    hx_block_t *b = &l->e[l->n++];
    memset(b, 0, sizeof *b);
    memcpy(b->name, nm, sizeof nm);
    if (key) { memcpy(b->key, key, 6); b->has_key = true; }
    return true;
}
static inline bool hx_block_remove(hx_block_list_t *l, int i) {
    if (i < 0 || i >= l->n) return false;
    memmove(&l->e[i], &l->e[i + 1], sizeof l->e[0] * (size_t)(l->n - i - 1));
    l->n--;
    memset(&l->e[l->n], 0, sizeof l->e[0]);
    return true;
}

// out must hold HX_BLOCK_BLOB bytes; returns the bytes written
static inline size_t hx_block_save(const hx_block_list_t *l, uint8_t *out) {
    size_t o = 0;
    memcpy(out, "HXB1", 4); o = 4;
    for (int i = 0; i < l->n && i < HX_BLOCK_MAX; i++) {
        const hx_block_t *b = &l->e[i];
        size_t nl = strnlen(b->name, HX_BLOCK_NAME - 1);
        out[o++] = b->has_key ? 1 : 0;
        memcpy(out + o, b->key, 6); o += 6;
        out[o++] = (uint8_t)nl;
        memcpy(out + o, b->name, nl); o += nl;
    }
    return o;
}
static inline void hx_block_load(hx_block_list_t *l, const uint8_t *in, size_t len) {
    memset(l, 0, sizeof *l);
    if (!in || len < 4 || len > HX_BLOCK_BLOB || memcmp(in, "HXB1", 4)) return;
    size_t at = 4;
    while (at < len && l->n < HX_BLOCK_MAX) {
        if (len - at < 8) return;                          // has-key + key + name length
        uint8_t hk = in[at], nl = in[at + 7];
        if (hk > 1 || nl > HX_BLOCK_NAME - 1 || len - at - 8 < nl) return;
        hx_block_t b; memset(&b, 0, sizeof b);
        b.has_key = hk == 1; memcpy(b.key, in + at + 1, 6);
        char raw[HX_BLOCK_NAME]; memcpy(raw, in + at + 8, nl); raw[nl] = 0;
        hx_block_name(b.name, raw);
        if (strlen(b.name) != nl) return;                  // control bytes, a NUL or a split character: not ours
        if (!b.has_key && !b.name[0]) return;
        l->e[l->n++] = b;
        at += 8 + nl;
    }
}
