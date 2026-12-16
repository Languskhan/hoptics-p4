// Hoptics P4 network: Wi-Fi station through the onboard ESP32-C6 (ESP-Hosted over SDIO).
// All Wi-Fi calls run on one net task; the UI only posts requests and reads a copied status.
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define NET_SCAN_MAX 24

typedef struct {
    bool enabled;        // user setting (saved)
    bool connected;      // has an IP address
    bool have_creds;
    bool scanning;
    bool chip_ok;        // the Wi-Fi driver started and the C6 has reported back (an event) since: the chip works
    char ssid[33];
    char ip[16];
    char note[48];       // last problem, plain words ("" if none)
    uint32_t drops;      // times Wi-Fi dropped since boot
    uint32_t rejoins;    // times the uplink watchdog asked for a fresh join
    int8_t rssi;         // [C] signal of the joined network in dBm, 0 = unknown (polled every 10 s while connected)
} net_status_t;

typedef struct { char ssid[33]; int8_t rssi; uint8_t auth; bool secure_ok; } net_ap_t;

#ifdef __cplusplus
extern "C" {
#endif
void net_start(void);                            // load settings; connects if Wi-Fi is enabled
void net_set_enabled(bool on);
void net_scan(void);                             // async; results via net_scan_results
int  net_scan_results(net_ap_t *out, int max);   // -1 while a scan is running
void net_connect(const char *ssid, const char *pass);   // saves and connects
void net_forget(void);
void net_rejoin(void);                           // drop and rejoin the saved network (uplink watchdog)
void net_get_status(net_status_t *out);
#ifdef __cplusplus
}
#endif
