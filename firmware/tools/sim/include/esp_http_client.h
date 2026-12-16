#pragma once
#include "sim_esp.h"
// Never called in the simulator (the map tile task does not run); declared so map.cpp compiles.
typedef void *esp_http_client_handle_t;
typedef struct { const char *url; const char *user_agent; int timeout_ms; esp_err_t (*crt_bundle_attach)(void *); bool disable_auto_redirect; int buffer_size; } esp_http_client_config_t;
static inline esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *c) { (void)c; return NULL; }
static inline esp_err_t esp_http_client_open(esp_http_client_handle_t h, int n) { (void)h; (void)n; return ESP_FAIL; }
static inline int64_t esp_http_client_fetch_headers(esp_http_client_handle_t h) { (void)h; return -1; }
static inline int esp_http_client_get_status_code(esp_http_client_handle_t h) { (void)h; return 0; }
static inline int esp_http_client_read(esp_http_client_handle_t h, char *b, int n) { (void)h; (void)b; (void)n; return -1; }
static inline esp_err_t esp_http_client_cleanup(esp_http_client_handle_t h) { (void)h; return ESP_OK; }
