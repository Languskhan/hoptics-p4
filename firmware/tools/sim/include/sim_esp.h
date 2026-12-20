// Host stand-ins for the few ESP-IDF / FreeRTOS APIs the UI code uses. Simulator only.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NVS_NOT_FOUND 0x1102
const char *esp_err_to_name(esp_err_t e);
int64_t esp_timer_get_time(void);          // simulated microseconds since boot
void esp_restart(void);
typedef struct { uint32_t magic_word, secure_version, reserv1[2]; char version[32]; char project_name[32]; char time[16]; char date[16]; char idf_ver[32]; } esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
void sim_log(char lvl, const char *tag, const char *fmt, ...);
uint32_t esp_random(void);
void esp_fill_random(void *b, size_t n);
#ifdef __cplusplus
}
#endif
