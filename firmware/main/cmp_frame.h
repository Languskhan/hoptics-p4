// MeshCore companion serial framing (same as MeshCore's ArduinoSerialInterface): app -> device '<' len16le payload,
// device -> app '>' len16le payload. Pure: host-tested in test/companion_test.cpp.
// Unlike the reference, a frame longer than CMP_FRAME_MAX is dropped whole (not truncated and acted on).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define CMP_FRAME_MAX 176
typedef struct {
    uint8_t st;            // 0 idle, 1 got '<', 2 got len lsb, 3 payload
    uint16_t want, got;
    uint8_t buf[CMP_FRAME_MAX];
} cmp_rx_t;
// Feed one byte. Returns the frame length (>0) when a whole frame is in r->buf, else 0.
static inline int cmp_rx_byte(cmp_rx_t *r, uint8_t c) {
    switch (r->st) {
    case 0: if (c == '<') r->st = 1; return 0;
    case 1: r->want = c; r->st = 2; return 0;
    case 2:
        r->want |= (uint16_t)(c << 8); r->got = 0;
        r->st = r->want ? 3 : 0;
        return 0;
    default:
        if (r->got < CMP_FRAME_MAX) r->buf[r->got] = c;
        r->got++;
        if (r->got >= r->want) {
            r->st = 0;
            return r->want <= CMP_FRAME_MAX ? (int)r->want : 0;   // oversize: dropped
        }
        return 0;
    }
}
// '>' + len + payload into out (n >= len + 3). Returns bytes written, 0 if it doesn't fit.
static inline size_t cmp_tx_frame(const uint8_t *p, size_t len, uint8_t *out, size_t n) {
    if (len == 0 || len > CMP_FRAME_MAX || n < len + 3) return 0;
    out[0] = '>'; out[1] = (uint8_t)(len & 0xFF); out[2] = (uint8_t)(len >> 8);
    memcpy(out + 3, p, len);
    return len + 3;
}
