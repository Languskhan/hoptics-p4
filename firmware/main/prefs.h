// Look, units and sound choices that Hoptics Scope also has (Settings > Options). Saved in NVS "hxui", so they travel
// in a backup. Read from the LVGL task; the map and Region tasks only read single bytes, after prefs_load().
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <time.h>
typedef struct {
    uint8_t km;          // distances: 0 miles, 1 kilometres
    uint8_t h12;         // clock: 0 24-hour, 1 12-hour
    uint8_t calm;        // animations: 0 on, 1 reduced (no radar sweep, a still start-up splash)
    uint8_t maps;        // map pictures: 1 downloaded when needed, 0 only those already on the card
    uint8_t rmap;        // Reach: 1 map behind the routes, 0 plain rings
    uint8_t dm_only;     // message chime: 0 all messages, 1 direct messages only (the chime switch itself is "snd")
    uint8_t verify;      // Verified mark on messages you sent: 1 on
    uint8_t verify_n;    // observers needed for it: 1, 2, 3 or 5
} hx_prefs_t;
#ifdef __cplusplus
extern "C" {
#endif
void prefs_load(void);                               // once, before the UI is built
const hx_prefs_t *prefs(void);
void prefs_save(const char *key, uint8_t *field, uint8_t v);   // field must be one of prefs_mut()'s
hx_prefs_t *prefs_mut(void);
void prefs_time(char *o, size_t n, const char *fmt, const struct tm *tm);   // strftime that follows the clock choice
static inline const char *dist_unit(void) { return prefs()->km ? "km" : "mi"; }
static inline double mi_to_unit(double mi) { return prefs()->km ? mi * 1.609344 : mi; }
static inline double km_to_unit(double km) { return prefs()->km ? km : km / 1.609344; }
#ifdef __cplusplus
}
#endif
