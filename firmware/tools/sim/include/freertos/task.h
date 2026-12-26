#pragma once
#include "FreeRTOS.h"
// No background tasks in the simulator: creating one does nothing. One exception: with SIM_TILES=1 in the environment
// the map's tile loader runs (as a coroutine that gives way at every vTaskDelay) and reads tiles from /sd on this PC.
#ifdef __cplusplus
extern "C" {
#endif
void sim_task_create(void (*fn)(void *), const char *name);
void sim_task_yield(void);
void sim_task_run(void);
#ifdef __cplusplus
}
#endif
static inline BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *n, uint32_t st, void *a, UBaseType_t p, TaskHandle_t *h, BaseType_t core) {
    sim_task_create(fn, n); (void)st; (void)a; (void)p; (void)core; if (h) *h = 0; return pdPASS; }
static inline BaseType_t xTaskCreate(void (*fn)(void *), const char *n, uint32_t st, void *a, UBaseType_t p, TaskHandle_t *h) {
    return xTaskCreatePinnedToCore(fn, n, st, a, p, h, 0); }
static inline void vTaskDelay(TickType_t t) { (void)t; sim_task_yield(); }
static inline void vTaskDelete(TaskHandle_t t) { (void)t; }
static inline uint32_t ulTaskNotifyTake(BaseType_t c, TickType_t t) { (void)c; (void)t; return 0; }
static inline void xTaskNotifyGive(TaskHandle_t t) { (void)t; }
