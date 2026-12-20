// The clock's time zone: picked in Settings > Screen and sound > Clock, or on first start; saved in NVS "hxui"/"tz".
// Daylight saving follows the zone's own rule. Times are stored and sent as UTC everywhere: only the display changes.
#pragma once
#include <string.h>
#include "tz_list.h"
static inline int tz_find(const char *id) {                      // -1: not one of ours (never trust a stored value)
    for (int i = 0; id && i < HX_TZ_N; i++) if (!strcmp(HX_TZ[i].id, id)) return i;
    return -1;
}
#ifdef __cplusplus
extern "C" {
#endif
void tz_boot(void);          // after NVS is up and before any task shows a time
int  tz_current(void);       // index into HX_TZ
bool tz_set(int i);          // applies at once and saves; false: not saved (or a bad index)
#ifdef __cplusplus
}
#endif
