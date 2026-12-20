// Hoptics P4 web dashboard (HTTPS, access-code login) and Wi-Fi updates with on-screen confirmation.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

enum { OTA_IDLE = 0, OTA_RECEIVING, OTA_CONFIRM, OTA_INSTALLING, OTA_FAILED };

typedef struct {
    int state;
    int pct;              // upload progress while receiving
    char version[32];     // version of the uploaded image
    char note[64];        // failure reason, plain words
} web_ota_t;

#ifdef __cplusplus
extern "C" {
#endif
void web_start(void);                       // idempotent; makes the TLS key/cert on first use
bool web_running(void);
void web_get_code(char *out, size_t n);     // access code shown on the device screen
void web_new_code(void);                    // new code; signs out every browser
void web_get_fingerprint(char *out, size_t n);   // first 8 bytes of the HTTPS certificate's SHA-256 ("" until the server has started)
void web_get_ota(web_ota_t *out);
void web_ota_confirm(bool install);         // only called from the touch screen
// Download an app image over HTTPS into the update slot; on success the screen asks to Install as for an upload.
// sha_hex: the release's published SHA-256 of the whole file. Blocking: call from a background task.
bool web_ota_fetch(const char *url, const char *sha_hex, char *why, size_t wn);
#ifdef __cplusplus
}
#endif
