// Mesh Time Machine: every packet this console hears or sends, with its path, kept for replay.
// Last ~24 h in PSRAM for fast scrubbing; all of it appended to SD once a minute, one file per UTC day,
// 7 days kept. Only records once the clock is set. Recording never transmits anything.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "tm_fmt.h"
#include "node.h"

#ifdef __cplusplus
extern "C" {
#endif
#define TM_DAYS 7

typedef struct {
    bool sd;                     // the day files are being written
    bool loaded;                 // history from SD read in after the clock was set
    uint32_t oldest, newest;     // unix time of the oldest and newest packet kept (0 = none)
    uint32_t ram_oldest;         // oldest packet in memory (older ones come from SD)
    uint32_t total;              // packets kept in the last 7 days
} tm_status_t;

void tm_start(void);
void tm_add(const hx_pkt_t *p, uint32_t unix_time);          // mesh task; never blocks (drops if busy)
// Packets with t0 < t <= t1, oldest first. Older than memory: from that day's SD file; if it is still being read,
// returns 0 and sets *loading (ask again shortly).
int  tm_get(uint32_t t0, uint32_t t1, tm_rec_t *out, int max, bool *loading);
// Packet counts in nbins bins of bin_s seconds (a multiple of 600) ending at t_end (last bin holds t_end).
void tm_hist(uint32_t t_end, int nbins, uint32_t bin_s, uint16_t *out);
void tm_get_status(tm_status_t *out);
#ifdef __cplusplus
}
#endif
