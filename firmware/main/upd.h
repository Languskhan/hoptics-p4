// Firmware updates checked and downloaded by the device (upd.cpp). Installing goes through the usual Install prompt.
#pragma once
#include <stdint.h>
#include <stdbool.h>
enum { UPD_IDLE = 0, UPD_CHECKING, UPD_FOUND, UPD_DOWNLOADING, UPD_READY, UPD_ERROR };
typedef struct {
    int state;
    char latest[32], date[12], msg[80];   // newest release version (no leading v), its date (YYYY-MM-DD)
    bool pre, newer;                       // a pre-release; differs from the running version
    int64_t size;                          // bytes
} upd_status_t;
#ifdef __cplusplus
extern "C" {
#endif
void upd_get(upd_status_t *o);
bool upd_check(void);      // look up the newest release (background); false if busy or no Wi-Fi
bool upd_download(void);   // after a check: download and verify it into the update slot
#ifdef __cplusplus
}
#endif
