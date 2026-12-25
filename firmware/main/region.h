// Region feed: what every observer in our region hears, from the CoreScope server (a MeshCore analyzer) the owner
// sets. There is no default: nothing is fetched until an address and a region code are saved. One background task fetches over HTTPS (CA-checked, size-capped, timed out) only while
// Wi-Fi is up, parses with region_parse.h and publishes an immutable snapshot under a mutex. The UI only reads.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "region_parse.h"

#define RG_SACMESH_URL  "https://live.sacmesh.org"   // the "Use SacMesh" button only
#define RG_SACMESH_CODE "SMF"
#define RG_MANUAL_S     30       // at most one manual refresh per 30 s
#define RG_MAX_BODY     (192 * 1024)

enum { RG_ST_IDLE, RG_ST_NO_WIFI, RG_ST_LOADING, RG_ST_OK, RG_ST_ERROR, RG_ST_UNSET };   // UNSET: no source saved

typedef struct {
    uint8_t state;           // RG_ST_*
    char err[72];            // last problem in plain words ("" if none)
    uint32_t version;        // bumps whenever a new snapshot is published
    uint32_t fails;          // failed refreshes in a row
    uint32_t next_s;         // seconds to the next automatic refresh (0 = due / unknown)
    uint32_t wait_s;         // seconds before a manual refresh is allowed
    int64_t updated;         // unix time of the newest successful refresh (0 = never or clock unknown)
    uint32_t updated_up_s;   // our uptime (s) at that refresh (0 = never): "x min ago" without a clock
} rg_status_t;

#ifdef __cplusplus
extern "C" {
#endif
void region_start(void);                                   // once; safe to call again
void region_set_visible(bool on);                          // Region page on screen: faster refresh, fetch now if old
int  region_refresh(void);                                 // manual refresh: 0 = started, -1 = feed not running, -2 = no source set, else seconds to wait
void region_get_status(rg_status_t *out);
uint32_t region_version(void);
bool region_get(rg_snap_t *out);                           // copy of the newest snapshot; false if none yet
void region_get_cfg(char *url, size_t un, char *code, size_t cn);
bool region_set_cfg(const char *url, const char *code, char *err, size_t errn);   // validated, saved, refetches; both "" = off
// Shared with Reach (reach_net.cpp): its requests run on this feed's task, one TLS connection at a time.
int  region_fetch(const char *url, const char *ua, char *buf, int cap, int *status, char *err, size_t en);   // feed task only
bool region_wake(void);                                    // run the feed task's loop now; false: the task never started
void reach_init(void);                                     // reach_net.cpp: called once by region_start()
void reach_service(char *buf, int cap);                    // reach_net.cpp: the feed task calls it every loop
#ifdef __cplusplus
}
#endif
