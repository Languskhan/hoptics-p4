// Hoptics P4: the small part of the Arduino API that MeshCore's core uses, on plain ESP-IDF.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#ifdef __cplusplus
#include "Stream.h"
#include "SPI.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif
unsigned long millis(void);
unsigned long micros(void);
void delay(unsigned long ms);
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus   // everything below is C++ only (MeshCore's C files see just the declarations above)
// random(max) / random(min, max): uses the hardware RNG (esp_random), never rand().
long random(long howbig);
long random(long howsmall, long howbig);
inline void randomSeed(unsigned long) {}

#ifdef __cplusplus
template <class A, class B> inline auto min(A a, B b) -> decltype(a < b ? a : b) { return a < b ? a : b; }
template <class A, class B> inline auto max(A a, B b) -> decltype(a > b ? a : b) { return a > b ? a : b; }
#endif

// ltoa: newlib has no ltoa. Bounded to 33 chars (base 2 worst case + sign + NUL is the caller's job, as on Arduino).
inline char *ltoa(long v, char *buf, int base) {
    if (base < 2 || base > 36) { buf[0] = 0; return buf; }
    char tmp[34]; int i = 0; bool neg = v < 0 && base == 10;
    unsigned long u = neg ? 0UL - (unsigned long)v : (unsigned long)v;
    do { int d = (int)(u % (unsigned)base); tmp[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); u /= (unsigned)base; } while (u && i < 33);
    int o = 0; if (neg) buf[o++] = '-';
    while (i) buf[o++] = tmp[--i];
    buf[o] = 0; return buf;
}

#ifndef PROGMEM
#define PROGMEM
#endif

class HardwareSerialShim : public Stream {
public:
    size_t write(uint8_t c) override;
    size_t write(const uint8_t *buf, size_t n) override;
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    int printf(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
};
extern HardwareSerialShim Serial;
#endif // __cplusplus
