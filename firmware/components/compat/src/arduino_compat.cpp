// Hoptics P4 Arduino shim: time from esp_timer, randomness from the hardware RNG, Serial to the console.
#include "Arduino.h"
#include <stdarg.h>
#include "esp_timer.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "RNG.h"

unsigned long millis(void) { return (unsigned long)(esp_timer_get_time() / 1000ULL); }
unsigned long micros(void) { return (unsigned long)esp_timer_get_time(); }
void delay(unsigned long ms) { vTaskDelay(ms ? pdMS_TO_TICKS(ms) + 1 : 1); }

// Uniform in [lo, hi) without modulo bias (rejection sampling).
long random(long lo, long hi) {
    if (hi <= lo) return lo;
    uint32_t span = (uint32_t)(hi - lo);
    uint32_t limit = UINT32_MAX - (UINT32_MAX % span);
    uint32_t r;
    do { r = esp_random(); } while (r >= limit);
    return lo + (long)(r % span);
}
long random(long hi) { return random(0, hi); }

int Print::snprintf_l(char *b, long v) { return snprintf(b, 24, "%ld", v); }

HardwareSerialShim Serial;
size_t HardwareSerialShim::write(uint8_t c) { putchar(c); return 1; }
size_t HardwareSerialShim::write(const uint8_t *buf, size_t n) { return fwrite(buf, 1, n, stdout); }
int HardwareSerialShim::printf(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int n = vprintf(fmt, ap); va_end(ap); return n;
}

// rweather RNG: only rand() is used (Ed25519/Curve25519 key generation). Backed by the hardware RNG.
RNGClass RNG;
RNGClass::RNGClass() : credits(0), firstSave(0), initialized(0), trngPending(0), timer(0), timeout(3600000UL), count(0), trngPosn(0) {}
RNGClass::~RNGClass() {}
void RNGClass::rand(uint8_t *data, size_t len) { esp_fill_random(data, len); }
