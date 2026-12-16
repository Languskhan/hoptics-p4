// Small pure helpers for the packet "reach" view (no LVGL, no MeshCore), so the host tests can check them.
#pragma once
#include <math.h>
#include <stdint.h>

// LoRa time on air in ms (Semtech AN1200.13 / SX1262 datasheet formula, same as RadioLib's getTimeOnAir for SF7-12):
// explicit header, CRC on, coding rate 4/cr (cr 5..8), low-data-rate optimisation when a symbol lasts >= 16 ms.
// MeshCore uses a 16-symbol preamble at SF9 and up (32 below), see RadioLibWrapper::preambleLengthForSF.
static inline double hx_lora_toa_ms(int len, int sf, double bw_khz, int cr, int preamble) {
    if (len < 0 || sf < 7 || sf > 12 || bw_khz <= 0 || cr < 5 || cr > 8 || preamble < 0) return 0;
    double tsym = (double)(1 << sf) / bw_khz;                           // ms
    int de = tsym >= 16.0 ? 1 : 0;
    int num = 8 * len - 4 * sf + 28 + 16;                                // + 16 for CRC, header explicit (IH = 0)
    int den = 4 * (sf - 2 * de);
    int blocks = num > 0 ? (num + den - 1) / den : 0;
    double nsym = 8 + blocks * cr;                                       // each block is (CR + 4) = cr symbols
    return (preamble + 4.25) * tsym + nsym * tsym;
}

// SNR margin above the demodulation floor for a spreading factor (Semtech: SF7 -7.5 dB ... SF12 -20 dB).
static inline double hx_snr_floor(int sf) { return sf < 7 ? -5.0 : sf > 12 ? -20.0 : -7.5 - 2.5 * (sf - 7); }
// Plain-language word for a received SNR at a spreading factor.
static inline const char *hx_snr_word(double snr, int sf) {
    double m = snr - hx_snr_floor(sf);
    // at SF9 the first two steps are the SNR colour thresholds used elsewhere (snr_color: 0 and -7 dB): "good" >= 0,
    // "okay" -7..0; below -7 is split into "weak" (down to -10.5) and "at the edge"
    return m >= 12.5 ? "good" : m >= 5.5 ? "okay" : m >= 2 ? "weak" : "at the edge";
}
