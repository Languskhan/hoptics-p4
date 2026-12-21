// Stand-in for the simulator: mbedtls_platform_zeroize as a plain wipe the compiler can't drop.
#pragma once
#include <stddef.h>
static inline void mbedtls_platform_zeroize(void *p, size_t n) { volatile unsigned char *v = (volatile unsigned char *)p; while (n--) *v++ = 0; }
