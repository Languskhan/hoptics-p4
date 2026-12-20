#include <stdlib.h>
#include <time.h>
#include "nvs.h"
#include "tz.h"

static int s_tz = HX_TZ_DEF;
static void apply(int i) { s_tz = i; setenv("TZ", HX_TZ[i].rule, 1); tzset(); }

extern "C" void tz_boot(void) {
    char id[40]; size_t n = sizeof id; int i = -1;
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READONLY, &h) == ESP_OK) { if (nvs_get_str(h, "tz", id, &n) == ESP_OK) i = tz_find(id); nvs_close(h); }
    apply(i >= 0 ? i : HX_TZ_DEF);
}
extern "C" int tz_current(void) { return s_tz; }
extern "C" bool tz_set(int i) {
    if (i < 0 || i >= HX_TZ_N) return false;
    apply(i);
    nvs_handle_t h; bool ok = false;
    if (nvs_open("hxui", NVS_READWRITE, &h) == ESP_OK) { ok = nvs_set_str(h, "tz", HX_TZ[i].id) == ESP_OK && nvs_commit(h) == ESP_OK; nvs_close(h); }
    return ok;
}
