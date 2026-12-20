#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"
// The simulator is single-threaded: the lock always succeeds.
static inline bool lvgl_port_lock(uint32_t timeout_ms) { (void)timeout_ms; return true; }
static inline void lvgl_port_unlock(void) {}
