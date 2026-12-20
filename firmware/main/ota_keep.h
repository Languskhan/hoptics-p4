// Keep or roll back a version that has just arrived over Wi-Fi: the pure rule (no ESP-IDF calls), shared by
// main.cpp and the host tests. Called once a second; t_s = seconds since the check started.
//  - before 20 s: wait (let everything start)
//  - radio or screen missing: roll back
//  - no Wi-Fi network set up, or Wi-Fi joined and the dashboard serving: keep
//  - Wi-Fi not joined by 90 s but the Wi-Fi chip answers: the network is down, out of range or slow to give an
//    address. Not this version's fault: keep it.
//  - at 120 s: the chip never answered this version (net.cpp retries its start in between), or Wi-Fi joined but
//    the dashboard is not serving: roll back
#pragma once
#include <stdbool.h>

enum { OTAK_WAIT = 0, OTAK_KEEP, OTAK_KEEP_NET, OTAK_BAD_RADIO, OTAK_BAD_SCREEN, OTAK_BAD_CHIP, OTAK_BAD_WEB };
#define OTAK_MIN_S 20
#define OTAK_WIFI_S 90
#define OTAK_WEB_S 120

static inline int ota_keep_verdict(int t_s, bool radio, bool screen, bool wifi_set_up, bool chip_ok, bool joined, bool serving) {
    if (t_s < OTAK_MIN_S) return OTAK_WAIT;
    if (!radio) return OTAK_BAD_RADIO;
    if (!screen) return OTAK_BAD_SCREEN;
    if (!wifi_set_up || (joined && serving)) return OTAK_KEEP;
    if (t_s < OTAK_WIFI_S) return OTAK_WAIT;
    if (chip_ok && !joined) return OTAK_KEEP_NET;
    if (t_s < OTAK_WEB_S) return OTAK_WAIT;
    return chip_ok ? OTAK_BAD_WEB : OTAK_BAD_CHIP;
}
static inline const char *ota_keep_name(int v) {
    switch (v) {
    case OTAK_KEEP: return "radio, screen and Wi-Fi are back";
    case OTAK_KEEP_NET: return "Wi-Fi not joined, but the chip answers: the network, not this version";
    case OTAK_BAD_RADIO: return "radio not found";
    case OTAK_BAD_SCREEN: return "screen did not start";
    case OTAK_BAD_CHIP: return "the Wi-Fi chip never answered";
    case OTAK_BAD_WEB: return "Wi-Fi joined but the dashboard did not start";
    default: return "still checking";
    }
}
