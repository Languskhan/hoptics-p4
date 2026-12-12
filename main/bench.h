// Hoptics Bench - shared state between the test tasks and the UI.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

// Test status
enum { ST_WAIT = 0, ST_PASS, ST_WARN, ST_FAIL, ST_INFO };

#define ROW_COUNT 14
enum { ROW_CPU = 0, ROW_PSRAM, ROW_FLASH, ROW_DISPLAY, ROW_TOUCH, ROW_I2C,
       ROW_SD, ROW_WIFI, ROW_AUDIO, ROW_MIC, ROW_LORA, ROW_GPS, ROW_GPIO, ROW_POWER };

typedef struct {
    uint8_t status;
    char detail[120];
} test_row_t;

// One decoded MeshCore packet (all text fields already sanitised to printable ASCII).
typedef struct {
    uint32_t t_s;            // seconds since boot
    uint16_t len;
    float rssi, snr, ferr_hz;
    uint32_t airtime_ms;
    bool valid;              // header parsed OK
    uint8_t route, ptype, ver, hash_size, hops;
    char via[9];             // last path hash (hex) = the repeater we heard it from, "" if direct from origin
    char who[40];            // advert name / channel hash / src hash
} pkt_t;

#define PKT_HIST 12
#define NF_HIST 120

typedef struct {
    SemaphoreHandle_t lock;
    test_row_t rows[ROW_COUNT];
    // radio stats
    uint32_t rx_ok, rx_crc, rx_bad_hdr, airtime_total_ms;
    float nf_now, nf_min, nf_max;
    int16_t nf_hist[NF_HIST]; uint16_t nf_count;
    pkt_t pkts[PKT_HIST]; uint8_t pkt_head; uint32_t pkt_total;
    float rssi_best, snr_best;
    // touch / mic
    uint8_t touch_points, touch_max; uint16_t tx, ty; uint32_t touch_events;
    float mic_dbfs, mic_peak;
} bench_t;

extern bench_t g;

void row_set(int row, uint8_t st, const char *fmt, ...);

#ifdef __cplusplus
extern "C" {
#endif
void radio_task(void *arg);
struct i2c_master_bus_t;
void extras_start(struct i2c_master_bus_t *bus);
#ifdef __cplusplus
}
#endif
