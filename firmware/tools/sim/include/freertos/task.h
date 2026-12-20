#pragma once
#include "FreeRTOS.h"
// No background tasks in the simulator: creating one does nothing (e.g. the map tile loader never runs).
static inline BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *n, uint32_t st, void *a, UBaseType_t p, TaskHandle_t *h, BaseType_t core) {
    (void)fn; (void)n; (void)st; (void)a; (void)p; (void)core; if (h) *h = 0; return pdPASS; }
static inline BaseType_t xTaskCreate(void (*fn)(void *), const char *n, uint32_t st, void *a, UBaseType_t p, TaskHandle_t *h) {
    return xTaskCreatePinnedToCore(fn, n, st, a, p, h, 0); }
static inline void vTaskDelay(TickType_t t) { (void)t; }
static inline void vTaskDelete(TaskHandle_t t) { (void)t; }
static inline uint32_t ulTaskNotifyTake(BaseType_t c, TickType_t t) { (void)c; (void)t; return 0; }
static inline void xTaskNotifyGive(TaskHandle_t t) { (void)t; }
