// Hoptics P4 diagnostics: why the last restarts happened, kept across restarts, plus memory health.
#pragma once
#include <stdint.h>
#include <stddef.h>

#define DIAG_RESETS 5

#ifdef __cplusplus
extern "C" {
#endif
void diag_boot(void);                                   // call first thing in app_main: records this restart's reason
const char *diag_reason_name(uint8_t r);                // plain words for an esp_reset_reason_t value
int  diag_resets(uint8_t *out, int max);                // newest first; returns how many are known
uint32_t diag_boot_count(void);
#ifdef __cplusplus
}
#endif
