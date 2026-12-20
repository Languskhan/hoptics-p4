// Stand-ins for repstat.cpp (UI simulator only). Fake readings:
//   Folsom Lake RPT  two readings (deltas), Auburn Ridge RPT one reading, Placerville RPT a login in flight.
// "set rs N" puts the job (Placerville) into repstat.h state N (2 waiting for login, 4 done, 5 no answer, ...).
// A "Get stats" tap runs a fake exchange: login 0.4 s, status 1.5 s, reading at 3 s.
#include <string.h>
#include "sim.h"
#include "repstat.h"

static uint32_t now32(void) { return (uint32_t)g_sim_ms; }
static rs_job_t J; static int J_knob = -1; static uint64_t J_t0; static bool J_live;
static const uint8_t *pub_of(const char *n) { int i = sim_contact_find(n); return i >= 0 ? sim_contact(i)->pub : NULL; }
static rs_stats_t mk(uint32_t up_s, uint32_t recv, uint32_t sent, uint32_t air_tx, uint32_t air_rx, int16_t noise, int16_t rssi, int16_t snr4, uint16_t mv) {
    rs_stats_t s; memset(&s, 0, sizeof s);
    s.batt_mv = mv; s.queue = 1; s.noise = noise; s.rssi = rssi; s.snr4 = snr4;
    s.recv = recv; s.sent = sent; s.air_tx_s = air_tx; s.up_s = up_s; s.recv_flood = recv * 4 / 5; s.recv_direct = recv - s.recv_flood;
    s.sent_flood = sent * 3 / 4; s.sent_direct = sent - s.sent_flood; s.dup_flood = (uint16_t)(recv / 3); s.dup_direct = (uint16_t)(recv / 40);
    s.has_rx = true; s.air_rx_s = air_rx; s.recv_errors = recv / 25;
    s.noise_ok = true; s.rssi_ok = true; s.snr_ok = true;
    return s;
}
struct fake_rs { const char *name; rs_entry_t e; };
static fake_rs R[3];
static void init(void) {
    static bool done; if (done) return; done = true;
    R[0].name = "Folsom Lake RPT"; R[0].e.have = R[0].e.have_prev = true;
    R[0].e.cur = mk(5 * 86400 + 7 * 3600, 48210, 30115, 9400, 61000, -112, -84, 26, 4080);
    R[0].e.prev = mk(5 * 86400 + 7 * 3600 - 900, 47890, 29960, 9350, 60500, -113, -88, 22, 4090);
    R[1].name = "Auburn Ridge RPT"; R[1].e.have = true;
    R[1].e.cur = mk(41 * 3600, 9120, 5210, 2900, 15000, -96, -101, -18, 3710);
    R[2].name = "Placerville RPT";
    uint32_t n = now32();
    R[0].e.t_ms = n > 240000 ? n - 240000 : 1; R[0].e.prev_t_ms = n > 1140000 ? n - 1140000 : 1;
    R[1].e.t_ms = n > 3600000 ? n - 3600000 : 1;
}
static void job_tick(void) {
    init();
    if (J_live) {                                                  // a fake exchange started by a tap
        uint64_t el = g_sim_ms - J_t0; uint8_t st = el < 400 ? RS_SENDING : el < 1500 ? RS_LOGIN : el < 3000 ? RS_STATUS : RS_DONE;
        if (st != J.state) {
            J.state = st; J.seq++; J.t_start_ms = now32(); J.timeout_ms = st == RS_STATUS ? 10000 : 20000;
            if (st == RS_DONE) {
                J_live = false;
                for (auto &r : R) { const uint8_t *p = pub_of(r.name); if (p && !memcmp(p, J.pub, 6)) {
                    if (r.e.have) { r.e.prev = r.e.cur; r.e.prev_t_ms = r.e.t_ms; r.e.have_prev = true; r.e.cur.up_s += 600; r.e.cur.recv += 140; r.e.cur.sent += 70; r.e.cur.air_tx_s += 30; }
                    else { r.e.cur = mk(3 * 86400, 20500, 11800, 4100, 28000, -104, -95, -6, 3950); r.e.have = true; }
                    r.e.t_ms = now32();
                } }
            }
        }
        return;
    }
    if (J_knob != g_knobs.rs) {                                    // the script picked a state for Placerville's job
        J_knob = g_knobs.rs; memset(&J, 0, sizeof J);
        const uint8_t *p = pub_of("Placerville RPT"); if (p) memcpy(J.pub, p, 6);
        J.state = (uint8_t)(g_knobs.rs % 100); J.seq = 100 + (uint32_t)g_knobs.rs; J.hops = 1;
        J.not_saved_unsure = g_knobs.rs >= 100;                    // "set rs 104": done, password not saved (late answer?)
        J.t_start_ms = now32() > 6000 ? now32() - 6000 : 0; J.timeout_ms = 20000; J.perms = 0; J.fw = 1;
    }
}
extern "C" bool repstat_request(const uint8_t pub6[6], const char *pw, bool remember, bool use_saved) {
    job_tick();
    if (J.state == RS_SENDING || J.state == RS_LOGIN || J.state == RS_STATUS) { sim_note("repstat_request: busy"); return false; }
    sim_note("repstat_request(%02X%02X.., pw %s, remember=%d, use_saved=%d)", pub6[0], pub6[1], pw && pw[0] ? "<typed>" : "blank", remember, use_saved);
    memset(&J, 0, sizeof J); memcpy(J.pub, pub6, 6); J.state = RS_SENDING; J.seq = 500; J.t_start_ms = now32(); J.timeout_ms = 20000;
    J.flood = false; J.hops = 1; J.saved = remember;
    J_live = true; J_t0 = g_sim_ms;
    return true;
}
extern "C" void repstat_get_job(rs_job_t *o) { job_tick(); *o = J; }
extern "C" bool repstat_get(const uint8_t pub6[6], rs_entry_t *o) {
    init();
    for (auto &r : R) { const uint8_t *p = pub_of(r.name); if (p && !memcmp(p, pub6, 6) && r.e.have) { *o = r.e; return true; } }
    return false;
}
extern "C" uint32_t repstat_wait_ms(const uint8_t pub6[6]) {
    // the same repeater once a minute: Folsom's reading is 4 min old (may ask), a just-finished fake exchange waits
    if (J.state == RS_DONE && !memcmp(J.pub, pub6, 6) && now32() - J.t_start_ms < 60000) return 60000 - (now32() - J.t_start_ms);
    return 0;
}
static bool s_saved_folsom = true;
extern "C" bool repstat_pw_saved(const uint8_t pub6[6]) { const uint8_t *p = pub_of("Folsom Lake RPT"); return s_saved_folsom && p && !memcmp(p, pub6, 6); }
extern "C" void repstat_pw_forget(const uint8_t pub6[6]) { sim_note("repstat_pw_forget(%02X%02X..)", pub6[0], pub6[1]); s_saved_folsom = false; }
