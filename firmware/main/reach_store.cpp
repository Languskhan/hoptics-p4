// Reach "Test a node": the last test of each node, kept in NVS ("hxreach"/"tests") so "better or worse than last
// time" survives a restart. The format and every check are in reach_calc.h (host-tested); this file only loads it
// once, keeps it in PSRAM under a small lock, and writes the whole blob (at most RX_TESTS_BLOB = 752 bytes: 8 records
// of 93) after each finished test or changed note.
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "nvs.h"
#include "reach.h"
#include "reach_calc.h"

static_assert(RX_TESTS_BLOB == 752, "update the size in the comment above");
EXT_RAM_BSS_ATTR static rx_tests_t s_t;
static uint8_t s_b[RX_TESTS_BLOB];                    // the blob under the lock: internal RAM (a flash write source), off the UI stack
static StaticSemaphore_t s_mxb;
static SemaphoreHandle_t s_mx = xSemaphoreCreateMutexStatic(&s_mxb);   // made before app_main: no creation race
static bool s_loaded;

static void load_locked(void) {                     // once; a missing or damaged blob just means no past tests
    if (s_loaded) return;
    s_loaded = true;
    memset(&s_t, 0, sizeof s_t);
    nvs_handle_t h; size_t n = sizeof s_b;
    if (nvs_open("hxreach", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "tests", s_b, &n) == ESP_OK) rx_tests_unpack(&s_t, s_b, n);   // too big: get_blob fails, nothing read
    nvs_close(h);
}

extern "C" bool reach_test_last(const uint8_t key6[6], rx_test_rec_t *out) {
    if (!key6 || !out) return false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    load_locked();
    int i = rx_tests_find(&s_t, key6);
    if (i >= 0) *out = s_t.r[i];
    xSemaphoreGive(s_mx);
    return i >= 0;
}

static bool write_locked(void) {                   // the whole store, as one checked blob
    size_t n = rx_tests_pack(&s_t, s_b, sizeof s_b); nvs_handle_t h;
    if (!n || nvs_open("hxreach", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_blob(h, "tests", s_b, n) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

// Called once per finished test (a button press), never from the mesh task.
extern "C" bool reach_test_save(const rx_test_rec_t *r) {
    xSemaphoreTake(s_mx, portMAX_DELAY);              // held through the write so two saves land in order
    load_locked();
    bool ok = rx_tests_put(&s_t, r) && write_locked();
    xSemaphoreGive(s_mx);
    return ok;
}

// The owner's "what did you change" note, on the node's newest test (a Save press).
extern "C" bool reach_test_note(const uint8_t key6[6], const char *note) {
    if (!key6) return false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    load_locked();
    int i = rx_tests_find(&s_t, key6);
    char was[RX_NOTE_MAX] = "";
    if (i >= 0) memcpy(was, s_t.r[i].note, sizeof was);
    bool ok = rx_tests_note(&s_t, key6, note ? note : "");
    if (ok && strncmp(was, s_t.r[i].note, sizeof was)) ok = write_locked();   // unchanged: no flash write
    xSemaphoreGive(s_mx);
    return ok;
}
