// LVGL heap in PSRAM (CONFIG_LV_USE_CUSTOM_MALLOC). LVGL makes many small allocations for widgets and styles;
// with the C library allocator they landed in internal RAM (anything under 4 KB does) and fragmented it.
// Falls back to any 8-bit memory if PSRAM is ever full, so a tight moment slows the UI instead of breaking it.
#include <stddef.h>
#include "esp_heap_caps.h"
#include "lvgl.h"

#define PS (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

extern "C" {

void lv_mem_init(void) {}
void lv_mem_deinit(void) {}
lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes) { LV_UNUSED(mem); LV_UNUSED(bytes); return NULL; }
void lv_mem_remove_pool(lv_mem_pool_t pool) { LV_UNUSED(pool); }

void *lv_malloc_core(size_t size) {
    void *p = heap_caps_malloc(size, PS);
    return p ? p : heap_caps_malloc(size, MALLOC_CAP_8BIT);
}
void *lv_realloc_core(void *p, size_t new_size) {
    void *q = heap_caps_realloc(p, new_size, PS);
    return q ? q : heap_caps_realloc(p, new_size, MALLOC_CAP_8BIT);
}
void lv_free_core(void *p) { heap_caps_free(p); }

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p) { LV_UNUSED(mon_p); }
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
}   // extern "C"
