#include "tones.h"
#include <string.h>
#include <stdio.h>
#include "nvs.h"
#include "hw.h"

extern bool s_sound;                  // ui_settings.cpp: the chime switch

// Original short tones (none copies a known tune).
static const char *const BUILTIN[] = {
    "Chirp:d=16,o=6,b=200:b5,e6",
    "Blip:d=16,o=6,b=180:c",
    "Alarm:d=8,o=6,b=180:a,e,a,e,a,e",
    "Sonar:d=4,o=6,b=100:a5,8p,16a5",
    "Rise:d=16,o=5,b=200:c,e,g,c6",
    "Fall:d=16,o=6,b=200:c,g5,e5,c5",
    "Bell:d=8,o=6,b=140:e,g,4c7",
    "Radar:d=32,o=5,b=200:c,d,e,f,g,a,b,c6,d6,e6",
    "Double:d=16,o=6,b=160:g,p,g",
    "Soft:d=8,o=5,b=100:e,g",
    "Morse:d=32,o=6,b=120:16e.,p,16e.,8p,e,p,e,p,e,8p,16e.,p,16e.,p,e",
    "Knock:d=16,o=5,b=150:c,p,c,8p,c",
};
#define NB ((int)(sizeof BUILTIN / sizeof BUILTIN[0]))
static const uint8_t DEF[TE_COUNT] = { 0, 1, 2 };            // Chirp, Blip, Alarm: DM and channel match the old beeps
static const char *const EVN[TE_COUNT] = { "Direct message", "Channel message", "New alert" };

static bool s_loaded; static uint8_t s_ev[TE_COUNT], s_wave, s_vol;
static char s_user[TONE_USER_MAX][HX_TONE_LEN + 1];

static void load(void) {
    if (s_loaded) return;
    s_loaded = true;
    memcpy(s_ev, DEF, sizeof s_ev); s_wave = HW_WAVE_SINE; s_vol = 62;
    nvs_handle_t h;
    if (nvs_open("hxtone", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof s_ev; uint8_t ev[TE_COUNT];
    if (nvs_get_blob(h, "ev", ev, &n) == ESP_OK && n == sizeof ev) memcpy(s_ev, ev, sizeof ev);
    nvs_get_u8(h, "wave", &s_wave); nvs_get_u8(h, "vol", &s_vol);
    if (s_wave > HW_WAVE_TRIANGLE) s_wave = HW_WAVE_SINE;
    if (s_vol > 100) s_vol = 62;
    for (int i = 0; i < TONE_USER_MAX; i++) {
        char k[4] = {'u', (char)('0' + i), 0}; size_t l = sizeof s_user[i];
        hx_note_t t[HX_TONE_NOTES];
        if (nvs_get_str(h, k, s_user[i], &l) != ESP_OK || hx_rtttl_parse(s_user[i], sizeof s_user[i], NULL, 0, t, HX_TONE_NOTES) < 1) s_user[i][0] = 0;
    }
    nvs_close(h);
    for (int e = 0; e < TE_COUNT; e++) {                             // a slot that's gone (or a bad id): back to default
        int id = s_ev[e];
        bool ok = id == TONE_OFF || id < NB || (id >= TONE_USER0 && id < TONE_USER0 + TONE_USER_MAX && s_user[id - TONE_USER0][0]);
        if (!ok) s_ev[e] = DEF[e];
    }
}
static void save_ev(void) {
    nvs_handle_t h; if (nvs_open("hxtone", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "ev", s_ev, sizeof s_ev); nvs_set_u8(h, "wave", s_wave); nvs_set_u8(h, "vol", s_vol); nvs_commit(h); nvs_close(h);
}
const char *tone_event_name(int ev) { return ev >= 0 && ev < TE_COUNT ? EVN[ev] : "?"; }
int tone_builtin_count(void) { return NB; }
const char *tone_text(int id, char *buf, size_t n) {
    load();
    const char *t = id >= 0 && id < NB ? BUILTIN[id] : id >= TONE_USER0 && id < TONE_USER0 + TONE_USER_MAX && s_user[id - TONE_USER0][0] ? s_user[id - TONE_USER0] : NULL;
    if (t && buf && n) { strncpy(buf, t, n - 1); buf[n - 1] = 0; }
    return t;
}
bool tone_name(int id, char *out, size_t n) {
    if (id == TONE_OFF) { snprintf(out, n, "Off"); return true; }
    const char *t = tone_text(id, NULL, 0); if (!t) { snprintf(out, n, "-"); return false; }
    size_t i = 0; while (t[i] && t[i] != ':' && i + 1 < n) { out[i] = t[i]; i++; } out[i] = 0;
    return true;
}
int tone_for(int ev) { load(); return ev >= 0 && ev < TE_COUNT ? s_ev[ev] : TONE_OFF; }
void tone_assign(int ev, int id) { load(); if (ev < 0 || ev >= TE_COUNT) return; s_ev[ev] = (uint8_t)id; save_ev(); }
uint8_t tone_wave(void) { load(); return s_wave; }
void tone_set_wave(uint8_t w) { load(); if (w <= HW_WAVE_TRIANGLE) { s_wave = w; save_ev(); } }
uint8_t tone_vol(void) { load(); return s_vol; }
void tone_set_vol(uint8_t v) { load(); s_vol = v > 100 ? 100 : v; save_ev(); }
bool tone_play_text(const char *rtttl) {
    load();
    hx_note_t t[HX_TONE_NOTES];
    int n = rtttl ? hx_rtttl_parse(rtttl, HX_TONE_LEN + 1, NULL, 0, t, HX_TONE_NOTES) : -1;
    if (n < 1) return false;
    hw_sound_stop();                                                 // a new tone replaces the one playing
    for (int i = 0; i < n; i++) hw_note(t[i].hz, t[i].ms, s_wave, s_vol);
    return true;
}
bool tone_play_id(int id) { return tone_play_text(tone_text(id, NULL, 0)); }
void tone_event(int ev) {
    if (!s_sound) return;
    int id = tone_for(ev);
    if (id != TONE_OFF && !tone_play_id(id)) tone_play_id(DEF[ev]);
}
int tone_user_used(void) { load(); int n = 0; for (int i = 0; i < TONE_USER_MAX; i++) if (s_user[i][0]) n++; return n; }
int tone_user_save(int slot, const char *rtttl) {
    load();
    hx_note_t t[HX_TONE_NOTES];
    if (!rtttl || hx_rtttl_parse(rtttl, HX_TONE_LEN + 1, NULL, 0, t, HX_TONE_NOTES) < 1) return -1;
    if (slot < 0) for (int i = 0; i < TONE_USER_MAX && slot < 0; i++) if (!s_user[i][0]) slot = i;
    if (slot < 0 || slot >= TONE_USER_MAX) return -1;
    strncpy(s_user[slot], rtttl, HX_TONE_LEN); s_user[slot][HX_TONE_LEN] = 0;
    nvs_handle_t h;
    if (nvs_open("hxtone", NVS_READWRITE, &h) == ESP_OK) { char k[4] = {'u', (char)('0' + slot), 0}; nvs_set_str(h, k, s_user[slot]); nvs_commit(h); nvs_close(h); }
    return slot;
}
void tone_user_delete(int slot) {
    load();
    if (slot < 0 || slot >= TONE_USER_MAX) return;
    s_user[slot][0] = 0;
    nvs_handle_t h;
    if (nvs_open("hxtone", NVS_READWRITE, &h) == ESP_OK) { char k[4] = {'u', (char)('0' + slot), 0}; nvs_erase_key(h, k); nvs_commit(h); nvs_close(h); }
    bool ch = false;
    for (int e = 0; e < TE_COUNT; e++) if (s_ev[e] == TONE_USER0 + slot) { s_ev[e] = DEF[e]; ch = true; }
    if (ch) save_ev();
}
