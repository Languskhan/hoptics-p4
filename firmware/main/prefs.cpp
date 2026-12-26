#include "nvs.h"
#include "prefs.h"
#include "prefs_fmt.h"

static hx_prefs_t P = { 0, 0, 0, 1, 1, 0, 1, 2 };
extern "C" const hx_prefs_t *prefs(void) { return &P; }
extern "C" hx_prefs_t *prefs_mut(void) { return &P; }
extern "C" void prefs_load(void) {
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READONLY, &h) != ESP_OK) return;
    const struct { const char *k; uint8_t *v; } B[] = { {"ukm", &P.km}, {"h12", &P.h12}, {"calm", &P.calm}, {"mapdl", &P.maps},
                                                       {"rmap", &P.rmap}, {"snddm", &P.dm_only}, {"vfy", &P.verify} };
    for (const auto &b : B) { uint8_t v; if (nvs_get_u8(h, b.k, &v) == ESP_OK && v <= 1) *b.v = v; }   // never trust a stored value
    uint8_t n; if (nvs_get_u8(h, "vfyn", &n) == ESP_OK && (n == 1 || n == 2 || n == 3 || n == 5)) P.verify_n = n;
    nvs_close(h);
}
extern "C" void prefs_save(const char *key, uint8_t *field, uint8_t v) {
    if (*field == v) return;
    *field = v;
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, key, v); nvs_commit(h); nvs_close(h); }
}
extern "C" void prefs_time(char *o, size_t n, const char *fmt, const struct tm *tm) { hx_time_fmt(o, n, fmt, tm, P.h12 != 0); }
