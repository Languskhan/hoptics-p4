// Area desk: what's happening around the console, next to how the mesh is doing. Weather alerts (NWS), earthquakes
// (USGS), wildfires (NIFC WFIGS) and space weather (NOAA SWPC Kp). One background task fetches over HTTPS
// (CA-checked, size-capped, timed out) every 10 min while Wi-Fi is up, parses with area_parse.h and publishes a
// snapshot under a mutex. The location sent is rounded to 0.1 degree (about 11 km). Nothing is sent on the mesh.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "area_parse.h"

#ifdef __cplusplus
extern "C" {
#endif
typedef struct { bool on, wifi, busy; uint32_t version; char err[72]; char where[24]; } ar_status_t;
void area_start(void);
bool area_get(ar_snap_t *out);           // false until the first refresh worked
void area_get_status(ar_status_t *out);
uint32_t area_version(void);
int area_refresh(void);                  // 0 started, -1 not running/off, else seconds to wait
void area_set_on(bool on);               // saved; off = no requests at all
bool area_my_pos(double *la, double *lo, bool *live);   // GPS, else the last fix saved here; false if never had one
#ifdef __cplusplus
}
#endif
