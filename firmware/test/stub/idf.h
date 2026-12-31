// Just enough of ESP-IDF to run main/chasqui.cpp on a PC (chasqui_test.cpp): a clock the test moves, and NVS in memory.
#pragma once
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <map>
#include <string>
#define EXT_RAM_BSS_ATTR
#define ESP_OK 0
#define MALLOC_CAP_SPIRAM 0
#define portMAX_DELAY 0
typedef int esp_err_t; typedef int nvs_handle_t; typedef int SemaphoreHandle_t;
enum { NVS_READONLY, NVS_READWRITE };
extern uint32_t t_ms;
static inline int64_t esp_timer_get_time(void) { return (int64_t)t_ms * 1000; }
static inline uint32_t esp_random(void) { return (uint32_t)rand() * 2654435761u; }
static inline void esp_fill_random(void *p, size_t n) { for (size_t i = 0; i < n; i++) ((uint8_t *)p)[i] = (uint8_t)rand(); }
static inline void *heap_caps_calloc(size_t n, size_t s, int) { return calloc(n, s); }
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { return 1; }
static inline int xSemaphoreTake(SemaphoreHandle_t, int) { return 1; }
static inline int xSemaphoreGive(SemaphoreHandle_t) { return 1; }
static inline void mbedtls_platform_zeroize(void *p, size_t n) { memset(p, 0, n); }
extern std::map<std::string, std::string> nvs;             // "space/key"; one space is open at a time here
extern std::string nvs_ns;
static inline int nvs_open(const char *n, int, nvs_handle_t *h) { nvs_ns = std::string(n) + "/"; *h = 1; return 0; }
static inline void nvs_close(nvs_handle_t) {}
static inline int nvs_commit(nvs_handle_t) { return 0; }
static inline int nvs_erase_key(nvs_handle_t, const char *k) { nvs.erase(nvs_ns + k); return 0; }
static inline int nvs_erase_all(nvs_handle_t) { for (auto i = nvs.begin(); i != nvs.end();) i = i->first.rfind(nvs_ns, 0) == 0 ? nvs.erase(i) : ++i; return 0; }
static inline int nvs_set_blob(nvs_handle_t, const char *k, const void *p, size_t n) { nvs[nvs_ns + k] = std::string((const char *)p, n); return 0; }
static inline int nvs_get_blob(nvs_handle_t, const char *k, void *p, size_t *n) { auto i = nvs.find(nvs_ns + k); if (i == nvs.end() || i->second.size() > *n) return 1; *n = i->second.size(); memcpy(p, i->second.data(), *n); return 0; }
static inline int nvs_set_str(nvs_handle_t h, const char *k, const char *v) { return nvs_set_blob(h, k, v, strlen(v) + 1); }
static inline int nvs_get_str(nvs_handle_t h, const char *k, char *p, size_t *n) { return nvs_get_blob(h, k, p, n); }
static inline int nvs_set_u8(nvs_handle_t h, const char *k, uint8_t v) { return nvs_set_blob(h, k, &v, 1); }
static inline int nvs_get_u8(nvs_handle_t h, const char *k, uint8_t *v) { size_t n = 1; return nvs_get_blob(h, k, v, &n); }
static inline size_t hx_strlcpy(char *d, const char *s, size_t n) { size_t l = strlen(s); if (n) { size_t k = l < n ? l : n - 1; memcpy(d, s, k); d[k] = 0; } return l; }
#define strlcpy hx_strlcpy
#ifdef _WIN32                                               // Windows: no such calls there
#define gmtime_r(t, g) gmtime_s(g, t)
#define mkdir(p, m) (0)
#endif
