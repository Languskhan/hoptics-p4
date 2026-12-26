// Fake data for the simulator: the node engine (node.h), Wi-Fi (net.h), MQTT observer, web/OTA and hardware.
// Everything is deterministic (same pictures every run). Packets keep arriving as simulated time passes.
// To add or change fake data, edit the tables below (see README "Fake data").
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "node.h"
#include "net.h"
#include "mqtt_obs.h"
#include "web.h"
#include "hw.h"
#include "sim.h"
#include "node_util.h"

sim_knobs_t g_knobs = { true, true, true, true, true, OTA_IDLE, 1, 1, 2, false };
static uint32_t now_unix(void) { return SIM_UNIX_AT_BOOT + (uint32_t)(g_sim_ms / 1000); }
static uint32_t now32(void) { return (uint32_t)g_sim_ms; }

// ---------------- contacts ----------------
// name, type (1 chat, 2 repeater, 3 room, 4 sensor), minutes since heard, lat/lon offset from Sacramento (x0.01 deg),
// stored route hops (0xFF = flood), heard pattern (bit i = heard i hours ago)
typedef struct { const char *name; uint8_t type; uint32_t mins; int dlat, dlon; uint8_t hops; uint32_t heard; } fake_contact_t;
static const fake_contact_t FC[] = {
    {"SMF Sutter Butte RPT",  2,    2,  60, -30, 0xFF, 0xFFFFFF}, {"Folsom Lake RPT",     2,    4,   8,  32,    0, 0xFFFFFF},
    {"Auburn Ridge RPT",      2,    9,  35,  40,    1, 0xFFF7FF}, {"Placerville RPT",     2,   31,  14,  70,    1, 0xF7FFFE},
    {"Davis Core RPT",        2,   52,   0, -22,    2, 0x0FFFFF}, {"Elk Grove South",     2,   75, -17,   3, 0xFF, 0x3F0FF0},
    {"Roseville Hub",         2,  140,  20,  20,    1, 0x00FFFC}, {"Rancho Cordova RPT",  2,  410,   3,  18,    2, 0x000FC0},
    {"Lincoln Hills RPT",     2, 2950,  32,  20, 0xFF, 0x000000}, {"Galt Water Tower",    2, 1500, -35,   9, 0xFF, 0x800000},
    {"Citrus Heights RPT",    2,   22,  13,  20,    1, 0xFFFFFF}, {"Woodland North",      2,  610,  10, -30, 0xFF, 0x00F000},
    {"Carmichael Bridge",     2,   17,   6,  15,    1, 0xFFFFFF}, {"West Sac Levee RPT",  2,   65,   0,  -4,    1, 0xFFFF0F},
    {"SMF Room",              3,   40,   1,   1,    1, 0xFFFFFF}, {"Weather Stn Natomas", 4,   12,   7,  -3,    2, 0xFFFFFF},
    {"Mike T-Deck",           1,    3,   5,   8,    1, 0x00000F}, {"Ava Heltec V4",       1,   11,   2,   1,    2, 0x0000FF},
    {"Jordan M9",             1,   95,  -6,  12,    3, 0x000F00}, {"Sam Station G2",      1,  300,  15,  25, 0xFF, 0xF00000},
    {"Riley Wio Tracker",     1,    7,  -2,  -2,    1, 0x000003}, {"Chris RAK4631",       1, 1100,  25,  -9, 0xFF, 0x000000},
    {"Pat Cardputer",         1,   48,   4,   4,    2, 0x00000E}, {"Taylor Heltec T114",  1,   19,  -9,  15,    1, 0x00003F},
    {"Lee SenseCAP",          1,  240,   0,   0, 0xFF, 0x0000F0}, {"Morgan T-Echo",       1,   33,   9,  -8,    2, 0x00001F},
    {"Very Long Node Name For Testing", 1, 8, 3, 3, 1, 0x00000F}, {"Ño Ñame ✓ émoji 📡", 1, 14, -4, 6, 1, 0x00000F},
};
#define NFC ((int)(sizeof FC / sizeof FC[0]))
static hx_contact_t s_c[NFC];

static void make_contacts(void) {
    for (int i = 0; i < NFC; i++) {
        hx_contact_t *c = &s_c[i]; memset(c, 0, sizeof *c);
        uint32_t h = 2166136261u; for (const char *p = FC[i].name; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;   // stable fake key
        for (int k = 0; k < 6; k++) c->pub[k] = (uint8_t)(h >> (k * 5));
        snprintf(c->name, sizeof c->name, "%s", FC[i].name);
        c->type = FC[i].type; c->path_len = FC[i].hops;
        c->last_heard = now_unix() - FC[i].mins * 60;
        c->lat = (int32_t)((38.5816 + FC[i].dlat * 0.01) * 1e6); c->lon = (int32_t)((-121.4944 + FC[i].dlon * 0.01) * 1e6);
        if (i % 7 == 6) c->lat = c->lon = 0;                    // some nodes don't share a position
        c->heard_bits = FC[i].heard; c->heard_hour = now_unix() / 3600;
    }
    // two repeaters whose 2-byte path codes collide, like it happens on a real mesh
    s_c[11].pub[0] = s_c[3].pub[0]; s_c[11].pub[1] = s_c[3].pub[1];
}
const hx_contact_t *sim_contact(int i) { return i >= 0 && i < NFC ? &s_c[i] : NULL; }
int sim_contact_find(const char *part) { for (int i = 0; i < NFC; i++) if (strstr(s_c[i].name, part)) return i; return -1; }

// ---------------- packets: one every ~6.5 s, deterministic ----------------
#define PK_GAP_MS 6500
static uint32_t rng(uint32_t x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }
static const int RPT[] = {0, 1, 2, 3, 4, 6, 10, 12, 13};      // repeaters that relay in the fake packets
static void make_packet(uint32_t k, hx_pkt_t *p) {
    uint32_t r = rng(k * 2654435761u + 7);
    memset(p, 0, sizeof *p);
    p->t_ms = (uint32_t)(k * PK_GAP_MS + (r % 2000));
    static const uint8_t TY[] = {4, 5, 5, 5, 2, 3, 8, 4, 5, 9, 1, 0, 5, 3};   // advert, group text (most), text, ack, path...
    p->ptype = TY[r % sizeof TY];
    p->tx = (r % 23) == 0;
    p->route = p->ptype == 3 || p->ptype == 8 ? 2 : 1;                         // flood mostly, some direct
    p->hash_size = 2;
    p->hops = p->tx ? 0 : (uint8_t)((r >> 8) % 5);
    p->len = (uint16_t)(20 + (r >> 12) % 140);
    p->snr = p->tx ? 0 : (float)((int)((r >> 4) % 260) - 160) / 10.0f;        // -16 .. +10 dB
    p->rssi = p->tx ? 0 : -120.0f + (p->snr + 16) * 2.2f;
    p->path_len = 0;
    for (int i = 0; i < 8; i++) p->hash[i] = (uint8_t)(rng(k * 31u + (uint32_t)i) >> 8);   // [RX] stands in for the packet hash
    for (int h = 0; h < p->hops && p->path_len + 2 <= (int)sizeof p->path; h++) {
        const hx_contact_t *c = &s_c[RPT[(r >> (h * 3)) % (sizeof RPT / sizeof RPT[0])]];
        p->path[p->path_len++] = c->pub[0]; p->path[p->path_len++] = c->pub[1];
    }
    if (p->hops) {
        const hx_contact_t *last = &s_c[RPT[(r >> ((p->hops - 1) * 3)) % (sizeof RPT / sizeof RPT[0])]];
        snprintf(p->via, sizeof p->via, "%02X%02X", last->pub[0], last->pub[1]);
    }
}
static uint32_t pk_count(void) { return (uint32_t)(g_sim_ms / PK_GAP_MS); }   // packets that have arrived so far
const hx_pkt_t *sim_packet(int i) {
    static hx_pkt_t p; uint32_t n = pk_count();
    if (i < 0 || (uint32_t)i >= n || i >= HX_PKT_HIST) return NULL;
    uint32_t k = n - 1 - (uint32_t)i; make_packet(k, &p);
    if (p.t_ms > now32()) p.t_ms = now32();
    return &p;
}

// ---------------- messages ----------------
static hx_msg_t s_m[HX_MSG_HIST]; static int s_mn; static uint32_t s_mid, s_msgs_v, s_heard_v;
static const char *CHANS[] = {"Public", "#smf", "#test", "#emcomm"};
static hx_msg_t *msg_add(uint8_t kind, int chan, int peer, bool out, const char *from, const char *text, uint32_t ago_s) {
    if (s_mn >= HX_MSG_HIST) { memmove(s_m, s_m + 1, sizeof s_m[0] * (HX_MSG_HIST - 1)); s_mn--; }
    hx_msg_t *m = &s_m[s_mn++]; memset(m, 0, sizeof *m);
    m->id = ++s_mid; m->t = now_unix() - ago_s; m->kind = kind; m->chan = (int8_t)chan; m->outgoing = out;
    if (peer >= 0) memcpy(m->peer, s_c[peer].pub, 6);
    snprintf(m->from, sizeof m->from, "%s", from); snprintf(m->text, sizeof m->text, "%s", text);
    m->hops = out ? 0 : (uint8_t)(1 + s_mid % 3); m->snr = out ? 0 : -3.5f + (float)(s_mid % 9);
    m->state = out ? HX_ST_ACKED : HX_ST_RECV;
    make_packet(s_mid * 3, &m->pk); m->pk.ptype = kind == HX_MSG_DM ? 2 : 5; m->pk.tx = out;
    m->pk.t_ms = now32() - ago_s * 1000;
    s_msgs_v++;
    return m;
}
bool sim_blocked(int kind, int chan, const uint8_t *peer, const char *from);
void sim_inject_msg(bool dm, const char *from, const char *text) {
    int peer = dm ? sim_contact_find(from) : -1;
    if (dm && peer < 0) peer = 16;
    if (sim_blocked(dm ? HX_MSG_DM : HX_MSG_CHAN, dm ? 0 : 1, dm ? s_c[peer].pub : NULL, from)) { sim_note("dropped %s from %s (blocked)", dm ? "DM" : "channel message", from); return; }
    msg_add(dm ? HX_MSG_DM : HX_MSG_CHAN, dm ? 0 : 1, peer, false, dm ? s_c[peer].name : from, text, 0);
    sim_note("incoming %s from %s: %s", dm ? "DM" : "channel message", from, text);
}
static void make_messages(void) {
    msg_add(HX_MSG_CHAN, 0, -1, false, "Ava Heltec V4", "Morning all, anyone hearing the new Folsom repeater?", 7200);
    msg_add(HX_MSG_CHAN, 0, -1, false, "Mike T-Deck", "Loud and clear from Fair Oaks, 2 hops", 7000);
    hx_msg_t *o = msg_add(HX_MSG_CHAN, 0, -1, true, "", "Copy, hearing it direct here at -4 dB", 6900);
    o->heard = 3; o->heard_n = 2; memcpy(o->heard_by[0], s_c[1].pub, 2); memcpy(o->heard_by[1], s_c[12].pub, 2);
    msg_add(HX_MSG_CHAN, 1, -1, false, "Jordan M9", "SMF net check-in tonight 8 PM on #smf", 5400);
    msg_add(HX_MSG_CHAN, 1, -1, false, "Taylor Heltec T114", "Checking in from Rancho, solar node is up 📡", 3600);
    msg_add(HX_MSG_CHAN, 1, -1, false, "Very Long Node Name For Testing",
            "This is a deliberately long message to check wrapping in the chat bubbles: the quick brown fox jumps over the lazy dog, twice over, to fill the line.", 3000);
    msg_add(HX_MSG_CHAN, 2, -1, false, "Riley Wio Tracker", "test 1 2 3", 1200);
    msg_add(HX_MSG_CHAN, 3, -1, false, "Lee SenseCAP", "Power out on Greenback Ln, running on battery", 900);
    msg_add(HX_MSG_DM, 0, 16, false, "Mike T-Deck", "Hey, can you check if my repeater shows up for you?", 2400);
    msg_add(HX_MSG_DM, 0, 16, true, "", "Yes, heard Auburn Ridge 9 min ago, SNR 6", 2300);
    hx_msg_t *f = msg_add(HX_MSG_DM, 0, 17, true, "", "Are you at the meetup Saturday?", 1800); f->state = HX_ST_FAILED;
    f = msg_add(HX_MSG_DM, 0, 17, true, "", "Bringing the spare antenna", 1790); f->state = HX_ST_FAILED; memset(&f->pk, 0, sizeof f->pk);   // refused by the send limit
    msg_add(HX_MSG_DM, 0, 17, false, "Ava Heltec V4", "Sorry missed that, yes I'll be there", 600);
    msg_add(HX_MSG_DM, 0, sim_contact_find("Ño Ñame"), false, "Ño Ñame ✓ émoji 📡", "Ünïcödé test ✓ ✗ – “quotes” — and emoji 👍", 300);
    s_heard_v = 1;
}

// ---------------- node.h ----------------
static uint32_t s_contacts_v = 0;   // starts at 0 like the board (contacts loaded at boot bump nothing)
void sim_data_init(void) { make_contacts(); make_messages(); }

static hx_radio_cfg_t s_rc = hx_radio_default(); static uint32_t s_rseq = 1;
extern "C" void hx_radio_get(hx_radio_cfg_t *o) { *o = s_rc; }
extern "C" bool hx_radio_set(const hx_radio_cfg_t *c, char *err, size_t n) {
    if (!hx_radio_check(c, err, n)) return false;
    s_rc = *c; s_rseq++; sim_note("hx_radio_set(%.3f/%.1f/SF%u/CR%u, %d dBm, %u-byte hash)", (double)c->freq, (double)c->bw, c->sf, c->cr, c->tx, c->path_hash);
    return true;
}
extern "C" uint32_t hx_radio_seq(void) { return s_rseq; }
extern "C" bool hx_radio_chosen(void) { return s_rseq > 1; }
extern "C" void hx_get_status(hx_status_t *o) {
    memset(o, 0, sizeof *o);
    snprintf(o->name, sizeof o->name, "%s", g_knobs.named ? "Hoptics P4 Console" : "");
    snprintf(o->pub_hex, sizeof o->pub_hex, "A1B2C3D4E5F60718");
    o->radio_ok = g_knobs.radio_ok; o->named = g_knobs.named;
    o->freq = s_rc.freq; o->bw = s_rc.bw; o->sf = s_rc.sf; o->cr = s_rc.cr; o->tx_power = s_rc.tx; o->path_hash = s_rc.path_hash; o->preset = s_rc.preset;
    uint32_t n = pk_count();
    o->rx = n * 9 / 10 + 3000; o->tx = n / 23 + 80; o->rx_err = n / 12 + 190; o->rx_err_weak = o->rx_err * 3 / 4; o->rx_err_strong = o->rx_err - o->rx_err_weak;
    o->uptime_s = (uint32_t)(g_sim_ms / 1000); o->airtime_ms = o->tx * 400;
    o->noise_floor = (int16_t)(-114 + (int)((g_sim_ms / 1000) % 5));
    o->gps_data = true; o->gps_fix = g_knobs.gps_fix; o->lat = 38.5816; o->lon = -121.4944; o->sats = g_knobs.gps_fix ? 9 : 0; o->hdop = 0.9f; o->gps_view = 14;
    o->clock_set = g_knobs.clock_set; o->clock = g_knobs.clock_set ? now_unix() : (uint32_t)(g_sim_ms / 1000);
    o->airtime_1h_ms = 61000; o->window_s = 3600; o->chan_busy_ms = 13800; o->chan_window_ms = 60000;
}
extern "C" int hx_get_contacts(hx_contact_t *out, int max) {
    int idx[NFC]; for (int i = 0; i < NFC; i++) idx[i] = i;
    for (int i = 1; i < NFC; i++) for (int j = i; j > 0 && s_c[idx[j]].last_heard > s_c[idx[j - 1]].last_heard; j--) { int t = idx[j]; idx[j] = idx[j - 1]; idx[j - 1] = t; }
    int n = 0; for (int i = 0; i < NFC && n < max; i++) out[n++] = s_c[idx[i]];
    return n;
}
static char s_team[HX_NAME_MAX]; static uint32_t s_team_ms; static int s_team_step, s_roll_seq; static uint32_t s_roll_ms;
extern "C" int hx_get_channels(char names[][HX_NAME_MAX], int max) {
    int n = 0; for (int i = 0; i < 4 && n < max; i++) snprintf(names[n++], HX_NAME_MAX, "%s", CHANS[i]);
    if (s_team[0] && n < max) snprintf(names[n++], HX_NAME_MAX, "%s", s_team);
    return n;
}
// ---- a simulated Chasqui team: runners report in once the team channel exists, answer roll calls; Dee then needs help
static void team_say(const char *who, const char *text, uint8_t hops) {
    hx_msg_t *m = msg_add(HX_MSG_CHAN, 4, -1, false, who, text, 0); m->hops = hops; m->snr = 4.5f - hops * 2; s_msgs_v++;
}
void sim_team_msg(const char *who, const char *text) { team_say(who, text, 1); }
static void team_sim(void) {
    if (!s_team[0]) return;
    static const struct { const char *who, *text; uint8_t hops; } S[] = {
        {"Ana", "^P 38.70120,-121.18050 OK", 1}, {"Ben", "^P 38.64410,-121.27230 MOVE", 2}, {"Cruz", "^M w7k WATER 38.68900,-121.20500 Spring by the oak", 1},
        {"Dee", "^P 38.72500,-121.15800 RALLY", 3}, {"Ben", "^T SPOT Downed tree blocking Hazel Ave north lane", 2}, {"Eli", "^P 38.60900,-121.30100 OK", 2},
        {"Ana", "^M h2q HAZ 38.67000,-121.24000 Road flooded", 1}, {"Cruz", "^P 38.68950,-121.20420 OK", 1}};
    while (s_team_step < (int)(sizeof S / sizeof S[0]) && g_sim_ms - s_team_ms >= (uint32_t)(s_team_step + 1) * 400) { team_say(S[s_team_step].who, S[s_team_step].text, S[s_team_step].hops); s_team_step++; }
    if (s_roll_seq && g_sim_ms - s_roll_ms >= 1500) {
        char b[64]; int q = s_roll_seq; s_roll_seq = 0;
        snprintf(b, sizeof b, "^A %d OK 38.70200,-121.18100", q); team_say("Ana", b, 1);
        snprintf(b, sizeof b, "^A %d MOVE", q); team_say("Ben", b, 2);
        snprintf(b, sizeof b, "^A %d OK", q); team_say("Eli", b, 2);
        team_say("Dee", "^H 38.72500,-121.15800 twisted ankle at the creek", 3);
    }
}
extern "C" bool hx_cmd_add_private(const char *name, const uint8_t key[16]) { (void)key; sim_note("hx_cmd_add_private(\"%s\")", name); snprintf(s_team, sizeof s_team, "%s", name); s_team_ms = g_sim_ms; s_team_step = 0; return true; }
extern "C" bool hx_cmd_remove_channel(const char *name) { sim_note("hx_cmd_remove_channel(\"%s\")", name); if (!strcmp(name, s_team)) s_team[0] = 0; return true; }
extern "C" int hx_get_messages(hx_msg_t *out, int max, uint32_t since) {
    int n = 0; for (int i = 0; i < s_mn && n < max; i++) if (s_m[i].id > since) out[n++] = s_m[i]; return n;
}
// heardadv: adverts heard just now, newest first, ahead of the generated packets. While any is there the generated
// adverts are left out of the log, so a script decides exactly which adverts the last 20 s hold.
static hx_pkt_t s_inj[3]; static int s_ninj;
static void inj(uint8_t seed, int hops) {           // appended: older than the ones before it
    if (s_ninj >= 3) return;
    hx_pkt_t *p = &s_inj[s_ninj++]; memset(p, 0, sizeof *p);
    p->t_ms = now32(); p->ptype = 4; p->route = 1; p->hash_size = 2; p->hops = (uint8_t)hops; p->len = 110;
    p->snr = hops ? -9.5f : 6.25f; p->rssi = -80;
    for (int i = 0; i < 8; i++) p->hash[i] = (uint8_t)(seed * 37 + i * 11 + 1);
}
void sim_heard_advert(int c, int hops, bool other) {
    if (c < 0 || c >= NFC) return;
    s_ninj = 0;
    if (hops) inj((uint8_t)c, hops);                // newest: a repeat of its advert
    inj((uint8_t)c, 0);                             // its advert, heard straight from it
    if (other) inj(200, 0);                         // another node's advert in the same 20 s
    s_c[c].last_heard = now_unix(); s_contacts_v++;
}
extern "C" int hx_get_packets(hx_pkt_t *out, int max) {
    int n = 0; const hx_pkt_t *p;
    for (int i = 0; i < s_ninj && n < max; i++) out[n++] = s_inj[i];
    for (int k = 0; n < max && (p = sim_packet(k)); k++) if (!s_ninj || p->ptype != 4) out[n++] = *p;
    return n;
}
extern "C" uint32_t hx_change_counter(void) { return pk_count() * 7 + s_msgs_v * 3 + s_contacts_v; }
extern "C" uint32_t hx_msgs_version(void) { team_sim(); return s_msgs_v; }
extern "C" uint32_t hx_contacts_version(void) { return s_contacts_v; }
extern "C" uint32_t hx_heard_version(void) { return s_heard_v; }
extern "C" int hx_get_heard(hx_heard_t *out, int max) {
    int n = 0;
    for (int i = s_mn - 1; i >= 0 && n < max; i--) if (s_m[i].outgoing && s_m[i].heard) {
        out[n].id = s_m[i].id; out[n].heard = s_m[i].heard; out[n].heard_n = s_m[i].heard_n; memcpy(out[n].heard_by, s_m[i].heard_by, sizeof out[n].heard_by); n++;
    }
    return n;
}
static uint8_t s_watch[HX_WATCH_MAX][6]; static int s_watch_n;
extern "C" void hx_set_watch(const uint8_t pub6[][6], int n) { s_watch_n = n < 0 ? 0 : n > HX_WATCH_MAX ? HX_WATCH_MAX : n; memcpy(s_watch, pub6, (size_t)s_watch_n * 6); }
extern "C" void hx_get_watch_seen(const uint8_t pub6[][6], int n, uint32_t *seen) { for (int i = 0; i < n; i++) seen[i] = (pub6[i][0] & 1) ? now_unix() - 600 : 0; }
static bool s_share;
extern "C" void hx_set_share_pos(bool on) { s_share = on; sim_note("hx_set_share_pos(%d)", on); }
extern "C" bool hx_get_share_pos(void) { return s_share; }
static uint32_t s_adv_ms, s_adv_gap;                            // same rule as the mesh task: one wait for both kinds
extern "C" uint32_t hx_advert_wait_ms(bool) {
    uint32_t el = now32() - s_adv_ms;
    return s_adv_ms && el < s_adv_gap ? s_adv_gap - el : 0;
}
extern "C" void hx_cmd_advert(bool flood) {
    sim_note("hx_cmd_advert(flood=%d)", flood);
    if (!hx_advert_wait_ms(flood)) { sim_reach_advert(flood); s_adv_ms = now32() ? now32() : 1; s_adv_gap = flood ? HX_ADV_FLOOD_GAP_MS : HX_ADV_ZH_GAP_MS; }
}
// blocked senders: the real list and rules (block_fmt.h); incoming fake messages are filtered like the mesh task does
static hx_block_list_t s_block; static int s_block_exempt = -1;
extern "C" void hx_block_get(hx_block_list_t *out) { *out = s_block; }
extern "C" bool hx_block_sender(const char *name, const uint8_t *key6) { sim_note("hx_block_sender(\"%s\", key=%d)", name ? name : "", key6 != NULL); return hx_block_add(&s_block, name, key6); }
extern "C" bool hx_unblock(int i) { sim_note("hx_unblock(%d)", i); return hx_block_remove(&s_block, i); }
extern "C" void hx_block_exempt_chan(int chan) { s_block_exempt = chan; }
bool sim_blocked(int kind, int chan, const uint8_t *peer, const char *from) {
    return kind == HX_MSG_DM ? hx_block_dm(&s_block, peer) : chan != s_block_exempt && hx_block_chan(&s_block, from);
}
extern "C" void hx_cmd_set_name(const char *name) { sim_note("hx_cmd_set_name(\"%s\")", name); g_knobs.named = name && name[0]; }
// chat send limit: the real one from node_util.h (1 s apart, 10 a minute); a refused send is kept as failed, no packet
static hx_chat_rl_t s_chat_rl;
extern "C" uint32_t hx_chat_wait_ms(void) { return hx_chat_wait(&s_chat_rl, now32() ? now32() : 1); }
static bool chat_take(hx_msg_t *m) {
    uint32_t now = now32() ? now32() : 1;
    if (hx_chat_wait(&s_chat_rl, now)) { m->state = HX_ST_FAILED; memset(&m->pk, 0, sizeof m->pk); sim_note("chat send refused by the limit"); return false; }
    hx_chat_note(&s_chat_rl, now); return true;
}
extern "C" bool hx_cmd_send_chan(int chan, const char *text) {
    sim_note("hx_cmd_send_chan(%d, \"%s\")%s", chan, text, g_knobs.busy ? ": queue full" : "");
    if (g_knobs.busy) return false;
    hx_msg_t *m = msg_add(HX_MSG_CHAN, chan, -1, true, "", text, 0); m->state = HX_ST_SENT; chat_take(m);
    if (chan == 4 && !strncmp(text, "^R ", 3)) { s_roll_seq = atoi(text + 3); s_roll_ms = g_sim_ms; }
    return true;
}
extern "C" bool hx_cmd_send_dm(const uint8_t pub6[6], const char *text) {
    sim_note("hx_cmd_send_dm(%02X%02X.., \"%s\")%s", pub6[0], pub6[1], text, g_knobs.busy ? ": queue full" : "");
    if (g_knobs.busy) return false;
    hx_msg_t *m = msg_add(HX_MSG_DM, 0, -1, true, "", text, 0); memcpy(m->peer, pub6, 6); m->state = HX_ST_SENDING; chat_take(m); return true;
}
extern "C" void hx_cmd_add_hashtag(const char *tag) { sim_note("hx_cmd_add_hashtag(\"%s\")", tag); }
extern "C" bool hx_cmd_new_id(void) { sim_note("hx_cmd_new_id()"); return true; }
extern "C" int hx_new_id_state(void) { return HX_NEWID_SAVED; }
extern "C" void hx_cmd_save_now(void) { sim_note("hx_cmd_save_now()"); }
extern "C" bool hx_cmd_resend(uint32_t id, bool reset) { sim_note("hx_cmd_resend(%u, reset_path=%d)%s", id, reset, g_knobs.busy ? ": queue full" : ""); return !g_knobs.busy; }

// trace: answers 1.8 s after the request, there and back through one repeater
static hx_trace_t s_tr; static uint32_t s_tr_seq;
static void trace_begin(const uint8_t *path, int n, int hs) {
    memset(&s_tr, 0, sizeof s_tr); s_tr.seq = ++s_tr_seq; s_tr.state = HX_TR_WAIT; s_tr.hs = (uint8_t)hs;
    s_tr.n = (uint8_t)(n > HX_TRACE_MAX ? HX_TRACE_MAX : n); memcpy(s_tr.path, path, (size_t)s_tr.n * hs);
    s_tr.t_start_ms = now32(); s_tr.timeout_ms = 8000;
}
extern "C" void hx_cmd_trace(const uint8_t *path, int n, int hs) { sim_note("hx_cmd_trace(%d codes, %d B)", n, hs); trace_begin(path, n, hs); }
extern "C" void hx_cmd_trace_contact(const uint8_t pub6[6]) {
    sim_note("hx_cmd_trace_contact(%02X%02X..)", pub6[0], pub6[1]);
    uint8_t p[6] = { s_c[1].pub[0], s_c[1].pub[1], pub6[0], pub6[1], s_c[1].pub[0], s_c[1].pub[1] };
    trace_begin(p, 3, 2);
}
extern "C" void hx_get_trace(hx_trace_t *o) {
    if (s_tr.state == HX_TR_WAIT && now32() - s_tr.t_start_ms > 1800) {
        s_tr.state = HX_TR_DONE; s_tr.rtt_ms = 1640; s_tr.snr_n = (uint8_t)(s_tr.n + 1);
        for (int i = 0; i <= s_tr.n; i++) s_tr.snr4[i] = (int8_t)((i % 2 ? -5 : 7) * 4 + i);
        s_tr.seq = ++s_tr_seq;
    }
    *o = s_tr;
}
static hx_disc_res_t s_disc;
extern "C" void hx_cmd_discover(void) { sim_note("hx_cmd_discover()"); memset(&s_disc, 0, sizeof s_disc); s_disc.sent = true; s_disc.t_sent_ms = now32(); }
extern "C" void hx_get_discover(hx_disc_res_t *o) {
    static const int who[] = {1, 12, 2, 10, 13};
    static const int8_t th[] = {28, 14, -10, 2, -30}, us[] = {24, 18, -6, -2, -26};
    if (s_disc.sent) {
        int n = (int)((now32() - s_disc.t_sent_ms) / 700); if (n > 5) n = 5;
        for (int i = 0; i < n; i++) { memcpy(s_disc.r[i].pre, s_c[who[i]].pub, 6); s_disc.r[i].their4 = th[i]; s_disc.r[i].our4 = us[i]; s_disc.r[i].t_ms = s_disc.t_sent_ms + 700 * (i + 1); }
        if (n != s_disc.n) { s_disc.n = (uint8_t)n; s_disc.seq++; }
    }
    *o = s_disc;
}

// ---------------- net.h ----------------
static bool s_net_on = true;
extern "C" void net_get_status(net_status_t *o) {
    memset(o, 0, sizeof *o); o->enabled = s_net_on; o->have_creds = true;
    o->connected = s_net_on && g_knobs.wifi;
    snprintf(o->ssid, sizeof o->ssid, "HomeNet-5G");
    if (o->connected) { snprintf(o->ip, sizeof o->ip, "192.168.1.50"); o->rssi = -58; }
    else if (s_net_on) snprintf(o->note, sizeof o->note, "Network not found");
}
extern "C" void net_set_enabled(bool on) { s_net_on = on; sim_note("net_set_enabled(%d)", on); }
static uint64_t s_scan_at;
extern "C" void net_scan(void) { sim_note("net_scan()"); s_scan_at = g_sim_ms; }
extern "C" int net_scan_results(net_ap_t *out, int max) {
    if (s_scan_at && g_sim_ms - s_scan_at < 1500) return -1;
    static const net_ap_t A[] = {{"HomeNet-5G", -52, 3, true}, {"HomeNet", -60, 3, true}, {"Neighbor WiFi", -78, 3, true},
                                 {"xfinitywifi", -82, 0, false}, {"A network name that is 32 chars", -88, 4, true}};
    int n = 0; for (int i = 0; i < 5 && n < max; i++) out[n++] = A[i]; return n;
}
extern "C" void net_connect(const char *ssid, const char *pass) { (void)pass; sim_note("net_connect(\"%s\", <password>)", ssid); }
extern "C" void net_forget(void) { sim_note("net_forget()"); }

// ---------------- mqtt_obs.h ----------------
extern "C" void mqtt_obs_get_cfg(mqtt_cfg_t *o) {
    memset(o, 0, sizeof *o); o->on = true; o->lm_on = true; o->c_on = true; snprintf(o->iata, sizeof o->iata, "SMF");
    snprintf(o->c_url, sizeof o->c_url, "mqtts://mqtt.example.org:8883"); o->c_auth = MQTT_AUTH_USERPASS; snprintf(o->c_user, sizeof o->c_user, "observer"); o->c_pass_set = true;
}
extern "C" void mqtt_obs_get_state(mqtt_slot_state_t o[MQTT_SLOTS], uint32_t *dropped) {
    memset(o, 0, sizeof(mqtt_slot_state_t) * MQTT_SLOTS);
    bool up = g_knobs.wifi;
    o[0].enabled = true; o[0].connected = up; o[0].sent = pk_count(); snprintf(o[0].note, sizeof o[0].note, up ? "Connected" : "Waiting for Wi-Fi");
    o[1].enabled = true; o[1].connected = false; o[1].down_s = 420; o[1].drops = 3; snprintf(o[1].note, sizeof o[1].note, "TLS handshake failed (certificate)");
    if (dropped) *dropped = 0;
}

// ---------------- web.h ----------------
extern "C" void web_get_code(char *o, size_t n) { snprintf(o, n, "482913"); }
extern "C" void web_new_code(void) { sim_note("web_new_code()"); }
extern "C" void web_get_fingerprint(char *o, size_t n) { snprintf(o, n, "3F:A2:91:0C:7B:44:E8:19"); }
extern "C" void web_get_ota(web_ota_t *o) {
    memset(o, 0, sizeof *o); o->state = g_knobs.ota_state; o->pct = 100;
    snprintf(o->version, sizeof o->version, "0.4.8-alpha");
    if (o->state == OTA_FAILED) snprintf(o->note, sizeof o->note, "Image check failed");
}
extern "C" void web_ota_confirm(bool install) { sim_note("web_ota_confirm(%d)", install); g_knobs.ota_state = install ? OTA_INSTALLING : OTA_IDLE; }

// ---------------- hw.h ----------------
static uint8_t s_bl = 255;
extern "C" void hw_backlight(uint8_t pct) { if (pct != s_bl) { s_bl = pct; sim_note("hw_backlight(%u)", pct); } }
extern "C" uint8_t sim_backlight(void) { return s_bl; }
extern "C" void hw_beep(uint16_t hz, uint16_t ms) { (void)hz; (void)ms; }
static int s_notes;
extern "C" void hw_note(uint16_t hz, uint16_t ms, uint8_t wave, uint8_t vol) { (void)hz; (void)ms; (void)wave; (void)vol; s_notes++; }
extern "C" void hw_sound_stop(void) { if (s_notes) sim_note("tone: %d notes", s_notes); s_notes = 0; }
extern "C" bool hw_sound_busy(void) { return false; }
extern "C" bool hw_sd_ok(void) { return true; }
extern "C" bool hw_sd_mount(void) { return true; }

// ---------------- devices.h ----------------
#include "devices.h"
#include "devices_calc.h"
static dev_info_t s_dv[5]; static int s_dvn; static uint32_t s_dvv = 1;
static void dv_init(void) {
    if (s_dvn) return;
    struct { uint8_t a, k; const char *n, *v; bool ok; } d[] = {
        {0x14, DK_BUILTIN, "Touch screen (built in)", "Part of the board", true}, {0x18, DK_BUILTIN, "Audio codec (built in)", "Part of the board", true},
        {0x2F, DK_BUILTIN, "Power chip (built in)", "Part of the board", true}, {0x51, DK_CLOCK, "Real-time clock PCF8563", "10:31:05  17 Dec 2026", true},
        {0x76, DK_WEATHER, "Weather sensor (BME280/BMP280)", "61.3 F  48 %  1014.2 hPa", true} };
    for (auto &x : d) { dev_info_t *o = &s_dv[s_dvn++]; memset(o, 0, sizeof *o); o->addr = x.a; o->kind = x.k; snprintf(o->name, sizeof o->name, "%s", x.n); snprintf(o->value, sizeof o->value, "%s", x.v); o->ok = x.ok; o->on = true; }
}
extern "C" int devices_get(dev_info_t *out, int max) { dv_init(); int n = s_dvn < max ? s_dvn : max; memcpy(out, s_dv, n * sizeof *out); return n; }
extern "C" uint32_t devices_version(void) { return s_dvv; }
extern "C" void devices_rescan(void) { sim_note("devices_rescan()"); s_dvv++; }
extern "C" void devices_set_on(uint8_t a, bool on) {
    for (int i = 0; i < s_dvn; i++) if (s_dv[i].addr == a) { s_dv[i].on = on; snprintf(s_dv[i].value, sizeof s_dv[i].value, "%s", on ? "61.3 F  48 %  1014.2 hPa" : "Off"); }
    s_dvv++; sim_note("devices_set_on(0x%02X, %d)", a, on);
}
extern "C" bool devices_weather(int32_t *t, int32_t *h, uint32_t *p) { *t = 1630; *h = 4800; *p = 101420; return true; }
static bool s_cmp;
extern "C" void hx_companion_enable(bool on) { s_cmp = on; sim_note("hx_companion_enable(%d)", on); }
extern "C" void hx_companion_status(hx_cmp_status_t *o) { o->on = s_cmp; o->app = s_cmp; o->rx = s_cmp ? 42 : 0; o->tx = s_cmp ? 57 : 0; }
extern "C" bool hw_touch_two(int *, int *, int *, int *) { return false; }

// ---------------- area.h ----------------
#include "area.h"
static bool s_ar_on = false;                 // off until a script turns it on (keeps other scripts' alerts unchanged)
extern "C" bool area_get(ar_snap_t *o) {
    if (!s_ar_on) return false;
    memset(o, 0, sizeof *o); o->lat = 38.6; o->lon = -121.5; o->updated = now_unix() - 240;
    o->al_ok = true; o->al_n = 2;
    snprintf(o->al[0].event, sizeof o->al[0].event, "Wind Advisory"); o->al[0].sev = AR_SEV_MODERATE; o->al[0].ends = now_unix() + 6 * 3600;
    snprintf(o->al[0].headline, sizeof o->al[0].headline, "Wind Advisory until 6:00PM PST by NWS Sacramento CA");
    snprintf(o->al[1].event, sizeof o->al[1].event, "Frost Advisory"); o->al[1].sev = AR_SEV_MINOR; o->al[1].ends = now_unix() + 30 * 3600;
    o->q_ok = true; o->q_n = 2;
    o->q[0] = { 2.3f, 38.83f, -122.78f, 112, "5 km WNW of Cobb, CA", now_unix() - 3600 };
    o->q[1] = { 4.1f, 39.24f, -120.18f, 132, "10 km S of Truckee, CA", now_unix() - 7200 };
    o->f_ok = true; o->f_n = 1; o->f[0] = { 4200, 39.0f, -120.5f, 96, 35, "Ridge Fire", now_unix() - 86400 };
    o->kp_ok = true; o->kp = 1.3f; o->kp_max24 = 3.7f;
    o->hf_ok = true; o->sfi = 89; o->ssn = 30; o->a_idx = 7; o->k_idx = 1; strcpy(o->xray, "B2.8"); strcpy(o->geomag, "VR QUIET"); strcpy(o->noise, "S0-S1");
    { const uint8_t d[4] = {2, 2, 1, 1}, n[4] = {3, 2, 1, 1}; memcpy(o->day, d, 4); memcpy(o->night, n, 4); }
    return true;
}
extern "C" void area_get_status(ar_status_t *o) { memset(o, 0, sizeof *o); o->on = s_ar_on; o->wifi = true; o->version = s_ar_on ? 1 : 2; snprintf(o->where, sizeof o->where, "your GPS"); }
extern "C" uint32_t area_version(void) { return s_ar_on ? 1 : 2; }
extern "C" int area_refresh(void) { sim_note("area_refresh()"); return s_ar_on ? 0 : -1; }
extern "C" void area_set_on(bool on) { s_ar_on = on; sim_note("area_set_on(%d)", on); }

// ---- device updates (upd.cpp): a release one version ahead ----
#include "upd.h"
static upd_status_t s_upd;
extern "C" void upd_get(upd_status_t *o) { *o = s_upd; }
extern "C" bool upd_check(void) {
    memset(&s_upd, 0, sizeof s_upd); s_upd.state = UPD_FOUND; strcpy(s_upd.latest, "0.4.30-alpha"); strcpy(s_upd.date, "2026-12-18");
    s_upd.pre = true; s_upd.newer = true; s_upd.size = 4540000; strcpy(s_upd.msg, "A different version is available"); return true;
}
extern "C" bool upd_download(void) { s_upd.state = UPD_READY; strcpy(s_upd.msg, "Downloaded and checked. Tap Install to finish."); return true; }

// your position: the simulated GPS, else a saved last fix in Orangevale
extern "C" bool area_my_pos(double *la, double *lo, bool *live) {
    hx_status_t st; hx_get_status(&st);
    if (st.gps_fix) { *la = st.lat; *lo = st.lon; if (live) *live = true; return true; }
    *la = 38.6785; *lo = -121.2258; if (live) *live = false; return true;
}

// ---------------- Mesh Time Machine: 7 days of made-up flood packets over the sim's located repeaters ----------
#include "tm.h"
static tm_rec_t *s_tmr; static int s_tmn;
static void tm_make(void) {
    if (s_tmr || !g_knobs.clock_set) return;
    int rp[64], nr = 0;
    for (int i = 0; i < NFC && nr < 64; i++) if (s_c[i].type == 2 && s_c[i].lat && i != 11 && i != 3) rp[nr++] = i;
    uint32_t now = now_unix(), t0 = now - 7 * 86400u;
    s_tmr = (tm_rec_t *)calloc(20000, sizeof(tm_rec_t));
    uint32_t r = 12345;
    for (uint32_t t = t0; t < now && s_tmn < 20000 && nr; ) {
        r = r * 1103515245u + 12345u;
        int hr = (int)((t / 3600) % 24); uint32_t gap = (hr >= 7 && hr <= 22 ? 40 : 160) + (r >> 20) % 60;   // busier by day
        t += gap;
        tm_rec_t *p = &s_tmr[s_tmn++]; memset(p, 0, sizeof *p);
        p->t = t; p->rssi = (int8_t)(-70 - (int)((r >> 8) % 45)); p->snr4 = (int8_t)(((r >> 4) % 60) - 20); p->ptype = 4; p->route = 1;
        p->hash_size = 2; p->hops = (uint8_t)(1 + (r >> 12) % 3); p->len = 90;
        for (int h = 0; h < p->hops; h++) { const hx_contact_t *c = &s_c[rp[(r >> (h * 5)) % nr]]; memcpy(p->path + h * 2, c->pub, 2); }
        p->path_len = (uint8_t)(p->hops * 2);
    }
}
extern "C" int tm_get(uint32_t t0, uint32_t t1, tm_rec_t *out, int max, bool *loading) {
    if (loading) *loading = false;
    tm_make(); int n = 0;
    for (int i = 0; i < s_tmn && n < max; i++) if (s_tmr[i].t > t0 && s_tmr[i].t <= t1) out[n++] = s_tmr[i];
    return n;
}
extern "C" void tm_hist(uint32_t t_end, int nbins, uint32_t bin_s, uint16_t *out) {
    tm_make(); memset(out, 0, sizeof(uint16_t) * nbins);
    long start = (long)(t_end / 600) * 600 + 600 - (long)nbins * bin_s;
    for (int i = 0; i < s_tmn; i++) { long k = ((long)s_tmr[i].t - start) / (long)bin_s; if ((long)s_tmr[i].t >= start && k < nbins && out[k] < 65535) out[k]++; }
}
extern "C" void tm_get_status(tm_status_t *o) {
    tm_make(); memset(o, 0, sizeof *o);
    o->sd = true; o->loaded = true; o->total = (uint32_t)s_tmn;
    if (s_tmn) { o->oldest = s_tmr[0].t; o->newest = s_tmr[s_tmn - 1].t; o->ram_oldest = o->oldest; }
}

// ---------------- settings backup (simulated: passphrase "correct horse" unlocks) ----------------
#include "backup.h"
static bk_status_t s_bk;
extern "C" bool bk_save(const char *pass) {
    if (strlen(pass) < BK_PASS_MIN) { s_bk.state = BKS_FAIL; snprintf(s_bk.msg, sizeof s_bk.msg, "Use a passphrase of 8 to 64 characters."); return false; }
    s_bk.state = BKS_SAVED; snprintf(s_bk.file, sizeof s_bk.file, "hoptics-backup-20261218-0930.hxb");
    snprintf(s_bk.msg, sizeof s_bk.msg, "Saved %s (212 settings). Download it from the web dashboard's SD card list.", s_bk.file); sim_note("bk_save"); return true;
}
extern "C" bool bk_open_file(const char *name, const char *pass) {
    snprintf(s_bk.file, sizeof s_bk.file, "%s", name);
    if (strcmp(pass, "correct horse")) { s_bk.state = BKS_FAIL; snprintf(s_bk.msg, sizeof s_bk.msg, "Wrong passphrase, or the file was changed or damaged. Nothing was restored."); return true; }
    s_bk.state = BKS_READY; snprintf(s_bk.msg, sizeof s_bk.msg, "Backup unlocked and checked.");
    s_bk.info.created = now_unix() - 86400 * 3; snprintf(s_bk.info.fw, sizeof s_bk.info.fw, "0.4.25-alpha"); s_bk.info.count = 212; return true;
}
extern "C" bool bk_apply(void) { sim_note("bk_apply"); s_bk.state = BKS_BUSY; snprintf(s_bk.msg, sizeof s_bk.msg, "Restarting to restore..."); return true; }
extern "C" void bk_cancel(void) { if (s_bk.state != BKS_BUSY) memset(&s_bk, 0, sizeof s_bk); }
extern "C" void bk_get_status(bk_status_t *o) { *o = s_bk; }
extern "C" int bk_list(char names[][52], int max) {
    static const char *N[] = {"hoptics-backup-20261218-0930.hxb", "hoptics-backup-20261201-2114.hxb", "hoptics-backup-20261115-0802.hxb"};
    int n = 0; for (int i = 0; i < 3 && n < max; i++) snprintf(names[n++], 52, "%s", N[i]); return n;
}
extern "C" void diag_ui_alive(void) {}
