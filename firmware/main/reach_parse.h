// Reach: parsers for the CoreScope replies the Reach page asks for, kept free of ESP-IDF calls so they run in the
// host tests. They accept what Hoptics Scope's Reach accepts (hoptics_scope_reach.py), and are stricter where a
// field is only shown: keys must be hex, names lose invisible format characters (bidi overrides, zero-width).
// Every value is hostile: types, ranges and lengths are checked, lists are walked only so far and cut cleanly
// (the first N kept, 'cut' / 'more' set), and nested JSON inside a string is depth-checked before parsing too.
//
//   /api/packets?hash=<16 hex>&limit=1     {"packets":[{hash, route_type, payload_type, first_seen, decoded_json}]}
//   /api/traces/<hash>                     {"traces":[{observer, observer_name, snr, path_json}]}
//   /api/resolve-hops?hops=AA,BBCC,...     {"resolved":{"BBCC":{confidence, candidates:[{name, pubkey, lat, lon}]}}}
//   /api/nodes/<key>/reach?days=3          {"links":[{name, pubkey, lat, lon, we_hear, they_hear}], direct_observers, window, reliable_tokens}
//   /api/nodes/search?q=...                {"nodes":[{public_key | pubkey, name, role, lat, lon, last_seen}]}
//   /api/packets?node=<key>&type=4&limit=25   adverts: {"packets":[{hash, decoded_json:{pubKey}}]}
#pragma once
#include <stdlib.h>
#include "region_parse.h"
#include "reach.h"
#include "reach_calc.h"   // rx_placed

#define RX_JSON_MAX   8192     // decoded_json / path_json strings longer than this aren't looked into
#define RX_PATH_IN    64       // a route with more hops than this isn't a MeshCore route: the report is dropped
#define RX_BATCH      60       // path codes per resolve-hops request
#define RX_TRACES_IN  300      // reports looked at per packet (Scope keeps as many)
#define RX_PLACES_IN  160      // resolve-hops entries looked at
#define RX_CANDS_IN   60       // candidates counted per code
#define RX_LINKS_IN   300
#define RX_DIRECT_IN  30
#define RX_FIND_IN    200
#define RX_ADV_IN     25

// ---------------- small helpers ----------------
// A number as Python's float() takes it: a JSON number or a numeric string, finite, within [lo, hi].
static inline bool rx_num(const cJSON *v, double lo, double hi, double *out) {
    double d;
    if (cJSON_IsNumber(v)) d = v->valuedouble;
    else if (cJSON_IsString(v) && v->valuestring) {
        const char *s = v->valuestring;
        size_t L = strnlen(s, 41);
        if (!L || L > 40) return false;
        for (size_t i = 0; i < L; i++) if (s[i] == 'x' || s[i] == 'X') return false;   // no hex floats
        char *end; d = strtod(s, &end);
        while (*end == ' ') end++;
        if (end == s || *end) return false;
    } else return false;
    if (!isfinite(d) || d < lo || d > hi) return false;
    *out = d; return true;
}
static inline bool rx_numk(const cJSON *o, const char *k, double lo, double hi, double *out) {
    return rx_num(cJSON_GetObjectItemCaseSensitive(o, k), lo, hi, out);
}
// A whole count 0 .. 1e9-1 (Scope's count()); anything else is 0.
static inline uint32_t rx_count(const cJSON *o, const char *k) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!cJSON_IsNumber(v)) return 0;
    double d = v->valuedouble;
    return isfinite(d) && d >= 0 && d < 1e9 && d == floor(d) ? (uint32_t)d : 0;
}
// A place: out of range and 0,0 count as not shared (Scope's spot()).
static inline bool rx_spot(const cJSON *o, float *lat, float *lon) {
    double la, lo;
    if (!rx_numk(o, "lat", -85, 85, &la) || !rx_numk(o, "lon", -180, 180, &lo) || (fabs(la) < 0.01 && fabs(lo) < 0.01)) { *lat = *lon = 0; return false; }
    *lat = (float)la; *lon = (float)lo; return true;
}
static inline bool rx_spot_ok(float lat, float lon) { return rx_placed(lat, lon); }
// Display text: a string (or a number, as Scope's str() would show it) cleaned by rg_text, then without invisible
// format characters (bidi controls, zero-width, soft hyphen, tags) and with every run of spaces made one space.
static inline void rx_text(char *out, size_t n, const cJSON *v) {
    if (!n) return;
    char tmp[160]; tmp[0] = 0;
    if (cJSON_IsString(v) && v->valuestring) rg_text(tmp, sizeof tmp, v->valuestring);
    else if (cJSON_IsNumber(v) && isfinite(v->valuedouble)) snprintf(tmp, sizeof tmp, "%.15g", v->valuedouble);
    size_t k = 0; bool sp = true;                       // sp: nothing or a space written last (drops leading spaces)
    for (size_t i = 0; tmp[i];) {                       // tmp is valid UTF-8 (rg_text), so each lead byte gives the length
        const unsigned char *p = (const unsigned char *)tmp + i;
        size_t l = p[0] < 0x80 ? 1 : p[0] < 0xE0 ? 2 : p[0] < 0xF0 ? 3 : 4;
        uint32_t cp = l == 1 ? p[0] : l == 2 ? (p[0] & 0x1Fu) : l == 3 ? (p[0] & 0x0Fu) : (p[0] & 0x07u);
        for (size_t j = 1; j < l; j++) cp = cp << 6 | (p[j] & 0x3Fu);
        bool fmt = cp == 0xAD || cp == 0x61C || cp == 0x180E || (cp >= 0x200B && cp <= 0x200F) || (cp >= 0x202A && cp <= 0x202E) ||
                   (cp >= 0x2060 && cp <= 0x206F) || cp == 0xFEFF || (cp >= 0xFFF9 && cp <= 0xFFFB) || (cp >= 0xE0000 && cp <= 0xE007F);
        bool space = cp == ' ' || (cp >= 0x80 && cp <= 0xA0) || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) ||
                     cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000;
        i += l;
        if (fmt) continue;
        if (space) { if (!sp && k + 2 <= n) { out[k++] = ' '; sp = true; } continue; }
        if (k + l + 1 > n) break;
        memcpy(out + k, p, l); k += l; sp = false;
    }
    while (k && out[k - 1] == ' ') k--;
    out[k] = 0;
}
static inline void rx_textk(char *out, size_t n, const cJSON *o, const char *k) { rx_text(out, n, cJSON_GetObjectItemCaseSensitive(o, k)); }
static inline int rx_hexv(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
// A key shown next to a name: the first 12 characters of a string, upper case, only if they are all hex.
static inline void rx_key12(const cJSON *v, char out[13]) {
    out[0] = 0;
    if (!cJSON_IsString(v) || !v->valuestring) return;
    size_t n = strnlen(v->valuestring, 12);
    for (size_t i = 0; i < n; i++) if (rx_hexv(v->valuestring[i]) < 0) return;
    for (size_t i = 0; i < n; i++) { char c = v->valuestring[i]; out[i] = (char)(c >= 'a' ? c - 32 : c); }
    out[n] = 0;
}
// A full public key: exactly 64 hex digits, written lower case (CoreScope's node id).
static inline bool rx_key64(const char *s, char out[RX_KEY_HEX + 1]) {
    if (!s || strnlen(s, RX_KEY_HEX + 1) != RX_KEY_HEX) return false;
    for (int i = 0; i < RX_KEY_HEX; i++) { if (rx_hexv(s[i]) < 0) return false; }
    for (int i = 0; i < RX_KEY_HEX; i++) out[i] = (char)(s[i] >= 'A' && s[i] <= 'F' ? s[i] + 32 : s[i]);
    out[RX_KEY_HEX] = 0;
    return true;
}
// Packet hash: exactly 16 hex digits.
static inline bool rx_hash_parse(const char *s, uint8_t out[8]) {
    if (!s || strnlen(s, 17) != 16) return false;
    for (int i = 0; i < 8; i++) {
        int a = rx_hexv(s[2 * i]), b = rx_hexv(s[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        out[i] = (uint8_t)(a << 4 | b);
    }
    return true;
}
static inline void rx_hash_hex(const uint8_t h[8], char out[17]) {
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 8; i++) { out[2 * i] = hx[h[i] >> 4]; out[2 * i + 1] = hx[h[i] & 15]; }
    out[16] = 0;
}
// A path code: 1..3 bytes as 2, 4 or 6 hex digits (either case).
static inline bool rx_code(const char *s, size_t L, uint8_t code[3], uint8_t *hs) {
    if (!s || (L != 2 && L != 4 && L != 6)) return false;
    for (size_t i = 0; i < L / 2; i++) {
        int a = rx_hexv(s[2 * i]), b = rx_hexv(s[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        code[i] = (uint8_t)(a << 4 | b);
    }
    *hs = (uint8_t)(L / 2);
    return true;
}
static inline void rx_code_hex(const uint8_t *code, uint8_t hs, char out[7]) {
    static const char hx[] = "0123456789ABCDEF";
    uint8_t k = 0;
    for (uint8_t i = 0; i < hs && i < 3; i++) { out[k++] = hx[code[i] >> 4]; out[k++] = hx[code[i] & 15]; }
    out[k] = 0;
}
// JSON text inside a string field (decoded_json, path_json): depth-checked, and nothing may follow the value.
static inline cJSON *rx_parse_inner(const char *s, size_t n) {
    if (!s || !n || n >= RX_JSON_MAX || !rg_depth_ok(s, n, RG_DEPTH_MAX)) return NULL;
    const char *end = NULL;
    cJSON *j = cJSON_ParseWithLengthOpts(s, n, &end, 0);
    if (!j) return NULL;
    while (end && end < s + n && (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')) end++;
    if (!end || end != s + n) { cJSON_Delete(j); return NULL; }
    return j;
}
// Scope's loads(): a short string is parsed (*own then holds the tree to free), anything else is used as it is.
static inline const cJSON *rx_loads(const cJSON *v, cJSON **own) {
    *own = NULL;
    if (cJSON_IsString(v) && v->valuestring) {
        size_t n = strnlen(v->valuestring, RX_JSON_MAX);
        if (n >= RX_JSON_MAX) return v;
        *own = rx_parse_inner(v->valuestring, n);
        return *own;
    }
    return v;
}
static inline const cJSON *rx_arr(const cJSON *root, const char *k) {
    const cJSON *a = cJSON_IsObject(root) ? cJSON_GetObjectItemCaseSensitive(root, k) : NULL;
    return cJSON_IsArray(a) ? a : NULL;
}

// ---------------- packet ----------------
// One node from a search or an advert (Scope's parse_node). The key comes from public_key, else pubkey.
static inline bool rx_node(const cJSON *n, const cJSON *keyv, rx_node_t *out) {
    memset(out, 0, sizeof *out);
    if (!cJSON_IsObject(n)) return false;
    if (!(cJSON_IsString(keyv) && keyv->valuestring && keyv->valuestring[0])) keyv = cJSON_GetObjectItemCaseSensitive(n, "pubkey");
    if (!cJSON_IsString(keyv) || !rx_key64(keyv->valuestring, out->key)) return false;
    rx_textk(out->name, sizeof out->name, n, "name");
    rx_textk(out->role, sizeof out->role, n, "role");
    rx_textk(out->last, sizeof out->last, n, "last_seen");
    out->placed = rx_spot(n, &out->lat, &out->lon);
    return true;
}
static inline void rx_place_from(const rx_node_t *n, rx_place_t *p) {
    memset(p, 0, sizeof *p);
    memcpy(p->name, n->name, sizeof p->name);
    for (int i = 0; i < 12; i++) { char c = n->key[i]; p->key[i] = (char)(c >= 'a' ? c - 32 : c); }
    p->key[12] = 0;
    p->lat = n->lat; p->lon = n->lon; p->placed = n->placed;
}
// /api/packets?hash=..&limit=1. 1 = found (hash, type, flood, when, origin filled; f is cleared first),
// 0 = this server hasn't seen it, -1 = not JSON.
static inline int rx_parse_packet(const char *buf, size_t len, const uint8_t hash[8], rx_follow_t *f) {
    memset(f, 0, sizeof *f);
    memcpy(f->hash, hash, 8); f->ptype = -1;
    cJSON *root = rg_parse(buf, len);
    if (!root) return -1;
    const cJSON *a = rx_arr(root, "packets"), *info = a ? cJSON_GetArrayItem(a, 0) : NULL;
    uint8_t h[8];
    const cJSON *hv = cJSON_IsObject(info) ? cJSON_GetObjectItemCaseSensitive(info, "hash") : NULL;
    if (!cJSON_IsString(hv) || !rx_hash_parse(hv->valuestring, h) || memcmp(h, hash, 8)) { cJSON_Delete(root); return 0; }
    const cJSON *rt = cJSON_GetObjectItemCaseSensitive(info, "route_type"), *ty = cJSON_GetObjectItemCaseSensitive(info, "payload_type");
    bool ty_int = cJSON_IsNumber(ty) && isfinite(ty->valuedouble) && ty->valuedouble == floor(ty->valuedouble);
    if (ty_int && ty->valuedouble >= 0 && ty->valuedouble <= 127) f->ptype = (int8_t)ty->valuedouble;
    bool ty9 = ty_int && ty->valuedouble == 9, ty4 = ty_int && ty->valuedouble == 4;
    // only a flood's path lists the repeaters that carried it (type 9 is TRACE: its path holds SNRs, not codes)
    f->flood = cJSON_IsNumber(rt) && (rt->valuedouble == 0 || rt->valuedouble == 1) && !ty9;
    rx_textk(f->when, sizeof f->when, info, "first_seen");
    if (ty4) {
        cJSON *own; const cJSON *d = rx_loads(cJSON_GetObjectItemCaseSensitive(info, "decoded_json"), &own);
        rx_node_t n;
        if (cJSON_IsObject(d) && rx_node(d, cJSON_GetObjectItemCaseSensitive(d, "pubKey"), &n)) { f->has_origin = true; rx_place_from(&n, &f->origin); }
        cJSON_Delete(own);
    }
    cJSON_Delete(root);
    return 1;
}
// A report's route: number of codes (0 = heard straight from the sender), or -1 when it isn't a route.
static inline int rx_path(const cJSON *v, uint8_t code[RX_PATH_IN][3], uint8_t hs[RX_PATH_IN]) {
    if (!v || cJSON_IsNull(v)) return 0;
    if (cJSON_IsString(v) && v->valuestring && (!v->valuestring[0] || !strcmp(v->valuestring, "null"))) return 0;
    cJSON *own; const cJSON *p = rx_loads(v, &own);
    int n = -1;
    if (cJSON_IsArray(p) && cJSON_GetArraySize(p) <= RX_PATH_IN) {
        n = 0;
        const cJSON *e;
        cJSON_ArrayForEach(e, p) {
            char t[16]; const char *s = NULL; size_t L = 0;
            if (cJSON_IsString(e) && e->valuestring) { s = e->valuestring; L = strnlen(s, 8); }
            else if (cJSON_IsNumber(e) && e->valuedouble >= 0 && e->valuedouble < 1e6 && e->valuedouble == floor(e->valuedouble)) {
                L = (size_t)snprintf(t, sizeof t, "%d", (int)e->valuedouble); s = t;   // Scope's str(): 12 -> "12"
            }
            if (n >= RX_PATH_IN || !rx_code(s, L, code[n], &hs[n])) { n = -1; break; }
            n++;
        }
    }
    cJSON_Delete(own);
    return n;
}
// Index of a path code in f->hop, adding it if new; -1 when the table is full.
static inline int rx_hop_index(rx_follow_t *f, const uint8_t code[3], uint8_t hs) {
    for (int i = 0; i < f->nh && i < RX_HOPS_MAX; i++)
        if (f->hop[i].hs == hs && !memcmp(f->hop[i].code, code, hs)) return i;
    if (f->nh >= RX_HOPS_MAX) return -1;
    rx_hop_t *h = &f->hop[f->nh];
    memset(h, 0, sizeof *h);
    memcpy(h->code, code, hs); h->hs = hs;
    return f->nh++;
}
// /api/traces/<hash>: every observer's report, after rx_parse_packet (it needs f->flood). A non-flood packet's
// paths are emptied: its path isn't a list of who carried it. false only when the reply isn't JSON.
static inline bool rx_parse_traces(const char *buf, size_t len, rx_follow_t *f) {
    f->nr = 0; f->nh = 0; f->cut = false;
    cJSON *root = rg_parse(buf, len);
    if (!root) return false;
    const cJSON *a = rx_arr(root, "traces"), *r;
    int k = 0;
    uint8_t code[RX_PATH_IN][3], hs[RX_PATH_IN];
    if (a) cJSON_ArrayForEach(r, a) {
        if (++k > RX_TRACES_IN) break;
        if (!cJSON_IsObject(r)) continue;
        char key[13];
        const char *ov = rg_str(r, "observer", 200);
        if (!rg_obs_key(ov, key)) continue;
        int np = rx_path(cJSON_GetObjectItemCaseSensitive(r, "path_json"), code, hs);
        if (np < 0) continue;
        if (f->nr >= RX_REPORTS_MAX) { f->cut = true; continue; }
        rx_report_t *o = &f->r[f->nr++];
        memset(o, 0, sizeof *o);
        memcpy(o->key, key, sizeof o->key);
        rx_textk(o->name, sizeof o->name, r, "observer_name");
        if (!o->name[0]) memcpy(o->name, key, sizeof key);
        double v; if (rx_numk(r, "snr", -40, 40, &v)) { o->has_snr = true; o->snr = (float)v; }
        if (!f->flood) continue;
        for (int j = 0; j < np; j++) {
            int ix = j < RX_RPATH_MAX ? rx_hop_index(f, code[j], hs[j]) : -1;
            if (ix < 0) { f->cut = true; break; }       // the route's first hops are kept; 'cut' says there was more
            o->p[o->np++] = (uint8_t)ix;
        }
    }
    cJSON_Delete(root);
    return true;
}
// The resolve-hops query for f->hop[start .. start+RX_BATCH): codes joined by "%2C" (an encoded ','). Returns the
// number of codes written (0 = none left). n must hold at least 9 bytes per code.
static inline int rx_hops_query(const rx_follow_t *f, int start, char *out, size_t n) {
    size_t k = 0; int c = 0;
    if (n) out[0] = 0;
    for (int i = start; i >= 0 && i < f->nh && i < RX_HOPS_MAX && c < RX_BATCH; i++) {
        char hx[7]; rx_code_hex(f->hop[i].code, f->hop[i].hs, hx);
        size_t need = strlen(hx) + (c ? 3 : 0);
        if (k + need + 1 > n) break;
        k += (size_t)snprintf(out + k, n - k, "%s%s", c ? "%2C" : "", hx);
        c++;
    }
    return c;
}
// /api/resolve-hops: names and places for the codes in f->hop. A code is sure only when exactly one repeater
// uses it and the server says the prefix is unique; nc is how many it offered (the first RX_CAND_MAX kept).
// Codes the server leaves out stay unknown (nc 0). false only when the reply isn't JSON.
static inline bool rx_parse_places(const char *buf, size_t len, rx_follow_t *f) {
    cJSON *root = rg_parse(buf, len);
    if (!root) return false;
    const cJSON *res = cJSON_IsObject(root) ? cJSON_GetObjectItemCaseSensitive(root, "resolved") : NULL, *e;
    int k = 0;
    if (cJSON_IsObject(res)) cJSON_ArrayForEach(e, res) {
        if (++k > RX_PLACES_IN) break;
        uint8_t code[3], hs;
        if (!e->string || !cJSON_IsObject(e) || !rx_code(e->string, strnlen(e->string, 8), code, &hs)) continue;
        int ix = -1;
        for (int i = 0; i < f->nh && i < RX_HOPS_MAX; i++) if (f->hop[i].hs == hs && !memcmp(f->hop[i].code, code, hs)) { ix = i; break; }
        if (ix < 0) continue;                           // not a code we asked about
        rx_hop_t *h = &f->hop[ix];
        h->nc = 0; h->sure = false; memset(h->c, 0, sizeof h->c);   // a repeated code: the last one wins (as a dict)
        const cJSON *cands = cJSON_GetObjectItemCaseSensitive(e, "candidates"), *c;
        int ci = 0, nc = 0;
        if (cJSON_IsArray(cands)) cJSON_ArrayForEach(c, cands) {
            if (++ci > RX_CANDS_IN) break;
            if (!cJSON_IsObject(c)) continue;
            if (nc < RX_CAND_MAX) {
                rx_place_t *p = &h->c[nc];
                rx_textk(p->name, sizeof p->name, c, "name");
                rx_key12(cJSON_GetObjectItemCaseSensitive(c, "pubkey"), p->key);
                p->placed = rx_spot(c, &p->lat, &p->lon);
            }
            nc++;
        }
        h->nc = (uint8_t)(nc > 255 ? 255 : nc);
        const char *conf = rg_str(e, "confidence", 32);
        h->sure = nc == 1 && conf && !strcmp(conf, "unique_prefix");
    }
    cJSON_Delete(root);
    return true;
}
// Observers' places from the Region snapshot: an observer in its list with a place, else a repeater there with
// the same key (an observer is a node; its key is the node's). Anything else is left unplaced.
static inline bool rx_where(const rg_snap_t *s, const char key[13], float *lat, float *lon) {
    if (!s || !key[0]) return false;
    for (int i = 0; i < s->obs_n && i < RG_OBS_MAX; i++)
        if (!strcmp(s->obs[i].key, key) && s->obs[i].pos_ok && rx_spot_ok(s->obs[i].lat, s->obs[i].lon)) { *lat = s->obs[i].lat; *lon = s->obs[i].lon; return true; }
    for (int i = 0; i < s->n && i < RG_NODES_MAX; i++) {
        const rg_node_t *n = &s->nodes[i];
        char k[13]; static const char hx[] = "0123456789ABCDEF";
        for (int j = 0; j < 6; j++) { k[2 * j] = hx[n->pub[j] >> 4]; k[2 * j + 1] = hx[n->pub[j] & 15]; }
        k[12] = 0;
        if (!strcmp(k, key) && n->pos_ok && rx_spot_ok(n->lat, n->lon)) { *lat = n->lat; *lon = n->lon; return true; }
    }
    return false;
}
static inline bool rx_is_obs(const rg_snap_t *s, const char key[13]) {
    if (!s || !key[0]) return false;
    for (int i = 0; i < s->obs_n && i < RG_OBS_MAX; i++) if (!strcmp(s->obs[i].key, key)) return true;
    return false;
}
static inline void rx_place_reports(rx_follow_t *f, const rg_snap_t *s) {
    for (int i = 0; i < f->nr && i < RX_REPORTS_MAX; i++) {
        rx_report_t *r = &f->r[i];
        r->placed = rx_where(s, r->key, &r->lat, &r->lon);
        if (!r->placed) r->lat = r->lon = 0;
    }
}

// ---------------- who hears a node ----------------
// /api/nodes/<key>/reach: busiest links first (we + they), the first RX_LINKS_MAX kept and 'more' counting the rest.
// false when the reply isn't a links list ("wasn't understood").
static inline bool rx_parse_links(const char *buf, size_t len, uint8_t days, rx_links_t *o) {
    memset(o, 0, sizeof *o);
    o->days = days;
    cJSON *root = rg_parse(buf, len);
    const cJSON *a = rx_arr(root, "links"), *e;
    if (!a) { cJSON_Delete(root); return false; }
    int k = 0; uint32_t more = 0;
    cJSON_ArrayForEach(e, a) {
        if (++k > RX_LINKS_IN) break;
        if (!cJSON_IsObject(e)) continue;
        rx_link_t l; memset(&l, 0, sizeof l);
        rx_textk(l.name, sizeof l.name, e, "name");
        rx_key12(cJSON_GetObjectItemCaseSensitive(e, "pubkey"), l.key);
        l.we = rx_count(e, "we_hear"); l.they = rx_count(e, "they_hear");
        l.placed = rx_spot(e, &l.lat, &l.lon);
        uint64_t t = (uint64_t)l.we + l.they;
        int pos = o->n;                                 // after any equal one: same order as a stable sort
        while (pos > 0 && (uint64_t)o->l[pos - 1].we + o->l[pos - 1].they < t) pos--;
        if (pos >= RX_LINKS_MAX) { more++; continue; }
        if (o->n >= RX_LINKS_MAX) { more++; o->n = RX_LINKS_MAX - 1; }   // the quietest one drops out
        memmove(&o->l[pos + 1], &o->l[pos], (size_t)(o->n - pos) * sizeof l);
        o->l[pos] = l; o->n++;
    }
    o->more = (uint16_t)(more > 65535 ? 65535 : more);
    const cJSON *d = rx_arr(root, "direct_observers");
    k = 0;
    if (d) cJSON_ArrayForEach(e, d) {
        if (++k > RX_DIRECT_IN || o->nd >= 8) break;
        if (!cJSON_IsObject(e)) continue;
        rx_direct_t *x = &o->d[o->nd++];
        rx_textk(x->name, sizeof x->name, e, "name");
        x->n = rx_count(e, "count");
        double v; if (rx_numk(e, "avg_snr", -40, 40, &v)) { x->has_snr = true; x->snr = (float)v; }
    }
    const cJSON *w = cJSON_GetObjectItemCaseSensitive(root, "window");
    o->partial = cJSON_IsObject(w) && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(w, "truncated"));
    const cJSON *rt = cJSON_GetObjectItemCaseSensitive(root, "reliable_tokens");
    o->known = cJSON_IsArray(rt) && cJSON_GetArraySize(rt) > 0;   // else its links can't be told from another node's
    cJSON_Delete(root);
    return true;
}
static inline void rx_mark_links(rx_links_t *o, const rg_snap_t *s) {
    for (int i = 0; i < o->n && i < RX_LINKS_MAX; i++) o->l[i].obs = rx_is_obs(s, o->l[i].key);
}

// ---------------- find a node ----------------
static inline char rx_lc(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static inline bool rx_same_name(const char *a, const char *b) {   // ASCII case-insensitive equality
    for (; *a && *b; a++, b++) if (rx_lc(*a) != rx_lc(*b)) return false;
    return !*a && !*b;
}
static inline bool rx_key_starts(const char *key, const char *q) {   // key is lower case
    size_t i = 0;
    for (; q[i]; i++) if (i >= RX_KEY_HEX || key[i] != rx_lc(q[i])) return false;
    return i > 0;
}
// /api/nodes/search?q=: nodes whose name is q (any case) or whose key starts with q come first, then the rest;
// at most max (<= RX_FIND_MAX), each key once. Returns the count, or -1 when the reply isn't JSON.
static inline int rx_parse_find(const char *buf, size_t len, const char *q, rx_node_t *out, int max) {
    cJSON *root = rg_parse(buf, len);
    if (!root) return -1;
    if (max > RX_FIND_MAX) max = RX_FIND_MAX;
    const cJSON *a = rx_arr(root, "nodes"), *e;
    int n = 0;
    for (int pass = 0; pass < 2 && a; pass++) {
        int k = 0;
        cJSON_ArrayForEach(e, a) {
            if (++k > RX_FIND_IN || n >= max) break;
            rx_node_t t;
            if (!rx_node(e, cJSON_GetObjectItemCaseSensitive(e, "public_key"), &t)) continue;
            bool same = rx_same_name(t.name, q) || rx_key_starts(t.key, q);
            if (same != (pass == 0)) continue;
            bool dup = false;
            for (int i = 0; i < n; i++) if (!strcmp(out[i].key, t.key)) { dup = true; break; }
            if (!dup) out[n++] = t;
        }
    }
    cJSON_Delete(root);
    return n;
}

// ---------------- a node's adverts ----------------
// /api/packets?node=<key>&type=4&limit=25: hashes of the adverts this node signed (decoded pubKey equals key),
// newest first as the server lists them. Returns the count, or -1 when the reply isn't JSON.
static inline int rx_parse_adverts(const char *buf, size_t len, const char *key64, uint8_t out[][8], int max) {
    char key[RX_KEY_HEX + 1];
    if (!rx_key64(key64, key)) return -1;
    cJSON *root = rg_parse(buf, len);
    if (!root) return -1;
    if (max > RX_ADV_MAX) max = RX_ADV_MAX;
    const cJSON *a = rx_arr(root, "packets"), *e;
    int k = 0, n = 0;
    if (a) cJSON_ArrayForEach(e, a) {
        if (++k > RX_ADV_IN || n >= max) break;
        if (!cJSON_IsObject(e)) continue;
        cJSON *own; const cJSON *d = rx_loads(cJSON_GetObjectItemCaseSensitive(e, "decoded_json"), &own);
        const cJSON *pk = cJSON_IsObject(d) ? cJSON_GetObjectItemCaseSensitive(d, "pubKey") : NULL;
        char dk[RX_KEY_HEX + 1];
        bool mine = cJSON_IsString(pk) && rx_key64(pk->valuestring, dk) && !strcmp(dk, key);
        cJSON_Delete(own);
        const cJSON *hv = cJSON_GetObjectItemCaseSensitive(e, "hash");
        if (mine && cJSON_IsString(hv) && rx_hash_parse(hv->valuestring, out[n])) n++;
    }
    cJSON_Delete(root);
    return n;
}

// ---------------- requests ----------------
// Search text as the page takes it: 2..31 bytes once cleaned (rg_text), written to out (32 bytes).
static inline bool rx_query_ok(const char *q, char out[32]) {
    if (!q || strnlen(q, 32) > 31) return false;
    rg_text(out, 32, q);
    return strlen(out) >= 2;
}
// Percent-encode everything but A-Z a-z 0-9 - . _ ~. false if it doesn't fit.
static inline bool rx_pct(const char *s, char *out, size_t n) {
    static const char hx[] = "0123456789ABCDEF";
    size_t k = 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
        if (k + (keep ? 1 : 3) + 1 > n) return false;
        if (keep) out[k++] = (char)c; else { out[k++] = '%'; out[k++] = hx[c >> 4]; out[k++] = hx[c & 15]; }
    }
    if (!n) return false;
    out[k] = 0;
    return true;
}
// Back-off after failures in a row: 10, 20, 40, 80 s, then 2 min.
static inline uint32_t rx_backoff_s(uint32_t fails) {
    if (!fails) return 0;
    uint32_t s = 10u << (fails > 5 ? 4 : fails - 1);
    return s > 120 ? 120 : s;
}
// After an ask ends (rc: 1 / 0 answered, -1 / -3 failed, -2 dropped for a newer ask or a closed page): when the next
// may start. A dropped ask has already sent requests, so it keeps the gap too (else a run of quick taps would ask
// the server back to back); it never shortens a back-off.
static inline void rx_after(int rc, uint32_t *fails, int64_t now_us, int64_t gap_us, int64_t *next_us) {
    if (rc == -1 || rc == -3) { if (*fails < 1000) (*fails)++; *next_us = now_us + (int64_t)rx_backoff_s(*fails) * 1000000; return; }
    if (rc != -2) *fails = 0;
    if (*next_us < now_us + gap_us) *next_us = now_us + gap_us;
}
