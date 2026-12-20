// Field test: a walk/drive coverage test against one repeater. Every interval the mesh task sends a TRACE to the
// target (SNR both ways on our first hop) and/or a zero-hop "who hears me" request, and records the result with
// the GPS position. Samples live in a PSRAM ring (newest 2000) and are appended to a CSV file on the SD card.
// Nothing transmits without the user starting a session; the mesh task enforces the interval floor, the existing
// trace/discover rate limits and a 1 % airtime cap over any 10 minutes. Positions never leave the device unless
// the owner downloads the CSV from the signed-in dashboard; nothing about a session goes into adverts.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define FT_MAX_SAMPLES 2000
#define FT_MIN_INTERVAL_S 30
#define FT_DEF_INTERVAL_S 60
#define FT_DEF_DURATION_S (30 * 60)
#define FT_MAX_DURATION_S (4 * 3600)
#define FT_MIN_DURATION_S (5 * 60)
#define FT_AIR_WINDOW_MS 600000u          // rolling window for the airtime cap
#define FT_AIR_BUDGET_MS 6000u            // 1 % of the window
#define FT_DISC_COLLECT_MS 15000u         // how long one sample listens for "who hears me" answers
#define FT_HEARD_MAX 6                    // repeaters kept per sample (the count goes on past this)
#define FT_NAME_MAX 32
#define FT_DIR "/sd/fieldtest"

enum { FT_T_TRACE = 1, FT_T_HEARD = 2 };                                       // test bits
enum { FT_IDLE = 0, FT_RUN, FT_PAUSED, FT_DONE };                              // session state
// why the next ping waits: RATE = the once-a-minute "who hears me" limit; MANUAL = a Trace or Nearby request made
// by hand is using the radio (the session waits for it, then carries on)
enum { FT_W_NONE = 0, FT_W_GPS, FT_W_AIR, FT_W_RATE, FT_W_MANUAL };
enum { FT_END_NONE = 0, FT_END_USER, FT_END_TIME, FT_END_RADIO, FT_END_FULL };   // why it stopped
enum { FT_TR_NONE = 0, FT_TR_OK, FT_TR_NOREPLY, FT_TR_NOROUTE, FT_TR_NOTSENT };  // trace result per sample
enum { FT_SD_OFF = 0, FT_SD_OK, FT_SD_NOCARD, FT_SD_ERR, FT_SD_FULL };        // CSV logging state

typedef struct {
    uint32_t idx;                 // sample number, 1-based
    uint32_t t;                   // unix time (0 = clock not set)
    uint32_t el_s;                // seconds since the session started
    int32_t lat, lon;             // 1e-6 degrees (fix != 0)
    int16_t alt_m;                // INT16_MIN = unknown
    uint8_t hdop10, sats, fix;    // HDOP x10 (255 = unknown)
    uint8_t tests;                // FT_T_* actually sent for this sample
    uint8_t trace;                // FT_TR_*
    uint8_t hops;                 // hops to the target on the traced route
    int8_t up4, down4;            // trace: SNR x4 the first repeater heard us at / we heard it at (FT_TR_OK)
    int16_t rssi;                 // dBm of the trace reply, INT16_MIN = unknown
    uint16_t rtt_ms;
    uint8_t heard_total;          // repeaters that answered "who hears me" (0xFF = not asked this time)
    uint8_t heard_n;              // ...kept below
    uint8_t heard[FT_HEARD_MAX][2];   // their 2-byte path hash
    int8_t heard_up4[FT_HEARD_MAX];   // their SNR of us x4
    int8_t heard_dn4[FT_HEARD_MAX];   // our SNR of them x4
    uint8_t ok;                   // got any reply (trace answered, or a repeater heard us)
} ft_sample_t;

typedef struct {
    uint8_t pub[6];               // target repeater (key prefix)
    char name[FT_NAME_MAX];
    uint8_t tests;                // FT_T_* bits (at least one)
    uint16_t interval_s;          // 30, 60, 120 or 300
    uint32_t max_s;               // auto-stop after this long (5 min .. 4 h)
    bool gps_pause;               // hold pings while GPS has no fix
} ft_cfg_t;

typedef struct {
    uint32_t seq;                 // bumps on every change below
    uint32_t gen;                 // session number (changes when a new session starts)
    uint8_t state, wait, end, sd;
    ft_cfg_t cfg;
    uint32_t n, ok, skipped_air;  // samples recorded, with a reply, pings skipped for the airtime cap
    uint32_t el_s;                // seconds since start (frozen at the end)
    uint32_t next_s;              // seconds until the next ping (0 = due / waiting)
    uint32_t air_ms;              // our field-test airtime in the last 10 minutes
    bool have_start; int32_t lat0, lon0;   // first fixed position of the session
    float dist_mi, max_mi_ok;     // last sample's distance from the start; farthest one that got a reply
    char file[40];                // CSV name on the SD card ("" if not saved)
    uint32_t written;             // samples written to the CSV
    ft_sample_t last;             // newest sample (idx 0 = none yet)
} ft_status_t;

typedef struct { char name[40]; uint32_t size; } ft_file_t;

#ifdef __cplusplus
extern "C" {
#endif
// UI side: requests only (the mesh task validates and acts on them).
void ft_start(const ft_cfg_t *cfg);
void ft_pause(bool pause);
void ft_stop(void);
void ft_get_status(ft_status_t *out);
// True while a session is running or paused (cheap; for the manual Trace / Nearby pop-ups to say so).
bool ft_active(void);
// Copy samples with idx > since, oldest first (at most max). Returns the count.
int ft_get_samples(ft_sample_t *out, int max, uint32_t since);
// Saved sessions on the SD card, newest first. Returns the count (0 if no card).
int ft_list_files(ft_file_t *out, int max);
// Mesh task: called every loop. GPS task: altitude from GGA (NAN = unknown).
void ft_mesh_poll(void);
void ft_set_alt(float alt_m);
#ifdef __cplusplus
}
#endif
