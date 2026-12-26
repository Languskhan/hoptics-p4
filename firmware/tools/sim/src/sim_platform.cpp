// Host stand-ins for ESP-IDF: simulated clock, in-memory NVS, logging, app description.
#include <stdarg.h>
#include <string.h>
#include <string>
#include <map>
#include <vector>
#include "sim_esp.h"
#include "nvs.h"
#include "sim.h"

#ifndef HX_SIM_VER
#define HX_SIM_VER "sim"
#endif
uint64_t g_sim_ms = SIM_BOOT_MS;

extern "C" int64_t esp_timer_get_time(void) { return (int64_t)g_sim_ms * 1000; }
extern "C" void esp_restart(void) { sim_note("esp_restart() (ignored in the simulator)"); }
extern "C" const char *esp_err_to_name(esp_err_t e) { return e == ESP_OK ? "ESP_OK" : "ESP_FAIL"; }
extern "C" uint32_t esp_random(void) { static uint32_t s = 0x12345678; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
extern "C" const esp_app_desc_t *esp_app_get_description(void) {
    static esp_app_desc_t d;
    if (!d.version[0]) { snprintf(d.version, sizeof d.version, "%s", HX_SIM_VER); snprintf(d.project_name, sizeof d.project_name, "hoptics_p4"); }
    return &d;
}
extern "C" void sim_log(char lvl, const char *tag, const char *fmt, ...) {
    char b[256]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    printf("[%c %s] %s\n", lvl, tag, b);
}
void sim_note(const char *fmt, ...) {
    char b[256]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    printf("  [stub] %s\n", b);
}

// ---- NVS: namespace/key -> bytes, in memory for the life of the process ----
static std::map<std::string, std::vector<uint8_t>> s_nvs;
static std::vector<std::string> s_ns;                  // handle - 1 -> namespace
static std::string key(nvs_handle_t h, const char *k) { return (h && h <= s_ns.size() ? s_ns[h - 1] : std::string("?")) + "/" + k; }
extern "C" esp_err_t nvs_open(const char *ns, nvs_open_mode_t, nvs_handle_t *h) {
    for (size_t i = 0; i < s_ns.size(); i++) if (s_ns[i] == ns) { *h = (nvs_handle_t)(i + 1); return ESP_OK; }
    s_ns.push_back(ns); *h = (nvs_handle_t)s_ns.size(); return ESP_OK;
}
extern "C" void nvs_close(nvs_handle_t) {}
extern "C" esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
extern "C" esp_err_t nvs_erase_key(nvs_handle_t h, const char *k) { return s_nvs.erase(key(h, k)) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND; }
extern "C" esp_err_t nvs_erase_all(nvs_handle_t h) {
    std::string p = key(h, ""); for (auto it = s_nvs.begin(); it != s_nvs.end();) { if (!it->first.compare(0, p.size(), p)) it = s_nvs.erase(it); else ++it; } return ESP_OK;
}
extern "C" void esp_fill_random(void *b, size_t n) { for (size_t i = 0; i < n; i++) ((uint8_t *)b)[i] = (uint8_t)esp_random(); }
extern "C" esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t n) {
    s_nvs[key(h, k)] = std::vector<uint8_t>((const uint8_t *)v, (const uint8_t *)v + n); return ESP_OK;
}
extern "C" esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *v, size_t *n) {
    auto it = s_nvs.find(key(h, k)); if (it == s_nvs.end()) return ESP_ERR_NVS_NOT_FOUND;
    if (!v) { *n = it->second.size(); return ESP_OK; }
    if (*n < it->second.size()) return ESP_FAIL;
    memcpy(v, it->second.data(), it->second.size()); *n = it->second.size(); return ESP_OK;
}
extern "C" esp_err_t nvs_set_str(nvs_handle_t h, const char *k, const char *v) { return nvs_set_blob(h, k, v, strlen(v) + 1); }
extern "C" esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *v, size_t *n) { return nvs_get_blob(h, k, v, n); }
#define SIM_NVS_IMPL(T, S) \
    extern "C" esp_err_t nvs_set_##S(nvs_handle_t h, const char *k, T v) { return nvs_set_blob(h, k, &v, sizeof v); } \
    extern "C" esp_err_t nvs_get_##S(nvs_handle_t h, const char *k, T *v) { \
        auto it = s_nvs.find(key(h, k)); if (it == s_nvs.end() || it->second.size() != sizeof(T)) return ESP_ERR_NVS_NOT_FOUND; \
        memcpy(v, it->second.data(), sizeof(T)); return ESP_OK; }
SIM_NVS_IMPL(uint8_t, u8) SIM_NVS_IMPL(int8_t, i8) SIM_NVS_IMPL(uint16_t, u16) SIM_NVS_IMPL(int16_t, i16)
SIM_NVS_IMPL(uint32_t, u32) SIM_NVS_IMPL(int32_t, i32) SIM_NVS_IMPL(uint64_t, u64) SIM_NVS_IMPL(int64_t, i64)
extern "C" void sim_nvs_set_u8(const char *ns, const char *k, uint8_t v) { nvs_handle_t h; nvs_open(ns, NVS_READWRITE, &h); nvs_set_u8(h, k, v); }
extern "C" void mbedtls_platform_zeroize(void *b, size_t n) { volatile uint8_t *p = (volatile uint8_t *)b; while (n--) *p++ = 0; }

// ---- the map tile loader as a coroutine (SIM_TILES=1) ----
#include <ucontext.h>
static ucontext_t s_main_ctx, s_task_ctx; static void (*s_task_fn)(void *); static bool s_in_task;
static void task_entry(void) { s_task_fn(NULL); s_task_fn = NULL; s_in_task = false; swapcontext(&s_task_ctx, &s_main_ctx); }
extern "C" void sim_task_create(void (*fn)(void *), const char *name) {
    if (strcmp(name, "maptiles") || !getenv("SIM_TILES")) return;
    getcontext(&s_task_ctx); s_task_ctx.uc_stack.ss_size = 1 << 20; s_task_ctx.uc_stack.ss_sp = malloc(1 << 20); s_task_ctx.uc_link = NULL;
    s_task_fn = fn; makecontext(&s_task_ctx, task_entry, 0);
}
extern "C" void sim_task_yield(void) { if (s_in_task) { s_in_task = false; swapcontext(&s_task_ctx, &s_main_ctx); } }
extern "C" void sim_task_run(void) { if (s_task_fn && !s_in_task) { s_in_task = true; swapcontext(&s_main_ctx, &s_task_ctx); } }
