// Screen sleep and night dim: the pure rules (no LVGL, no hardware), shared by ui_power.cpp and the host tests.
#pragma once
#include <stdint.h>
#include <stdbool.h>

enum { PW_AWAKE = 0, PW_DIM, PW_OFF };

// Choices offered on the Display card. Stored in NVS as the value itself and checked against these lists on load.
static const uint8_t PW_DIM_MIN[] = {0, 1, 2, 5, 10, 30};     // dim after N minutes idle, 0 = never (default 5)
static const uint8_t PW_OFF_MIN[] = {0, 10, 30, 60};          // screen off after N minutes idle, 0 = never (default)
static const uint8_t PW_DIM_PCT[] = {5, 10, 20, 30};          // dim level in % (default 10)
#define PW_N(a) ((int)(sizeof(a) / sizeof((a)[0])))

static inline bool pw_allowed(const uint8_t *list, int n, uint8_t v) { for (int i = 0; i < n; i++) if (list[i] == v) return true; return false; }

// What the screen should be doing after idle_s seconds without a touch. Screen off is only allowed when a touch
// panel was found (can_off): with no way to wake it, an off screen could only come back on a message.
static inline int pw_state(uint32_t idle_s, uint8_t dim_min, uint8_t off_min, bool can_off) {
    if (can_off && off_min && idle_s >= (uint32_t)off_min * 60u) return PW_OFF;
    if (dim_min && idle_s >= (uint32_t)dim_min * 60u) return PW_DIM;
    return PW_AWAKE;
}

// Night hours: [from, to) in local hours 0..23, may wrap past midnight. from == to, or an unknown hour (< 0), is never.
static inline bool pw_night(int hour, int from, int to) {
    if (hour < 0 || hour > 23 || from < 0 || from > 23 || to < 0 || to > 23 || from == to) return false;
    return from < to ? (hour >= from && hour < to) : (hour >= from || hour < to);
}

// Backlight percent for a state. The dim level is never brighter than the normal brightness, and only OFF is 0.
static inline uint8_t pw_level(int state, uint8_t normal, uint8_t dim, bool night) {
    if (normal < 5) normal = 5;
    if (normal > 100) normal = 100;
    uint8_t d = dim < 5 ? 5 : dim > normal ? normal : dim;
    if (state == PW_OFF) return 0;
    if (state == PW_DIM || night) return d;
    return normal;
}
