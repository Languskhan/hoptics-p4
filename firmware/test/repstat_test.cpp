// Host tests (ASan/UBSan) for the repeater-stats reply parser and helpers (main/repstat_parse.h).
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../main/repstat_parse.h"
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

// The repeater's struct, laid out exactly as MeshCore's simple_repeater (MyMesh.h) declares it.
struct RepeaterStats {
    uint16_t batt_milli_volts, curr_tx_queue_len; int16_t noise_floor, last_rssi;
    uint32_t n_packets_recv, n_packets_sent, total_air_time_secs, total_up_time_secs;
    uint32_t n_sent_flood, n_sent_direct, n_recv_flood, n_recv_direct;
    uint16_t err_events; int16_t last_snr; uint16_t n_direct_dups, n_flood_dups;
    uint32_t total_rx_air_time_secs, n_recv_errors;
};
static_assert(sizeof(RepeaterStats) == RS_STATS_FULL, "layout");

// A reply as onContactResponse sees it: tag + stats, zero-padded to the 16-byte cipher block.
static int make_reply(uint8_t *buf, size_t cap, const RepeaterStats &s, int stats_len) {
    memset(buf, 0, cap);
    uint32_t tag = 0x11223344; memcpy(buf, &tag, 4);
    memcpy(buf + 4, &s, stats_len);
    int n = 4 + stats_len;
    return (n + 15) / 16 * 16;
}

int main() {
    RepeaterStats r = {};
    r.batt_milli_volts = 4012; r.curr_tx_queue_len = 3; r.noise_floor = -112; r.last_rssi = -97;
    r.n_packets_recv = 123456; r.n_packets_sent = 6543; r.total_air_time_secs = 3600; r.total_up_time_secs = 86400 * 3;
    r.n_sent_flood = 6000; r.n_sent_direct = 543; r.n_recv_flood = 120000; r.n_recv_direct = 3456;
    r.err_events = 2; r.last_snr = -29; r.n_direct_dups = 12; r.n_flood_dups = 40000;
    r.total_rx_air_time_secs = 20000; r.n_recv_errors = 77;
    uint8_t buf[256]; rs_stats_t s;

    // good reply (full struct, padded to 64)
    int n = make_reply(buf, sizeof buf, r, RS_STATS_FULL);
    CHECK(n == 64, "padded len %d", n);
    CHECK(rs_parse_status(buf, n, RS_TYPE_REPEATER, &s) == RS_P_OK, "good reply");
    CHECK(s.batt_mv == 4012 && s.queue == 3 && s.noise == -112 && s.rssi == -97, "head fields");
    CHECK(s.recv == 123456 && s.sent == 6543 && s.air_tx_s == 3600 && s.up_s == 259200, "counters");
    CHECK(s.sent_flood == 6000 && s.sent_direct == 543 && s.recv_flood == 120000 && s.recv_direct == 3456, "flood/direct");
    CHECK(s.err_flags == 2 && s.snr4 == -29 && s.dup_direct == 12 && s.dup_flood == 40000, "dups");
    CHECK(s.has_rx && s.air_rx_s == 20000 && s.recv_errors == 77, "rx tail");
    CHECK(s.noise_ok && s.rssi_ok && s.snr_ok, "ranges");
    // unpadded exact length also fine
    CHECK(rs_parse_status(buf, 4 + RS_STATS_FULL, RS_TYPE_REPEATER, &s) == RS_P_OK && s.has_rx, "exact len");
    // older repeater: 48-byte struct without the rx tail (unpadded length as on a path return without slack)
    CHECK(rs_parse_status(buf, 4 + RS_STATS_MIN, RS_TYPE_REPEATER, &s) == RS_P_OK && !s.has_rx && s.recv_errors == 0, "old struct");
    // older repeater's 52 bytes zero-padded to 64 (a plain datagram): the empty tail is not shown as "0 s receiving"
    { RepeaterStats o = r; o.total_rx_air_time_secs = 0; o.n_recv_errors = 0;
      int m = make_reply(buf, sizeof buf, o, RS_STATS_MIN);
      CHECK(m == 64 && rs_parse_status(buf, m, RS_TYPE_REPEATER, &s) == RS_P_OK && !s.has_rx && s.air_rx_s == 0, "old struct padded");
      o.n_packets_recv = 10;                                       // a repeater that has heard almost nothing: trust the zeros
      m = make_reply(buf, sizeof buf, o, RS_STATS_FULL);
      CHECK(rs_parse_status(buf, m, RS_TYPE_REPEATER, &s) == RS_P_OK && s.has_rx, "new struct, quiet repeater");
      n = make_reply(buf, sizeof buf, r, RS_STATS_FULL); }
    // the status reply must echo our tag (a late reply to an earlier request must not count)
    CHECK(rs_tag_ok(buf, n, 0x11223344u) && !rs_tag_ok(buf, n, 0x11223345u) && !rs_tag_ok(buf, 3, 0x11223344u) && !rs_tag_ok(NULL, 8, 0), "tag");
    // short replies
    CHECK(rs_parse_status(buf, 4 + RS_STATS_MIN - 1, RS_TYPE_REPEATER, &s) == RS_P_SHORT, "short by one");
    CHECK(rs_parse_status(buf, 16, RS_TYPE_REPEATER, &s) == RS_P_SHORT, "login-sized reply");
    CHECK(rs_parse_status(buf, 0, RS_TYPE_REPEATER, &s) == RS_P_SHORT, "empty");
    CHECK(rs_parse_status(buf, -5, RS_TYPE_REPEATER, &s) == RS_P_SHORT, "negative");
    // oversize
    CHECK(rs_parse_status(buf, RS_RESP_MAX, RS_TYPE_REPEATER, &s) == RS_P_OK, "at max");
    CHECK(rs_parse_status(buf, RS_RESP_MAX + 1, RS_TYPE_REPEATER, &s) == RS_P_LONG, "oversize");
    CHECK(rs_parse_status(buf, 255, RS_TYPE_REPEATER, &s) == RS_P_LONG, "max uint8 len");
    // wrong contact type (chat node, room server: different struct) and null pointers
    CHECK(rs_parse_status(buf, n, 1, &s) == RS_P_TYPE, "chat type");
    CHECK(rs_parse_status(buf, n, 3, &s) == RS_P_TYPE, "room type");
    CHECK(rs_parse_status(NULL, n, RS_TYPE_REPEATER, &s) == RS_P_NULL, "null data");
    CHECK(rs_parse_status(buf, n, RS_TYPE_REPEATER, NULL) == RS_P_NULL, "null out");
    // implausible radio values are flagged, not trusted
    r.noise_floor = 0; r.last_rssi = 5; r.last_snr = 32767;
    n = make_reply(buf, sizeof buf, r, RS_STATS_FULL);
    CHECK(rs_parse_status(buf, n, RS_TYPE_REPEATER, &s) == RS_P_OK && !s.noise_ok && !s.rssi_ok && !s.snr_ok, "implausible");
    // a parse over a buffer exactly as long as the claimed length (ASan catches any read past it)
    { uint8_t *exact = new uint8_t[4 + RS_STATS_MIN]; memcpy(exact, buf, 4 + RS_STATS_MIN);
      CHECK(rs_parse_status(exact, 4 + RS_STATS_MIN, RS_TYPE_REPEATER, &s) == RS_P_OK, "exact buffer"); delete[] exact; }

    // login replies
    uint8_t lg[16] = {1, 2, 3, 4, 0 /*OK*/, 0, 0 /*admin*/, 1 /*perms: read-only*/, 9, 9, 9, 9, 2 /*fw*/};
    uint8_t perms = 99, fw = 99;
    CHECK(rs_parse_login(lg, 16, &perms, &fw) == RS_L_OK && perms == 1 && fw == 2, "login ok %u %u", perms, fw);
    lg[6] = 1;
    CHECK(rs_parse_login(lg, 16, &perms, &fw) == RS_L_OK && RS_ROLE(perms) == 3, "admin flag");
    lg[6] = 0; lg[4] = 1;
    CHECK(rs_parse_login(lg, 16, &perms, &fw) == RS_L_DENIED, "refused");
    uint8_t legacy[8] = {1, 2, 3, 4, 'O', 'K', 0, 0};
    CHECK(rs_parse_login(legacy, 8, &perms, &fw) == RS_L_OK && perms == 0 && fw == 0, "legacy OK");
    CHECK(rs_parse_login(lg, 4, &perms, &fw) == RS_L_SHORT, "short login");
    lg[4] = 0;
    CHECK(rs_parse_login(lg, 5, &perms, &fw) == RS_L_OK && perms == 0 && fw == 0, "minimal login");

    // a late status reply (52+ bytes) arriving while a login is pending is not a login answer, whatever byte 4 is
    { uint8_t st[64] = {1, 2, 3, 4, 0}; CHECK(rs_parse_login(st, 64, &perms, &fw) == RS_L_LONG, "status during login");
      st[4] = 0xA0; CHECK(rs_parse_login(st, 52, &perms, &fw) == RS_L_LONG, "status during login 2");
      CHECK(rs_parse_login(lg, RS_LOGIN_MAX, &perms, &fw) != RS_L_LONG, "path-return login fits"); }
    // a login answer soon after an unanswered login to the same repeater may be that login's: don't remember the password
    CHECK(!rs_login_unsure(500000, 0), "no unanswered login");
    CHECK(rs_login_unsure(1000000 + RS_GAP_ONE_MS, 1000000) && rs_login_unsure(1000000 + RS_LATE_MS - 1, 1000000), "retry window");
    CHECK(!rs_login_unsure(1000000 + RS_LATE_MS, 1000000), "window over");
    CHECK(rs_login_unsure(30000, 0xFFFF0000u), "window across clock wrap");
    CHECK(RS_LATE_MS > RS_GAP_ONE_MS + 60000u, "window covers the earliest retry plus the longest wait");
    // remembered only for guest / read-only rights
    CHECK(rs_pw_storable(0) && rs_pw_storable(1) && !rs_pw_storable(2) && !rs_pw_storable(3) && rs_pw_storable(0x80) && !rs_pw_storable(0x83), "storable");
    // passwords
    CHECK(rs_pw_ok("") && rs_pw_ok("hello") && rs_pw_ok("123456789012345"), "pw ok");
    CHECK(!rs_pw_ok("1234567890123456"), "pw 16 chars");
    CHECK(!rs_pw_ok("\x01" "abc") && !rs_pw_ok("ab\x7F") && !rs_pw_ok("caf\xC3\xA9") && !rs_pw_ok(NULL), "pw chars");

    // timeouts: clamped, longer for floods and for longer routes
    uint32_t d0 = rs_timeout_ms(0, 70, 70, 9, 62.5, 5), d3 = rs_timeout_ms(3, 76, 76, 9, 62.5, 5), fl = rs_timeout_ms(-1, 86, 86, 9, 62.5, 5);
    CHECK(d0 >= 6000 && d3 > d0 && fl > d0 && fl <= 60000 && d3 <= 60000, "timeouts %u %u %u", d0, d3, fl);
    CHECK(rs_timeout_ms(63, 255, 255, 12, 7.8, 8) == 60000, "clamped high");

    // rate limits
    uint32_t hour[RS_HOUR_MAX] = {0};
    CHECK(rs_wait_ms(100000, 0, 0, hour, RS_HOUR_MAX) == 0, "never sent");
    CHECK(rs_wait_ms(100000, 90000, 0, hour, RS_HOUR_MAX) == 20000, "global gap");
    CHECK(rs_wait_ms(100000, 60000, 60000, hour, RS_HOUR_MAX) == 20000, "per-repeater gap");
    CHECK(rs_wait_ms(100000, 60000, 50000, hour, RS_HOUR_MAX) == 10000, "per-repeater gap 2");
    CHECK(rs_wait_ms(100000, 60000, 30000, hour, RS_HOUR_MAX) == 0, "both passed");
    for (int i = 0; i < RS_HOUR_MAX; i++) hour[i] = 1000000 + (uint32_t)i * 60000;
    uint32_t now = 1000000 + 20 * 60000;
    CHECK(rs_wait_ms(now, 0, 0, hour, RS_HOUR_MAX) == 3600000 - 20 * 60000, "hour cap");
    CHECK(rs_wait_ms(1000000 + 3600000, 0, 0, hour, RS_HOUR_MAX) == 0, "hour cap expired");
    CHECK(rs_wait_ms(5000, 0xFFFFF000u, 0, hour, 0) == RS_GAP_ALL_MS - (5000 + 0x1000), "clock wrap");

    // battery, deltas, ratios
    CHECK(rs_batt_pct(0) == -1 && rs_batt_pct(12000) == -1 && rs_batt_pct(4200) == 100 && rs_batt_pct(3300) == 0, "batt ends");
    CHECK(rs_batt_pct(3850) == 50 && rs_batt_pct(4300) == 100 && rs_batt_pct(3000) == 0, "batt mid");
    uint32_t d = 0;
    CHECK(rs_delta(150, 100, false, &d) && d == 50, "delta");
    CHECK(!rs_delta(50, 100, false, &d) && !rs_delta(150, 100, true, &d), "delta reset");
    CHECK(rs_permille(36, 3600) == 10 && rs_permille(5, 0) == 0 && rs_permille(10, 5) == 1000, "permille");
    CHECK(rs_permille(0xFFFFFFFFu, 0xFFFFFFFFu) == 1000, "permille big");

    printf(fails ? "repstat: %d FAILED\n" : "repstat: all passed\n", fails);
    return fails ? 1 : 0;
}
