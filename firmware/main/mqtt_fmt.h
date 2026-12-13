// Pure formatting helpers for the MQTT observer (no ESP-IDF calls), so they can be tested on a PC.
// Formats match agessaman's MeshCore observer / meshcoretomqtt, which LetsMesh and CoreScope read.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <math.h>

namespace mqttfmt {

// bounded appender; o never passes n-1
struct Buf {
    char *b; size_t n, o; bool overflow;
    void add(const char *fmt, ...) {
        if (o >= n) { overflow = true; return; }
        va_list a; va_start(a, fmt); int k = vsnprintf(b + o, n - o, fmt, a); va_end(a);
        if (k < 0) { overflow = true; return; }
        if ((size_t)k >= n - o) { o = n - 1; overflow = true; } else o += (size_t)k;
    }
    void str(const char *s) {                 // JSON string, escaped (names come from users/the air)
        add("\"");
        for (; s && *s; s++) {
            unsigned char c = (unsigned char)*s;
            if (c == '"' || c == '\\') add("\\%c", c);
            else if (c < 0x20 || c == 0x7F) add("\\u%04x", c);
            else if (o + 1 < n) { b[o++] = (char)c; b[o] = 0; } else overflow = true;
        }
        add("\"");
    }
};

static inline void hex_upper(char *dst, const uint8_t *src, size_t len) {
    static const char H[] = "0123456789ABCDEF";
    for (size_t i = 0; i < len; i++) { dst[2 * i] = H[src[i] >> 4]; dst[2 * i + 1] = H[src[i] & 15]; }
    dst[2 * len] = 0;
}

// base64url without padding. Returns length, 0 if it doesn't fit.
static inline size_t b64url(const uint8_t *in, size_t len, char *out, size_t cap) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t need = (len * 4 + 2) / 3;
    if (need + 1 > cap) return 0;
    size_t o = 0, i = 0;
    for (; i + 2 < len; i += 3) {
        uint32_t v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
        out[o++] = T[v >> 18]; out[o++] = T[(v >> 12) & 63]; out[o++] = T[(v >> 6) & 63]; out[o++] = T[v & 63];
    }
    if (i + 1 == len) { uint32_t v = in[i] << 16; out[o++] = T[v >> 18]; out[o++] = T[(v >> 12) & 63]; }
    else if (i + 2 == len) { uint32_t v = (in[i] << 16) | (in[i + 1] << 8); out[o++] = T[v >> 18]; out[o++] = T[(v >> 12) & 63]; out[o++] = T[(v >> 6) & 63]; }
    out[o] = 0;
    return o;
}

// MeshCore auth token: base64url({"alg":"Ed25519","typ":"JWT"}) . base64url(payload) . HEX(signature)
// sign(msg,len,sig64) signs with the node's Ed25519 key.
typedef void (*sign_fn)(const uint8_t *msg, size_t len, uint8_t sig[64]);
static inline bool make_token(const char *pub_hex64, const char *aud, uint32_t iat, uint32_t lifetime,
                              const char *client, sign_fn sign, char *out, size_t cap) {
    static const char HDR[] = "eyJhbGciOiJFZDI1NTE5IiwidHlwIjoiSldUIn0";   // {"alg":"Ed25519","typ":"JWT"}
    char json[320];
    Buf j = {json, sizeof json, 0, false}; json[0] = 0;
    j.add("{\"publicKey\":"); j.str(pub_hex64);
    j.add(",\"aud\":"); j.str(aud);
    j.add(",\"iat\":%lu,\"exp\":%lu", (unsigned long)iat, (unsigned long)iat + lifetime);
    if (client && *client) { j.add(",\"client\":"); j.str(client); }
    j.add("}");
    if (j.overflow) return false;
    size_t h = sizeof HDR - 1;
    if (cap < h + 2) return false;
    memcpy(out, HDR, h); out[h] = '.';
    size_t p = b64url((const uint8_t *)json, j.o, out + h + 1, cap - h - 1);
    if (!p) return false;
    size_t signed_len = h + 1 + p;
    if (signed_len + 1 + 128 + 1 > cap) return false;
    uint8_t sig[64]; sign((const uint8_t *)out, signed_len, sig);
    out[signed_len] = '.';
    hex_upper(out + signed_len + 1, sig, 64);
    return true;
}

// Accept only TLS URLs with a sane host: mqtts://host[:port] or wss://host[:port][/path].
// Copies the host (for a JWT audience) into host_out.
static inline bool url_ok(const char *u, char *host_out, size_t hn) {
    if (!u) return false;
    size_t L = strlen(u); if (L < 10 || L > 127) return false;
    const char *p;
    if (!strncmp(u, "mqtts://", 8)) p = u + 8; else if (!strncmp(u, "wss://", 6)) p = u + 6; else return false;
    size_t h = 0;
    while (p[h] && p[h] != ':' && p[h] != '/') {
        char c = p[h];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) return false;
        h++;
    }
    if (h < 3 || h >= hn || p[0] == '.' || p[0] == '-') return false;
    memcpy(host_out, p, h); host_out[h] = 0;
    const char *r = p + h;
    if (*r == ':') { r++; int port = 0, d = 0; while (*r >= '0' && *r <= '9' && d < 6) { port = port * 10 + (*r - '0'); r++; d++; } if (!d || port < 1 || port > 65535) return false; }
    if (*r == '/') { for (; *r; r++) { char c = *r; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("/_-.~", c))) return false; } }
    return *r == 0;
}

static inline bool iata_ok(const char *s) {
    size_t L = s ? strlen(s) : 0; if (L < 3 || L > 4) return false;
    for (size_t i = 0; i < L; i++) if (s[i] < 'A' || s[i] > 'Z') return false;
    return true;
}

static inline void iso_utc(char *out, size_t n, time_t t, long usec) {
    struct tm tmv; gmtime_r(&t, &tmv);
    size_t k = strftime(out, n, "%Y-%m-%dT%H:%M:%S", &tmv);
    if (k) snprintf(out + k, n - k, ".%06ld+00:00", usec < 0 ? 0 : usec > 999999 ? 999999 : usec);
}

// One PACKET message. origin = node name, origin_id = 64-char public key hex.
static inline size_t packet_json(char *out, size_t cap, const char *origin, const char *origin_id, time_t now, long usec,
                                 const uint8_t *raw, int raw_len, int ptype, bool direct, int payload_len, bool tx,
                                 float snr, float rssi, float score, const uint8_t hash8[8],
                                 const uint8_t *path, int hops, int hsize) {
    char ts[40], tm_s[16], dt[16], hh[17];
    char rawhex[2 * 256 + 1];
    if (raw_len < 0 || raw_len > 256) return 0;
    iso_utc(ts, sizeof ts, now, usec);
    struct tm g; gmtime_r(&now, &g);
    strftime(tm_s, sizeof tm_s, "%H:%M:%S", &g); strftime(dt, sizeof dt, "%d/%m/%Y", &g);
    hex_upper(rawhex, raw, raw_len); hex_upper(hh, hash8, 8);
    Buf j = {out, cap, 0, false}; out[0] = 0;
    j.add("{\"timestamp\":\"%s\",\"hash\":\"%s\",\"origin\":", ts, hh); j.str(origin);
    j.add(",\"type\":\"PACKET\",\"direction\":\"%s\",\"time\":\"%s\",\"date\":\"%s\"", tx ? "tx" : "rx", tm_s, dt);
    j.add(",\"len\":\"%d\",\"packet_type\":\"%d\",\"route\":\"%s\",\"payload_len\":\"%d\"", raw_len, ptype, direct ? "D" : "F", payload_len);
    j.add(",\"raw\":\"%s\",\"origin_id\":\"%s\"", rawhex, origin_id);
    if (!tx) {
        if (isfinite(snr)) j.add(",\"SNR\":\"%.1f\"", snr);
        if (isfinite(rssi)) j.add(",\"RSSI\":\"%d\"", (int)lroundf(rssi));
        if (isfinite(score)) j.add(",\"score\":\"%d\"", (int)(score * 1000));
    }
    if (direct && path && hops > 0 && hsize >= 1 && hsize <= 3 && hops * hsize <= 64) {
        j.add(",\"path\":[");
        for (int i = 0; i < hops; i++) {
            char hop[7]; for (int b = 0; b < hsize; b++) snprintf(hop + 2 * b, 3, "%02x", path[i * hsize + b]);
            j.add("%s\"%s\"", i ? "," : "", hop);
        }
        j.add("]");
    }
    j.add("}");
    return j.overflow ? 0 : j.o;
}

static inline size_t status_json(char *out, size_t cap, const char *status, const char *origin, const char *origin_id,
                                 time_t now, const char *model, const char *fw, const char *radio, const char *client,
                                 long uptime, long sent, long recv, int noise) {
    char ts[40]; iso_utc(ts, sizeof ts, now, 0);
    Buf j = {out, cap, 0, false}; out[0] = 0;
    j.add("{\"status\":\"%s\",\"timestamp\":\"%s\",\"origin\":", status, ts); j.str(origin);
    j.add(",\"origin_id\":\"%s\",\"model\":", origin_id); j.str(model);
    j.add(",\"firmware_version\":"); j.str(fw);
    j.add(",\"radio\":\"%s\",\"client_version\":", radio); j.str(client);
    if (uptime >= 0) j.add(",\"stats\":{\"uptime_secs\":%ld,\"packets_sent\":%ld,\"packets_received\":%ld,\"noise_floor\":%d}", uptime, sent, recv, noise);
    j.add("}");
    return j.overflow ? 0 : j.o;
}

}  // namespace mqttfmt
