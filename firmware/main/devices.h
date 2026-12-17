// Add-ons on the board's I2C bus (I2C_OUT port J13, shared with touch): found at start, shown on the Devices pop-up.
// The PCF8563 clock chip (V2.0 boards) keeps the time through power cuts. BME280/BMP280 weather sensors are read.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
#define DEV_MAX 16
typedef struct {
    uint8_t addr, kind;            // kind: DK_* (devices_calc.h)
    char name[40];
    bool on;                       // the owner can turn a sensor off (not read)
    bool ok;                       // last read worked
    char value[64];                // what it shows ("21.4 C  48 %  1013 hPa", "12:31:05 UTC, kept")
} dev_info_t;
void devices_start(void);           // after the display (the bus exists): scans and starts a low-priority task
int devices_get(dev_info_t *out, int max);
uint32_t devices_version(void);     // changes when the list or a value changes
void devices_set_on(uint8_t addr, bool on);
void devices_rescan(void);
// latest weather reading (false: no sensor / not read yet)
bool devices_weather(int32_t *t100, int32_t *h100, uint32_t *pa);
#ifdef __cplusplus
}
#endif
