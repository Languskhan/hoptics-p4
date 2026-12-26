// Hoptics P4 node engine: MeshCore BaseChatMesh on its own task (core 1).
// The UI never touches MeshCore directly: it sends commands through a queue and reads a locked snapshot.
#pragma once
#include "block_fmt.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "radio_presets.h"

#define HX_NAME_MAX 32
#define HX_CONTACTS_MAX 350
#define HX_TEXT_MAX 160          // MeshCore text payload limit is below this
#define HX_MSG_HIST 256
#define HX_PKT_HIST 64
#define HX_UI_CONTACTS 350
#define HX_UI_CHANNELS 8

enum hx_msg_kind { HX_MSG_DM = 0, HX_MSG_CHAN = 1 };
enum hx_msg_state { HX_ST_RECV = 0, HX_ST_SENDING, HX_ST_SENT, HX_ST_ACKED, HX_ST_FAILED };

typedef struct {
    uint32_t t_ms;
    uint16_t len;
    uint8_t route, ptype, hops, hash_size;
    bool tx;
    float rssi, snr;
    char via[9];
    // ==== [B] packet paths ====
    uint8_t path_len;            // bytes stored in path[] (<= sizeof path; hops * hash_size may be more: cut)
    uint8_t path[24];            // path hashes as received (flood: repeaters in order; direct: route still ahead)
    // ==== [/B] ====
    uint8_t hash[8];             // [RX] MeshCore packet hash (CoreScope's "hash", 16 hex): the key to follow it in Reach
} hx_pkt_t;

typedef struct {
    uint32_t id;                 // increasing, for the UI to see what is new
    uint32_t t;                  // our clock (unix time)
    uint8_t kind, state, hops;
    bool outgoing;
    int8_t chan;                 // channel index for HX_MSG_CHAN
    uint8_t peer[6];             // contact pubkey prefix for HX_MSG_DM
    float snr;
    uint32_t ack;                // expected ACK for our DMs
    char from[HX_NAME_MAX];
    char text[HX_TEXT_MAX];
    // ==== [B] reach, heard-by, resend ====
    hx_pkt_t pk;                 // the radio packet: received (path, RSSI, SNR, size) or our own send (size, route; tx=true)
    uint8_t heard;               // our flood send: times we heard repeaters pass it on (first 30 s)
    uint8_t heard_n;             // ...distinct repeaters among them (up to HX_HEARD_TRACK)
    uint8_t heard_by[4][2];      // first 4 of those repeaters' 2-byte path hashes
    uint8_t tries;               // 0 = first send, n = n-th resend by the user
    bool resent;                 // the user sent this text again (the new message carries on)
    uint32_t resend_ms;          // ms clock of the last resend from/into this message (rate limit), 0 = never
    uint32_t ack_due_ms;         // our DM: ms clock when we stop waiting for its ACK and mark it failed (0 = not waiting)
    // ==== [/B] ====
} hx_msg_t;

typedef struct {
    uint8_t pub[6];
    char name[HX_NAME_MAX];
    uint8_t type, path_len;      // path_len = hops of the stored route, 0xFF = flood
    uint32_t last_heard;
    int32_t lat, lon;            // 1e-6 degrees, 0 if none
    uint32_t heard_bits, heard_hour;   // [C] last 24 h: bit i = heard (advert, or relaying a flood) i hours before heard_hour (unix hours)
} hx_contact_t;


typedef struct {
    char name[HX_NAME_MAX];
    char pub_hex[17];            // first 8 bytes of our public key
    bool radio_ok, named;
    float freq, bw; uint8_t sf, cr; int8_t tx_power; uint8_t path_hash;
    uint8_t preset;              // index into HX_PRESETS (radio_presets.h), or HX_PRESET_CUSTOM
    uint32_t rx, tx, rx_err, airtime_ms, uptime_s;
    uint32_t rx_err_weak, rx_err_strong;   // receive errors split by SNR (weak = far node at the edge of range)
    int16_t noise_floor;
    // GPS
    bool gps_fix; double lat, lon; uint8_t sats; float hdop;
    bool gps_data;       // NMEA sentences arriving from the GPS (false = unplugged, wrong wiring or no power)
    uint8_t gps_view;    // satellites in view (from GSV); 'sats' counts only those used in a fix
    uint32_t clock;              // unix time
    bool clock_set;
    // ==== [A] rolling airtime ====
    uint32_t airtime_1h_ms;      // our transmit airtime in the last hour (60 one-minute slots)
    uint32_t window_s;           // seconds that covers (<= 3600; less in the first hour): % = airtime_1h_ms / (window_s * 10)
    uint32_t chan_busy_ms;       // channel busy in the last minute: our TX + packets we decoded (MeshCore's time-on-air estimate)
    uint32_t chan_window_ms;     // ms that covers (<= 60000): % = chan_busy_ms * 100 / chan_window_ms
    // ==== [/A] ====
} hx_status_t;

#ifdef __cplusplus
extern "C" {
#endif
// Start the radio + mesh task. Returns false if the SX1262 did not answer.
bool hx_node_start(void);
// Radio settings (radio_presets.h). hx_radio_set checks them, then the mesh task retunes in place (no restart)
// within ~10 s and saves them. false: not accepted, err says why in one sentence.
void hx_radio_get(hx_radio_cfg_t *out);
bool hx_radio_set(const hx_radio_cfg_t *c, char *err, size_t n);
uint32_t hx_radio_seq(void);     // changes when new settings are in use
bool hx_radio_chosen(void);
void hx_node_set_time_rtc(uint32_t t);   // from the clock chip at start (ignored once GPS or internet time set it)
bool hx_node_time_trusted(void);        // GPS or internet time has set the clock
// MeshCore companion protocol on the UART 5V IN port (J10). Off until the owner turns it on (saved).
typedef struct { bool on, app; uint32_t rx, tx; } hx_cmp_status_t;   // app: a client said hello since the port opened
void hx_companion_enable(bool on);
void hx_companion_status(hx_cmp_status_t *out);      // false until someone picks settings (first start: the SMF default is in use)

// Commands (safe from any task). Text is copied; length is clamped.
void hx_cmd_advert(bool flood);
// Adverts are limited on the mesh task: nothing for 60 s after a flood advert, or 10 s after a zero-hop one, whichever
// was sent last; the wait covers both kinds (a request inside it is dropped). The same rule as Hoptics Scope.
// ms still to wait (0 = may send now), so the UI can say "wait N s". The argument is kept for the callers; it no
// longer changes the answer.
#define HX_ADV_FLOOD_GAP_MS 60000u
#define HX_ADV_ZH_GAP_MS 10000u
uint32_t hx_advert_wait_ms(bool flood);
// Blocked senders (block_fmt.h): their messages are dropped before the history (screen, chime, web page). A direct
// chat blocks by key and name, a channel sender by name. The Chasqui team channel (hx_block_exempt_chan) is never
// filtered. The companion app still gets everything. Saved in NVS; any task.
void hx_block_get(hx_block_list_t *out);
bool hx_block_sender(const char *name, const uint8_t *key6);   // key6 may be NULL (a channel sender); false: nothing to block by
bool hx_unblock(int i);
void hx_block_exempt_chan(int chan);                           // -1: none
// Put our GPS position in adverts? Off by default: an advert's position is public (and LetsMesh maps it).
// Saved in NVS ("hxnode"/"sharepos"); read by the mesh task each time it builds an advert.
void hx_set_share_pos(bool on);
bool hx_get_share_pos(void);
void hx_cmd_set_name(const char *name);
// Chat sends return false if the mesh task's command queue was full (nothing queued: keep the text and say so).
bool hx_cmd_send_chan(int chan, const char *text);
bool hx_cmd_send_dm(const uint8_t pub6[6], const char *text);
void hx_cmd_add_hashtag(const char *tag);     // "#test" -> channel keyed by the tag, MeshCore style
bool hx_cmd_add_private(const char *name, const uint8_t key[16]);   // private channel with this 128-bit key (replaces the key if the name exists)
bool hx_cmd_remove_channel(const char *name);                       // empties that channel's slot (saved)
// A new key pair (path code no contact uses), saved for the next start. false: queue full. Restart only once the state is SAVED.
enum { HX_NEWID_IDLE = 0, HX_NEWID_BUSY, HX_NEWID_SAVED, HX_NEWID_FAILED };
bool hx_cmd_new_id(void);
int  hx_new_id_state(void);
void hx_cmd_save_now(void);
void hx_node_pubkey(uint8_t out[32]);
void hx_node_sign(const uint8_t *msg, int len, uint8_t sig[64]);   // Ed25519 with the node key (key never leaves)                  // flush contacts/channels to NVS now (before a restart)

// Position/time from GPS (called by the GPS task).
void hx_node_set_position(bool fix, double lat, double lon, uint8_t sats, float hdop);
void hx_node_set_gps_link(bool data, uint8_t in_view);
void hx_node_set_time_ntp(uint32_t t);                   // internet time (sanity-checked, GPS wins)   // GPS task: data flowing? satellites in view
void hx_node_set_time(uint32_t unix_time);

// Snapshot reads for the UI. Each copies under the lock and returns quickly.
void hx_get_status(hx_status_t *out);
int  hx_get_contacts(hx_contact_t *out, int max);            // newest first
int  hx_get_channels(char names[][HX_NAME_MAX], int max);
int  hx_get_messages(hx_msg_t *out, int max, uint32_t since_id); // oldest first
int  hx_get_packets(hx_pkt_t *out, int max);                  // newest first
uint32_t hx_change_counter(void);                             // bumps on any change
uint32_t hx_msgs_version(void);                               // bumps only when a message is added or its state changes (heard-by: hx_heard_version)
uint32_t hx_contacts_version(void);                           // bumps only when contacts change

// Fleet watch: the mesh task looks for these devices' path hashes anywhere in every packet's path (2- and
// 3-byte hashes only; 1-byte hashes match too many nodes). A hit means the device relayed that packet.
#define HX_WATCH_MAX 16
void hx_set_watch(const uint8_t pub6[][6], int n);
void hx_get_watch_seen(const uint8_t pub6[][6], int n, uint32_t *seen);   // clock time last seen relaying, 0 = not since boot
// ==== [B] resend + heard-by ====
#define HX_HEARD_WINDOW_MS 30000     // count repeats of our flood sends for this long
#define HX_HEARD_TRACK 8             // at most this many sends tracked at once / distinct repeaters per send
#define HX_RESEND_GAP_MS 10000       // at most one user resend per message per 10 s
// Send one of our own messages again as a new message (new timestamp, so a new ACK). User-initiated only.
// reset_path: DMs only, forget the stored route first so MeshCore floods. The mesh task re-checks everything.
bool hx_cmd_resend(uint32_t msg_id, bool reset_path);       // false: command queue full, nothing queued
// Chat sends (channel, DM, resend) are limited on the mesh task: 1 s apart, at most 10 a minute. A send over the
// limit is kept in the history as failed. The UI can ask first and say "Slow down: N s" (0 = may send now).
uint32_t hx_chat_wait_ms(void);
// Heard-by counts change in bursts, so they have their own version (hx_msgs_version does not bump for them) and a
// small getter: the newest 'max' outgoing messages with heard > 0, newest first. max >= HX_HEARD_TRACK covers every
// message still being counted. The UI patches its own copy in place instead of re-copying the whole history.
typedef struct { uint32_t id; uint8_t heard, heard_n; uint8_t heard_by[4][2]; } hx_heard_t;
uint32_t hx_heard_version(void);
int hx_get_heard(hx_heard_t *out, int max);

// TRACE: a direct-routed probe; each repeater on the path adds the SNR it heard the probe at (x4). The path is
// listed from us outwards and must end at a repeater that can hear us (send path + reverse for a round trip).
// One trace at a time, at most one per 15 s, user-initiated only. 1- or 2-byte path codes (TRACE can't carry 3).
#define HX_TRACE_MAX 24              // path entries
#define HX_TRACE_GAP_MS 15000
enum hx_trace_state { HX_TR_IDLE = 0, HX_TR_WAIT, HX_TR_DONE, HX_TR_TIMEOUT, HX_TR_NOROUTE, HX_TR_FAILED };
typedef struct {
    uint32_t seq;                    // changes whenever anything below changes
    uint8_t state, hs, n;            // hs = bytes per code, n = codes in path
    uint8_t path[HX_TRACE_MAX * 2];
    uint8_t snr_n;                   // SNRs received: snr4[i] = what hop i heard (i < n), snr4[n] = what we heard
    int8_t snr4[HX_TRACE_MAX + 1];
    uint32_t t_start_ms, timeout_ms, rtt_ms;   // ms clock of the last real send, how long we wait, reply time
} hx_trace_t;
void hx_cmd_trace(const uint8_t *path, int n, int hs);
void hx_cmd_trace_contact(const uint8_t pub6[6]);   // its stored route (+ itself if a repeater), there and back
void hx_get_trace(hx_trace_t *out);

// DISCOVER: one zero-hop "who hears me?" request; repeaters in range answer with the SNR they heard us at.
// At most one per 60 s; answers accepted for 20 s. Answers are not authenticated (claims, like adverts).
#define HX_DISC_MAX 16
#define HX_DISC_GAP_MS 60000
#define HX_DISC_WINDOW_MS 20000
typedef struct { uint8_t pre[8]; int8_t their4, our4; uint32_t t_ms; } hx_disc_t;   // their4: their SNR of us x4
typedef struct { uint32_t seq, t_sent_ms; uint8_t n; bool sent; hx_disc_t r[HX_DISC_MAX]; } hx_disc_res_t;
void hx_cmd_discover(void);
void hx_get_discover(hx_disc_res_t *out);
// ==== [/B] ====
#ifdef __cplusplus
}
#endif

// ==== [C] heard history helpers (pure, also used by the host tests) ====
// Re-align a 24-bit hourly bitmap kept for 'from_hour' to 'to_hour' (unix time / 3600). Bit 0 = that hour.
static inline uint32_t hx_heard_shift(uint32_t bits, uint32_t from_hour, uint32_t to_hour) {
    if (to_hour >= from_hour) { uint32_t d = to_hour - from_hour; return d >= 24 ? 0 : (bits << d) & 0xFFFFFFu; }
    uint32_t d = from_hour - to_hour; return d >= 24 ? 0 : (bits >> d) & 0xFFFFFFu;   // clock stepped back
}
// Bitmap for "now" (bit 0 = this hour, bit 23 = 23 hours ago). 0 when the clock is not set.
static inline uint32_t hx_heard_now(const hx_contact_t *c, bool clock_set, uint32_t now) {
    return clock_set ? hx_heard_shift(c->heard_bits, c->heard_hour, now / 3600u) : 0;
}
// ==== [/C] ====
