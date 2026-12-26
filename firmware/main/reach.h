// Reach: where this console's packets go. Shared contract between
//   reach_net.cpp   server side: CoreScope requests, run on the Region feed's own task (never a second TLS connection)
//   node.cpp        this console's own side: the sent log (own packets + repeaters heard passing them on)
//   reach_calc.h    pure maths and the Test verdict (host-tested)
//   ui_reachpg.cpp  the Reach page (five tabs)
// Everything from the air or the server is untrusted: names are cleaned (rg_text), codes and keys are hex-checked,
// every count is capped. Every distance and count shown is "at least this much". A short path code that more than
// one repeater uses is a guess and is shown as one.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define RX_NAME_MAX   32       // bytes incl. NUL (UTF-8 safe cut, rg_text)
#define RX_KEY_HEX    64       // full public key as hex (CoreScope's node id)
#define RX_HOPS_MAX   32       // distinct path codes kept per packet (more: cut, 'cut' set)
#define RX_CAND_MAX   3        // places kept for a code more than one repeater uses
#define RX_REPORTS_MAX 24      // observer reports kept per packet (more: cut, 'cut' set)
#define RX_RPATH_MAX  16       // hops kept per report
#define RX_LINKS_MAX  24       // links kept for Who hears you (more: 'more' counts the rest)
#define RX_FIND_MAX   12       // nodes kept from a name search
#define RX_ADV_MAX    25       // newest advert hashes kept for a node
#define RX_SENT_MAX   24       // sent log entries (newest kept)
#define RX_BY_MAX     8        // repeaters kept per sent packet

// ---------------- server results (reach_net.cpp fills, UI reads a copy) ----------------
typedef struct { char name[RX_NAME_MAX]; float lat, lon; bool placed; char key[13]; } rx_place_t;   // key: 12 hex, upper
typedef struct {
    uint8_t code[3], hs;       // the path code as heard (hs = 1..3 bytes)
    uint8_t nc;                // places the server offered (0 = unknown code); only the first RX_CAND_MAX kept
    bool sure;                 // exactly one repeater uses this code (server said unique) -> not a guess
    rx_place_t c[RX_CAND_MAX];
} rx_hop_t;
typedef struct {
    char name[RX_NAME_MAX]; char key[13];    // the observer
    float lat, lon; bool placed;             // its place if the Region snapshot knows it
    float snr; bool has_snr;
    uint8_t np; uint8_t p[RX_RPATH_MAX];     // the route it heard: indexes into rx_follow_t.hop, origin first
} rx_report_t;
typedef struct {
    uint8_t hash[8];           // MeshCore packet hash (CoreScope "hash", 16 hex)
    int8_t ptype;              // payload type, -1 unknown
    bool flood;                // only a flood's path names the repeaters that carried it
    char when[24];             // server's first_seen, cleaned text
    bool has_origin; rx_place_t origin;      // adverts: the sender
    uint8_t nh, nr; bool cut;
    rx_hop_t hop[RX_HOPS_MAX];
    rx_report_t r[RX_REPORTS_MAX];
} rx_follow_t;
typedef struct { char name[RX_NAME_MAX]; char key[13]; uint32_t we, they; float lat, lon; bool placed; bool obs; } rx_link_t;
typedef struct { char name[RX_NAME_MAX]; uint32_t n; float snr; bool has_snr; } rx_direct_t;
typedef struct {
    uint8_t days, n, nd; uint16_t more; bool partial;
    bool known;                              // the server can tell this node's path code apart (reliable_tokens)
    rx_link_t l[RX_LINKS_MAX];               // we = times we heard them, they = times they heard us; busiest first
    rx_direct_t d[8];                        // observers that heard the node directly
} rx_links_t;
typedef struct { char key[RX_KEY_HEX + 1]; char name[RX_NAME_MAX]; char role[12]; float lat, lon; bool placed; char last[24]; } rx_node_t;

enum { RX_Q_NONE = 0, RX_Q_PACKET, RX_Q_LINKS, RX_Q_FIND, RX_Q_ADVERTS };
enum { RX_ST_IDLE = 0, RX_ST_BUSY, RX_ST_DONE, RX_ST_ERROR, RX_ST_NOSERVER, RX_ST_NOWIFI, RX_ST_CLOSED };
typedef struct {
    uint32_t seq;              // bumps whenever anything below changes
    uint8_t kind, state;       // RX_Q_*, RX_ST_*
    char err[72];              // plain words when state is ERROR
    uint32_t wait_s;           // back-off: seconds before the next request is allowed (0 = now)
    char host[64];             // the server asked (for the "from host" line); "" when none set
    rx_follow_t pk;            // RX_Q_PACKET
    rx_links_t links;          // RX_Q_LINKS
    uint8_t nn; rx_node_t nodes[RX_FIND_MAX];   // RX_Q_FIND
    uint8_t nadv; uint8_t adv[RX_ADV_MAX][8];   // RX_Q_ADVERTS, newest first
} rx_result_t;                 // ~14 KB: callers keep it in PSRAM, only while the Reach page is open

#ifdef __cplusplus
extern "C" {
#endif
// Server side. Nothing is fetched unless the Reach page is open AND a server is set on the Region page.
// One request at a time on the Region task's HTTPS client; a new ask replaces a queued one. Back-off after failures.
void reach_set_open(bool on);                       // page shown/hidden; hiding drops any queued request
bool reach_ask_packet(const uint8_t hash[8]);       // false: closed, no server or busy-waiting (see reach_get)
bool reach_ask_links(const char *key_hex64);
bool reach_ask_find(const char *q);                 // 2..31 printable chars
bool reach_ask_adverts(const char *key_hex64);
uint32_t reach_seq(void);
bool reach_get(rx_result_t *out);                   // copy of the newest state/result; false if not running
#ifdef __cplusplus
}
#endif

// The web dashboard's lookups: one path (reach_path.h builds it) on the Region page's server, run on the Region task like
// every other. reach_web_ask: its number, or 0 with why. reach_web_take: 0 still running, 1 done (*body is the caller's
// to free, in PSRAM, NUL after its len bytes), -1 failed with why ("not found": the server doesn't have it).
#ifdef __cplusplus
extern "C" {
#endif
uint32_t reach_web_ask(const char *path, char *err, size_t en);
int reach_web_take(uint32_t id, char **body, size_t *len, char *err, size_t en);
#ifdef __cplusplus
}
#endif

// ---------------- Verified mark (Settings > Options): how many observers heard a message you sent ----------------
// The chat gives the hash of each message sent in the last 15 minutes; the Region task asks the same server for that
// packet's reports, five times at most, never while the Reach page is using it. Off, or no server: nothing is asked.
#define RX_VFY_MAX 24
#define RX_VFY_WINDOW_MS 900000u
#ifdef __cplusplus
extern "C" {
#endif
void reach_verify_track(const uint8_t hash[8], uint32_t age_ms, int need);   // again for the same hash: nothing new
void reach_verify_mine(const uint8_t (*keys)[6], int n);           // your own nodes don't count
int reach_verify_count(const uint8_t hash[8]);                     // observers so far; 0 none or not tracked
uint32_t reach_verify_version(void);
#ifdef __cplusplus
}
#endif

// ---------------- this console's sent log (node.cpp fills) ----------------
// A repeater that picked our packet up straight from us (the first code of a repeat we heard): its path code (hs = 1
// or 2 bytes are real; a 1-byte code is shared by many repeaters, so it is a guess), and the best SNR x4 we heard it
// at directly (-128: only heard further on).
typedef struct { uint8_t code[2]; int8_t snr4; uint8_t hs; } rx_by_t;
typedef struct {
    uint32_t id;               // increasing
    uint32_t t;                // unix time (0 = clock unknown), t_ms = our ms clock at send
    uint32_t t_ms;
    uint8_t ptype, route;      // MeshCore payload type and route type
    uint8_t hash[8];           // MeshCore packet hash: the key to follow it on the server
    uint8_t heard, n_by;       // repeats heard (first 30 s), distinct repeaters that picked it up (<= RX_BY_MAX)
    rx_by_t by[RX_BY_MAX];
    char what[24];             // "Advert (flood)", "#test", "DM to Bluffs" ... cleaned text
} rx_sent_t;
#ifdef __cplusplus
extern "C" {
#endif
uint32_t hx_sent_version(void);
int hx_get_sent(rx_sent_t *out, int max);            // newest first
#ifdef __cplusplus
}
#endif

// ---------------- Test a node: the last test of each node, kept across restarts (reach_store.cpp) ----------------
// One record per node (key prefix), newest first, at most RX_TESTS_MAX (the oldest goes). Saved in NVS as one checked
// blob ("hxreach"/"tests", reach_calc.h rx_tests_pack). Compare BEFORE saving: a save replaces that node's record.
#define RX_TESTS_MAX  8
#define RX_TREC_ASKED 0x01     // rx_test_rec_t.flags
#define RX_NOTE_MAX   40       // "what did you change" note, bytes incl. NUL: printable ASCII only (rx_note_clean)
typedef struct {
    uint8_t key[6];            // the node's public key prefix
    char name[RX_NAME_MAX];    // cleaned
    uint32_t t;                // unix time of the test (0 = clock unknown)
    uint16_t direct, repeats, observers;     // testLine numbers
    int32_t km_m;              // farthest, metres; -1 = unknown (no location)
    uint8_t flags;             // RX_TREC_ASKED: the test asked the server (else only this console listened)
    char note[RX_NOTE_MAX];    // what the owner changed after this test ("" none): shown when the next test compares with it
} rx_test_rec_t;
#ifdef __cplusplus
extern "C" {
#endif
bool reach_test_last(const uint8_t key6[6], rx_test_rec_t *out);   // false: never tested
bool reach_test_save(const rx_test_rec_t *r);                       // false: bad record or NVS write failed (kept in RAM)
bool reach_test_note(const uint8_t key6[6], const char *note);      // note on the node's newest test (cleaned, cut); false: never tested or write failed
#ifdef __cplusplus
}
#endif
