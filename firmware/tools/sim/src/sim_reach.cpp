// Stand-ins for reach_net.cpp (UI simulator only): the server side of Reach, shaped like reach_net's answers.
// "set rx N": 0 a server that answers after 1.2 s (default), 1 no server set, 2 no Wi-Fi, 3 loading forever,
// 4 errors with a 30 s back-off, 5 empty answers / "not seen" errors, 6 hostile: longest names, odd characters,
// every list full and cut, 7 odd places: every repeater on one spot, observers across 180 degrees, near a pole, and
// "placed" ones with NaN / infinite / out-of-range coordinates the page must leave off the map, 8 as 0 but the observer
// that hears directly stands right next to this console, 9 every ask refused for now (as in a back-off), the last
// answer kept. "rxbump" bumps seq with nothing new (as the real side does when it refreshes the host line). Asks are refused like the real one: page closed, no server, busy, back-off, within 2 s.
// "set rxlate N" (N ms, 0 off): the server side learns the server and Wi-Fi only when the feed task runs, as it would
// on the device if reach_set_open() didn't read them itself (the feed has a lower priority than the UI, so it runs
// after the page has drawn): until N ms after open reach_get() says host "" / IDLE. Then the feed "runs" every second
// like region_task: Wi-Fi comes from "set wifi" (NOWIFI while down, a waiting ask kept and run once it's back), and
// an ask wakes it at once. With N = 1 the feed first runs at the page's first poll.
#include <string.h>
#include <stdio.h>
#include "sim.h"
#include "reach.h"

static rx_result_t R; static bool s_open; static uint32_t s_seq = 1, s_ask_ms, s_last_ask, s_err_until;
static uint8_t s_hash[8]; static char s_key[RX_KEY_HEX + 1], s_q[32];
static uint32_t s_adv_first;                       // when the tested node's adverts were first asked for
static int s_asks[8];                              // asks taken per kind, for expect_asks
// rxlate: when the feed task runs next, whether it has run since open, an ask held while Wi-Fi is down
static uint32_t s_feed_at; static bool s_fed, s_qwait;
static uint32_t now32(void) { return (uint32_t)g_sim_ms; }
static void bump(void) { s_seq++; R.seq = s_seq; }
static int mode(void) { return g_knobs.rx; }
static bool late(void) { return g_knobs.rxlate > 0; }

extern "C" void hx_node_pubkey(uint8_t out[32]) { for (int i = 0; i < 32; i++) out[i] = (uint8_t)(0xA1 + i * 0x11); }

static void place(rx_place_t *p, const char *name, int ci, bool placed) {
    memset(p, 0, sizeof *p); snprintf(p->name, sizeof p->name, "%s", name);
    const hx_contact_t *c = ci >= 0 ? sim_contact(ci) : NULL;
    if (c) { snprintf(p->key, sizeof p->key, "%02X%02X%02X%02X%02X%02X", c->pub[0], c->pub[1], c->pub[2], c->pub[3], c->pub[4], c->pub[5]);
             p->placed = placed && (c->lat || c->lon); p->lat = c->lat / 1e6f; p->lon = c->lon / 1e6f; }
}
static void hop(rx_follow_t *f, int ci, int ci2, bool known) {   // ci2 >= 0: a code two repeaters share (a guess)
    rx_hop_t *h = &f->hop[f->nh++];
    const hx_contact_t *c = sim_contact(ci);
    memcpy(h->code, c->pub, 2); h->hs = 2;
    if (!known) { h->nc = 0; return; }
    place(&h->c[0], c->name, ci, true); h->nc = 1; h->sure = ci2 < 0;
    if (ci2 >= 0) { place(&h->c[1], sim_contact(ci2)->name, ci2, true); h->nc = 2; }
}
static void report(rx_follow_t *f, const char *name, double dla, double dlo, bool placed, float snr, bool has, int np, const int *p) {
    rx_report_t *r = &f->r[f->nr++];
    snprintf(r->name, sizeof r->name, "%s", name); snprintf(r->key, sizeof r->key, "%02X0B5EAA%02X10", (unsigned)(f->nr & 0xFF), (unsigned)((f->nr * 3) & 0xFF));
    r->placed = placed; r->lat = (float)(38.5816 + dla); r->lon = (float)(-121.4944 + dlo);
    r->snr = snr; r->has_snr = has; r->np = (uint8_t)np; for (int i = 0; i < np; i++) r->p[i] = (uint8_t)p[i];
}
static const char *const HOSTILE[] = {
    "Very Long Observer Name That Ne", "\xF0\x9F\x93\xA1\xF0\x9F\x93\xA1 Obs \xE2\x9C\x93 \xC3\xA9\xC3\xA9", "%s%n%x%d <script>", "RTL \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D obs",
    "\xC3\x91o \xC3\x91" "ame \xE2\x9C\x93 \xC3\xA9moji", "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW", "a", "........................",
};
static void make_packet(rx_follow_t *f) {
    memset(f, 0, sizeof *f); memcpy(f->hash, s_hash, 8); f->ptype = 5; f->flood = true;
    snprintf(f->when, sizeof f->when, "2026-12-16 10:31:12");
    if (mode() == 6) {
        for (int i = 0; i < RX_HOPS_MAX; i++) {
            rx_hop_t *h = &f->hop[f->nh++]; h->code[0] = (uint8_t)(0x10 + i); h->code[1] = (uint8_t)(0x80 + i); h->hs = 2;
            h->nc = (uint8_t)(i % 4 == 0 ? 7 : 1); h->sure = i % 4 != 0;
            for (int k = 0; k < (h->nc < RX_CAND_MAX ? h->nc : RX_CAND_MAX); k++) {
                rx_place_t *c = &h->c[k]; snprintf(c->name, sizeof c->name, "%s", HOSTILE[(i + k) % 8]);
                c->placed = i % 3 != 1; c->lat = (float)(38.2 + (i % 8) * 0.11 + k * 0.03); c->lon = (float)(-122.0 + (i / 8) * 0.25 + k * 0.05);
            }
        }
        for (int k = 0; k < RX_REPORTS_MAX; k++) {
            int p[RX_RPATH_MAX]; for (int i = 0; i < RX_RPATH_MAX; i++) p[i] = (k + i * 3) % RX_HOPS_MAX;
            report(f, HOSTILE[k % 8], -0.4 + k * 0.04, -0.6 + (k % 5) * 0.2, k % 3 != 0, -19.75f + k * 1.5f, k % 4 != 3, k % 5 ? RX_RPATH_MAX : 0, p);
        }
        f->cut = true;
        return;
    }
    if (mode() == 7) {
        const double inf = 1.0 / 0.0, nan = 0.0 / 0.0;
        for (int i = 0; i < 4; i++) {              // four codes, all at the same spot
            rx_hop_t *h = &f->hop[f->nh++]; h->code[0] = (uint8_t)(0x40 + i); h->code[1] = 0x11; h->hs = 2; h->nc = 1; h->sure = true;
            snprintf(h->c[0].name, sizeof h->c[0].name, "Same Spot %d", i); h->c[0].placed = true; h->c[0].lat = -16.5f; h->c[0].lon = 179.95f;
        }
        rx_hop_t *h = &f->hop[f->nh++]; h->code[0] = 0x77; h->code[1] = 0x22; h->hs = 2; h->nc = 1; h->sure = true;   // NaN, said to be placed
        snprintf(h->c[0].name, sizeof h->c[0].name, "NaN Spot"); h->c[0].placed = true; h->c[0].lat = (float)nan; h->c[0].lon = (float)nan;
        static const int a[] = {0, 1, 2, 3, 4}, b[] = {0};
        static const struct { const char *n; double la, lo; } O[] = {
            {"Across 180", -16.6, -179.9}, {"Near the pole", 84.99, 179.99}, {"Inf obs", inf, 10}, {"NaN obs", nan, nan},
            {"Off the globe", 123, 500}, {"Same spot obs", -16.5, 179.95},
        };
        for (int k = 0; k < 6; k++) {
            report(f, O[k].n, 0, 0, true, -3.0f, true, k ? 1 : 5, k ? b : a);
            f->r[f->nr - 1].lat = (float)O[k].la; f->r[f->nr - 1].lon = (float)O[k].lo;
        }
        return;
    }
    hop(f, 1, -1, true);   // 0 Folsom Lake RPT
    hop(f, 3, 11, true);   // 1 Placerville / Woodland: the same 2-byte code
    hop(f, 2, -1, true);   // 2 Auburn Ridge RPT
    hop(f, 4, -1, true);   // 3 Davis Core RPT
    hop(f, 9, -1, false);  // 4 a code the server doesn't know
    hop(f, 10, -1, true);  // 5 Citrus Heights RPT
    static const int a[] = {0, 2}, b[] = {0}, c[] = {1}, d[] = {1, 3}, e[] = {0, 2, 5}, g[] = {4};
    report(f, "Rocklin Obs", 0.21, 0.27, true, 6.2f, true, 2, a);
    report(f, "Elk Grove Obs", -0.17, 0.04, true, 3.0f, true, 1, b);
    report(f, "Davis Obs", 0.0, -0.25, true, -4.5f, true, 1, c);
    report(f, "Yuba City Obs", 0.55, -0.12, true, -8.1f, true, 2, d);
    report(f, "Grass Valley Obs", 0.63, 0.45, false, -11.0f, true, 3, e);
    report(f, "Lodi Obs (no position)", -0.45, 0.1, false, 0, false, 1, g);
    report(f, "Folsom Obs", mode() == 8 ? 0.0005 : 0.08, mode() == 8 ? 0.0005 : 0.36, true, 7.5f, true, 0, NULL);
}
static void make_links(rx_links_t *L) {
    memset(L, 0, sizeof *L); L->days = 3; L->known = true;
    if (mode() == 6) {
        L->n = RX_LINKS_MAX; L->more = 57; L->partial = true; L->days = 1;
        for (int i = 0; i < RX_LINKS_MAX; i++) {
            rx_link_t *l = &L->l[i]; snprintf(l->name, sizeof l->name, "%s", HOSTILE[i % 8]);
            l->we = (uint32_t)(i * 977 % 4000000000u); l->they = (uint32_t)((RX_LINKS_MAX - i) * 1234567u); l->obs = i % 3 == 0;
            l->placed = i % 2 == 0; l->lat = (float)(38.58 + (i % 6 - 3) * 0.3); l->lon = (float)(-121.49 + (i % 5 - 2) * 0.4);
        }
        L->nd = 8; for (int i = 0; i < 8; i++) { snprintf(L->d[i].name, sizeof L->d[i].name, "%s", HOSTILE[i]); L->d[i].snr = -20 + i * 4.5f; L->d[i].has_snr = true; L->d[i].n = 3; }
        return;
    }
    if (mode() == 7) {                             // same spot as the console, across 180, NaN said to be placed
        static const struct { const char *n; float la, lo; } Y[] = { {"Here", 38.5816f, -121.4944f}, {"Across 180", -16.6f, -179.9f}, {"NaN", 0.0f / 0.0f, 1}, {"Pole", 89.9f, 0} };
        for (int i = 0; i < 4; i++) { rx_link_t *l = &L->l[L->n++]; snprintf(l->name, sizeof l->name, "%s", Y[i].n); l->we = l->they = 1; l->placed = true; l->lat = Y[i].la; l->lon = Y[i].lo; }
        return;
    }
    static const struct { int ci; uint32_t we, they; bool obs; } X[] = { {1, 41, 22, false}, {0, 9, 14, false}, {2, 18, 6, false}, {5, 0, 3, true}, {4, 5, 0, false}, {12, 2, 1, false}, {6, 0, 7, true} };
    for (int i = 0; i < 7; i++) {
        rx_link_t *l = &L->l[L->n++]; const hx_contact_t *c = sim_contact(X[i].ci);
        snprintf(l->name, sizeof l->name, "%s", c->name); l->we = X[i].we; l->they = X[i].they; l->obs = X[i].obs;
        l->placed = c->lat || c->lon; l->lat = c->lat / 1e6f; l->lon = c->lon / 1e6f;
    }
    L->nd = 2; snprintf(L->d[0].name, sizeof L->d[0].name, "%s", sim_contact(1)->name); L->d[0].snr = 4.5f; L->d[0].has_snr = true;
    snprintf(L->d[1].name, sizeof L->d[1].name, "%s", sim_contact(0)->name); L->d[1].snr = -9.0f; L->d[1].has_snr = true;
}
static void make_find(void) {
    R.nn = 0;
    int n = mode() == 6 ? RX_FIND_MAX : 3;
    static const char *const N[] = {"Folsom Lake RPT", "Folsom Hills Node", "Folsom Obs"};
    for (int i = 0; i < n; i++) {
        rx_node_t *d = &R.nodes[R.nn++];
        for (int k = 0; k < RX_KEY_HEX; k++) d->key[k] = "0123456789abcdef"[(i * 7 + k * 3 + 5) & 15];
        snprintf(d->name, sizeof d->name, "%s", mode() == 6 ? HOSTILE[i % 8] : N[i]);
        snprintf(d->role, sizeof d->role, "%s", i == 2 ? "observer" : "repeater");
        d->placed = true; d->lat = 38.68f + i * 0.02f; d->lon = -121.17f; snprintf(d->last, sizeof d->last, "2026-12-16 10:0%d", i);
    }
}
static void finish(void) {
    if (R.state != RX_ST_BUSY || mode() == 3 || now32() - s_ask_ms < 1200) return;
    if (mode() == 4) { R.state = RX_ST_ERROR; snprintf(R.err, sizeof R.err, "The server is busy."); R.wait_s = 30; s_err_until = now32() + 30000; bump(); return; }
    R.wait_s = 0; R.err[0] = 0;
    if (mode() == 5 && (R.kind == RX_Q_PACKET || R.kind == RX_Q_LINKS)) {
        R.state = RX_ST_ERROR; snprintf(R.err, sizeof R.err, R.kind == RX_Q_PACKET ? "This server hasn't seen that packet." : "This server doesn't know that node yet.");
        bump(); return;
    }
    switch (R.kind) {
    case RX_Q_PACKET: make_packet(&R.pk); break;
    case RX_Q_LINKS: make_links(&R.links); break;
    case RX_Q_FIND: if (mode() == 5) R.nn = 0; else make_find(); break;
    case RX_Q_ADVERTS: {                           // the node's own new advert shows 20 s after the first ask
        R.nadv = mode() == 5 ? 0 : 3;
        for (int i = 0; i < 3; i++) for (int k = 0; k < 8; k++) R.adv[i][k] = (uint8_t)(0x20 + i * 16 + k);
        if (mode() != 5 && now32() - s_adv_first > 20000) {
            memmove(R.adv[1], R.adv[0], 3 * 8); for (int k = 0; k < 8; k++) R.adv[0][k] = (uint8_t)(0xD0 + k); R.nadv = 4;
        }
        break;
    }
    }
    R.state = RX_ST_DONE; bump();
}
static bool ask(int kind) {
    if (!s_open || mode() == 9) return false;
    // rxlate: like the real ask, refused only with no server set; taken with Wi-Fi down (the feed holds it till it's back)
    if (late() && mode() == 1) return false;
    else if (late()) s_feed_at = now32();          // region_wake(): the feed runs at the next poll
    else if (mode() == 1) { if (R.state != RX_ST_NOSERVER) { R.state = RX_ST_NOSERVER; R.host[0] = 0; bump(); } return false; }
    else if (mode() == 2) { if (R.state != RX_ST_NOWIFI) { R.state = RX_ST_NOWIFI; bump(); } return false; }
    if (R.state == RX_ST_BUSY && mode() != 3) return false;
    if (now32() < s_err_until || (s_last_ask && now32() - s_last_ask < 2000)) return false;
    s_last_ask = now32(); s_ask_ms = now32();
    R.kind = (uint8_t)kind; R.state = RX_ST_BUSY; R.err[0] = 0; R.wait_s = 0; bump();
    sim_note("reach ask kind %d", kind); s_asks[kind & 7]++;
    return true;
}
static void host(void);
// rxlate: one run of the feed task's loop (reach_service's set_link): the host line, no server / no Wi-Fi, and a
// waiting ask that starts once Wi-Fi is back (answered 1.2 s later).
static void feed(void) {
    s_fed = true; s_feed_at = now32() + 1000;
    char was[sizeof R.host]; snprintf(was, sizeof was, "%s", R.host); uint8_t st = R.state;
    host();
    if (mode() == 1) R.state = RX_ST_NOSERVER;
    else if (!g_knobs.wifi) { if (R.state != RX_ST_NOWIFI) { if (R.state == RX_ST_BUSY) s_qwait = true; R.state = RX_ST_NOWIFI; } }
    else if (R.state == RX_ST_NOWIFI || R.state == RX_ST_NOSERVER) { R.state = s_qwait ? RX_ST_BUSY : RX_ST_IDLE; s_ask_ms = now32(); s_qwait = false; }
    if (st != R.state || strcmp(was, R.host)) bump();
}
static void host(void) { snprintf(R.host, sizeof R.host, "%s", mode() == 1 ? "" : mode() == 6 ? "very-long-corescope-host-name.example-mesh.network" : "scope.example-mesh.net"); }
extern "C" void reach_set_open(bool on) {
    sim_note("reach_set_open(%d)", on);
    s_open = on; host();
    R.state = mode() == 1 ? RX_ST_NOSERVER : mode() == 2 ? RX_ST_NOWIFI : on ? RX_ST_IDLE : RX_ST_CLOSED;
    s_fed = s_qwait = false; s_feed_at = now32() + (uint32_t)g_knobs.rxlate;
    if (late()) { R.host[0] = 0; R.state = on ? RX_ST_IDLE : RX_ST_CLOSED; }
    if (!on) s_err_until = 0;
    bump();
}
extern "C" bool reach_ask_packet(const uint8_t h[8]) { if (!h) return false; memcpy(s_hash, h, 8); return ask(RX_Q_PACKET); }
extern "C" bool reach_ask_links(const char *k) { if (!k) return false; snprintf(s_key, sizeof s_key, "%s", k); return ask(RX_Q_LINKS); }
extern "C" bool reach_ask_find(const char *q) { if (!q || strlen(q) < 2) return false; snprintf(s_q, sizeof s_q, "%s", q); return ask(RX_Q_FIND); }
extern "C" bool reach_ask_adverts(const char *k) {
    if (!k) return false;
    if (strcmp(k, s_key)) s_adv_first = now32();
    snprintf(s_key, sizeof s_key, "%s", k); return ask(RX_Q_ADVERTS);
}
void sim_reach_bump(void) { bump(); }
int sim_reach_asks(int kind) { int n = s_asks[kind & 7]; s_asks[kind & 7] = 0; return n; }
extern "C" uint32_t reach_seq(void) {
    if (late() && s_open && (int32_t)(now32() - s_feed_at) >= 0) feed();
    finish();                                      // wait_s is the back-off at the time of the answer (the page ages it)
    return s_seq;
}
extern "C" bool reach_get(rx_result_t *out) { reach_seq(); if (!s_open) return false; if (!late() || s_fed) host(); *out = R; out->seq = s_seq; return true; }

// ---- Verified mark: the server reports one more observer every 4 s, up to 4 ----
#include <map>
#include <string>
static std::map<std::string, uint32_t> s_vfy;
extern "C" void reach_verify_track(const uint8_t h[8], uint32_t age, int) { if (age < RX_VFY_WINDOW_MS) s_vfy.emplace(std::string((const char *)h, 8), now32()); }
extern "C" void reach_verify_mine(const uint8_t (*)[6], int) {}
extern "C" int reach_verify_count(const uint8_t h[8]) { auto i = s_vfy.find(std::string((const char *)h, 8)); if (i == s_vfy.end()) return 0; uint32_t n = (now32() - i->second) / 4000; return n > 4 ? 4 : (int)n; }
extern "C" uint32_t reach_verify_version(void) { uint32_t v = now32() / 4000; return s_vfy.empty() ? 0 : v; }
