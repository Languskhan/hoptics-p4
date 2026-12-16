// Region feed: what every observer in our region hears, from a CoreScope server (the MeshCore analyzer SacMesh runs
// at live.sacmesh.org). One background task fetches over HTTPS (CA-checked, size-capped, timed out) only while
// Wi-Fi is up, parses with region_parse.h and publishes an immutable snapshot under a mutex. The UI only reads.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "region_parse.h"

#define RG_DEFAULT_URL  "https://live.sacmesh.org"
#define RG_DEFAULT_CODE "SMF"
#define RG_OPEN_S       300      // refresh every 5 min while the Region page is open
#define RG_BG_S         1800     // every 30 min otherwise
#define RG_MANUAL_S     30       // at most one manual refresh per 30 s
#define RG_MAX_BODY     (192 * 1024)

enum { RG_ST_IDLE, RG_ST_NO_WIFI, RG_ST_LOADING, RG_ST_OK, RG_ST_ERROR };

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
int  region_refresh(void);                                 // manual refresh: 0 = started, else seconds to wait
void region_get_status(rg_status_t *out);
uint32_t region_version(void);
bool region_get(rg_snap_t *out);                           // copy of the newest snapshot; false if none yet
void region_get_cfg(char *url, size_t un, char *code, size_t cn);
bool region_set_cfg(const char *url, const char *code, char *err, size_t errn);   // validated, saved, refetches
#ifdef __cplusplus
}
#endif
