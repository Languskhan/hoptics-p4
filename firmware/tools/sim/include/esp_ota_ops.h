// Simulator stand-in: the simulated console always runs a confirmed (valid) app.
#pragma once
#include "esp_err.h"
typedef struct esp_partition_t esp_partition_t;
typedef enum { ESP_OTA_IMG_NEW = 0, ESP_OTA_IMG_PENDING_VERIFY = 1, ESP_OTA_IMG_VALID = 2, ESP_OTA_IMG_INVALID = 3,
               ESP_OTA_IMG_ABORTED = 4, ESP_OTA_IMG_UNDEFINED = -1 } esp_ota_img_states_t;
static inline const esp_partition_t *esp_ota_get_running_partition(void) { return (const esp_partition_t *)0; }
static inline esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *s) { *s = ESP_OTA_IMG_VALID; return ESP_OK; }
