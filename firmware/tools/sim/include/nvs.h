// In-memory NVS for the simulator (starts empty, or with keys set by sim_main: e.g. the theme).
#pragma once
#include "sim_esp.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef uint32_t nvs_handle_t;
typedef enum { NVS_READONLY, NVS_READWRITE } nvs_open_mode_t;
esp_err_t nvs_open(const char *ns, nvs_open_mode_t m, nvs_handle_t *h);
void nvs_close(nvs_handle_t h);
esp_err_t nvs_commit(nvs_handle_t h);
esp_err_t nvs_erase_key(nvs_handle_t h, const char *k);
esp_err_t nvs_erase_all(nvs_handle_t h);
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t n);
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *v, size_t *n);
esp_err_t nvs_set_str(nvs_handle_t h, const char *k, const char *v);
esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *v, size_t *n);
#define SIM_NVS_INT(T, S) esp_err_t nvs_set_##S(nvs_handle_t h, const char *k, T v); esp_err_t nvs_get_##S(nvs_handle_t h, const char *k, T *v);
SIM_NVS_INT(uint8_t, u8) SIM_NVS_INT(int8_t, i8) SIM_NVS_INT(uint16_t, u16) SIM_NVS_INT(int16_t, i16)
SIM_NVS_INT(uint32_t, u32) SIM_NVS_INT(int32_t, i32) SIM_NVS_INT(uint64_t, u64) SIM_NVS_INT(int64_t, i64)
void sim_nvs_set_u8(const char *ns, const char *k, uint8_t v);   // preset a value before the UI starts
#ifdef __cplusplus
}
#endif
