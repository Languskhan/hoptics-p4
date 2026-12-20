// Repeater stats: pure helpers (no LVGL, no MeshCore, no FreeRTOS) so the host tests can check them.
// The reply bytes come from the air: they are authenticated by the repeater's shared-secret MAC, but a buggy or hostile
// repeater can still send anything, so every length and value is checked before use.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "reach_calc.h"

// MeshCore simple_repeater RepeaterStats (examples/simple_repeater/MyMesh.h), little-endian, no padding:
//   0 batt_milli_volts u16   2 curr_tx_queue_len u16   4 noise_floor i16   6 last_rssi i16
//   8 n_packets_recv u32    12 n_packets_sent u32     16 total_air_time_secs u32   20 total_up_time_secs u32
//  24 n_sent_flood u32      28 n_sent_direct u32      32 n_recv_flood u32          36 n_recv_direct u32
//  40 err_events u16        42 last_snr i16 (x4)      44 n_direct_dups u16         46 n_flood_dups u16
//  48 total_rx_air_time_secs u32                      52 n_recv_errors u32         = 56 bytes
// Older repeaters stop after n_flood_dups (48 bytes). The reply is [4-byte tag][stats], and arrives padded with zeros
// to the 16-byte cipher block (more when it rides on a path return), so the length can only say "at least".
#define RS_STATS_MIN   48
#define RS_STATS_FULL  56
#define RS_RESP_MIN    (4 + RS_STATS_MIN)
#define RS_RESP_MAX    (4 + RS_STATS_FULL + 64)   // block padding + path-return slack + room for a few new fields
#define RS_PW_MAX      15                         // MeshCore sendLogin() sends at most 15 password bytes
#define RS_TYPE_REPEATER 2                        // ADV_TYPE_REPEATER

typedef struct {
    uint16_t batt_mv, queue;
    int16_t noise, rssi, snr4;
    uint32_t recv, sent, air_tx_s, up_s;
    uint32_t sent_flood, sent_direct, recv_flood, recv_direct;
    uint16_t err_flags, dup_direct, dup_flood;
    uint32_t air_rx_s, recv_errors;
    bool has_rx;                                  // air_rx_s / recv_errors were in the reply (newer repeaters)
    bool noise_ok, rssi_ok, snr_ok;               // values inside the range a real radio can report
} rs_stats_t;

enum { RS_P_OK = 0, RS_P_NULL, RS_P_SHORT, RS_P_LONG, RS_P_TYPE };

static inline uint16_t rs_u16(const uint8_t *p) { return (uint16_t)(p[0] | (uint16_t)p[1] << 8); }
static inline uint32_t rs_u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// Status reply (data = what onContactResponse gets: tag + stats). type = the contact's advert type: only repeaters
// are parsed (room servers send a different struct whose tail means something else).
static inline int rs_parse_status(const uint8_t *d, int len, uint8_t type, rs_stats_t *o) {
    if (!d || !o) return RS_P_NULL;
    if (type != RS_TYPE_REPEATER) return RS_P_TYPE;
    if (len < RS_RESP_MIN) return RS_P_SHORT;
    if (len > RS_RESP_MAX) return RS_P_LONG;
    const uint8_t *s = d + 4;
    memset(o, 0, sizeof *o);
    o->batt_mv = rs_u16(s + 0); o->queue = rs_u16(s + 2);
    o->noise = (int16_t)rs_u16(s + 4); o->rssi = (int16_t)rs_u16(s + 6);
    o->recv = rs_u32(s + 8); o->sent = rs_u32(s + 12); o->air_tx_s = rs_u32(s + 16); o->up_s = rs_u32(s + 20);
    o->sent_flood = rs_u32(s + 24); o->sent_direct = rs_u32(s + 28); o->recv_flood = rs_u32(s + 32); o->recv_direct = rs_u32(s + 36);
    o->err_flags = rs_u16(s + 40); o->snr4 = (int16_t)rs_u16(s + 42);
    o->dup_direct = rs_u16(s + 44); o->dup_flood = rs_u16(s + 46);
    if (len >= 4 + RS_STATS_FULL) { o->air_rx_s = rs_u32(s + 48); o->recv_errors = rs_u32(s + 52); }
    // An older repeater's 52-byte reply is zero-padded to 64, so the length alone can't tell. A repeater that has
    // received dozens of packets has spent at least a second receiving: all-zero tail fields there mean "not sent".
    o->has_rx = len >= 4 + RS_STATS_FULL && !(o->air_rx_s == 0 && o->recv_errors == 0 && o->recv >= 50);
    if (!o->has_rx) { o->air_rx_s = 0; o->recv_errors = 0; }
    o->noise_ok = o->noise <= -30 && o->noise >= -160;
    o->rssi_ok = o->rssi < 0 && o->rssi >= -160;                  // 0 = nothing heard yet
    o->snr_ok = o->snr4 >= -30 * 4 && o->snr4 <= 30 * 4;
    return RS_P_OK;
}

// The status reply echoes our request's 4-byte tag (MeshCore reflects the request timestamp): anything else from the
// same repeater (a late answer to an earlier request) is not ours.
static inline bool rs_tag_ok(const uint8_t *d, int len, uint32_t tag) { return d && len >= 4 && rs_u32(d) == tag; }

// Login reply: [server time 4][RESP_SERVER_LOGIN_OK=0][legacy keep-alive][is_admin][permissions][random 4][fw level]
// = 13 bytes, padded to the 16-byte block (at most 28 on a path return). Very old repeaters answer "OK". The login
// answer carries no tag, so length is what tells it from a late status reply (52+ bytes) of an earlier exchange:
// longer than RS_LOGIN_MAX is "not a login answer". Anything else is a refusal. perms/fw are 0 when too short.
#define RS_LOGIN_MAX 32
enum { RS_L_OK = 0, RS_L_DENIED, RS_L_SHORT, RS_L_LONG };
static inline int rs_parse_login(const uint8_t *d, int len, uint8_t *perms, uint8_t *fw) {
    if (perms) *perms = 0;
    if (fw) *fw = 0;
    if (!d || len < 5) return RS_L_SHORT;
    if (len > RS_LOGIN_MAX) return RS_L_LONG;
    if (len >= 6 && d[4] == 'O' && d[5] == 'K') return RS_L_OK;
    if (d[4] != 0) return RS_L_DENIED;
    if (perms && len >= 8) *perms = d[7];
    if (perms && len >= 7 && d[6]) *perms |= 3;                    // is_admin: treat as the admin role
    if (fw && len >= 13) *fw = d[12];
    return RS_L_OK;
}
// A login answer carries no tag, so a late answer to an earlier, timed-out login to the same repeater would be taken
// for the current one (and its rights credited to the new password). The per-repeater limit puts a retry at least
// 60 s after the unanswered login; an answer later than RS_LATE_MS after it is not credible. Inside that window a
// login answer still counts for the stats, but the password is not remembered. t_noans = ms clock when the unanswered
// login went out (0 = none).
#define RS_LATE_MS 180000u
static inline bool rs_login_unsure(uint32_t now, uint32_t t_noans) { return t_noans && now - t_noans < RS_LATE_MS; }
#define RS_ROLE(perms) ((perms) & 3)                               // 0 guest, 1 read-only, 2 read-write, 3 admin
// A password is only ever remembered if it gave guest or read-only rights (never read-write or admin).
static inline bool rs_pw_storable(uint8_t perms) { return RS_ROLE(perms) <= 1; }

// Password check before it goes on the air: printable ASCII, at most 15 bytes. A first byte below ' ' would make a
// repeater read the login as a different anonymous request type, so control characters are refused outright.
static inline bool rs_pw_ok(const char *pw) {
    if (!pw) return false;
    size_t n = 0;
    for (; pw[n]; n++) { if (n >= RS_PW_MAX) return false; unsigned char c = (unsigned char)pw[n]; if (c < 0x20 || c > 0x7E) return false; }
    return true;
}

// How long to wait for an answer. hops < 0 = flood (route unknown). Bytes are whole radio packets. Uses the LoRa
// time-on-air formula (reach_calc.h) at the mesh's settings: a direct exchange is airtime both ways per hop plus each
// repeater's retransmit jitter; a flood is MeshCore's own 16x factor. 300 ms is the repeater's reply delay.
static inline uint32_t rs_timeout_ms(int hops, int req_bytes, int resp_bytes, int sf, double bw_khz, int cr) {
    int pre = sf >= 9 ? 16 : 32;
    double a = hx_lora_toa_ms(req_bytes, sf, bw_khz, cr, pre) + hx_lora_toa_ms(resp_bytes, sf, bw_khz, cr, pre);
    double t = hops < 0 ? 1500.0 + 16.0 * a : 1500.0 + (double)(hops + 1) * (3.0 * a + 500.0);
    t += 300.0;
    if (t < 15000.0) t = 15000.0;   // floor: some repeaters (openHop on a Pi) answer after a queue and a 0.5 s delay
    if (t > 60000.0) t = 60000.0;
    return (uint32_t)t;
}

// Rate limits: one login/status exchange per 30 s overall, per repeater per 60 s, and at most 20 per rolling hour.
#define RS_GAP_ALL_MS  30000u
#define RS_GAP_ONE_MS  60000u
#define RS_HOUR_MAX    20
// ms still to wait (0 = may send now). last_* = ms clock of the last exchange started, 0 = never. hour[] holds the
// start times of the last RS_HOUR_MAX exchanges (0 = unused).
static inline uint32_t rs_wait_ms(uint32_t now, uint32_t last_any, uint32_t last_this, const uint32_t *hour, int nh) {
    uint32_t w = 0;
    if (last_any && now - last_any < RS_GAP_ALL_MS) w = RS_GAP_ALL_MS - (now - last_any);
    if (last_this && now - last_this < RS_GAP_ONE_MS && RS_GAP_ONE_MS - (now - last_this) > w) w = RS_GAP_ONE_MS - (now - last_this);
    if (hour && nh >= RS_HOUR_MAX) {
        uint32_t oldest = 0; int used = 0;
        for (int i = 0; i < nh; i++) if (hour[i]) { used++; if (!oldest || now - hour[i] > now - oldest) oldest = hour[i]; }
        if (used >= RS_HOUR_MAX && now - oldest < 3600000u && 3600000u - (now - oldest) > w) w = 3600000u - (now - oldest);
    }
    return w;
}

// Rough single-cell Li-ion charge from the voltage at rest (-1 = can't tell: 0 V reported, or not one Li-ion cell).
static inline int rs_batt_pct(uint16_t mv) {
    if (mv < 2500 || mv > 4500) return -1;
    static const uint16_t V[] = {3300, 3500, 3600, 3700, 3750, 3800, 3850, 3900, 4000, 4100, 4200};
    static const uint8_t P[] = {0, 5, 10, 20, 30, 40, 50, 60, 75, 90, 100};
    if (mv <= V[0]) return 0;
    for (int i = 1; i < (int)(sizeof V / sizeof V[0]); i++)
        if (mv <= V[i]) return P[i - 1] + (int)((P[i] - P[i - 1]) * (mv - V[i - 1]) / (V[i] - V[i - 1]));
    return 100;
}

// Counter change since the previous reading; false if the repeater restarted in between (counters went back).
static inline bool rs_delta(uint32_t cur, uint32_t prev, bool restarted, uint32_t *d) {
    if (restarted || cur < prev) return false;
    *d = cur - prev;
    return true;
}
static inline bool rs_restarted(const rs_stats_t *cur, const rs_stats_t *prev) { return cur->up_s < prev->up_s; }
// Share of time transmitting, in tenths of a percent (0..1000).
static inline uint32_t rs_permille(uint32_t part_s, uint32_t whole_s) {
    if (!whole_s) return 0;
    uint64_t p = (uint64_t)part_s * 1000u / whole_s;
    return p > 1000 ? 1000 : (uint32_t)p;
}
