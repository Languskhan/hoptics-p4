// Hoptics Bench - GPS on the UART1 header, spare-GPIO header check, STC8 power-MCU read.
// GPS: input is hostile -> fixed buffers, checksum verified, every field bounded.
// GPIO: input-only pull-up / pull-down test, never drives a pin (safe with anything plugged in).
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "driver/uart.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "bench.h"

static const char *TAG = "EXTRA";

// ---- UART1 header (J2 "UART1" on the PCB): pin1 RXD1=GPIO48, pin2 TXD1=GPIO47, 3V3, GND
#define GPS_UART UART_NUM_1
#define GPS_RX 48
#define GPS_TX 47

static bool nmea_checksum_ok(const char *s) {
    // s starts with '$', ends before CR/LF
    const char *star = strchr(s, '*');
    if (!star || star - s < 2 || strlen(star) < 3) return false;
    uint8_t c = 0;
    for (const char *p = s + 1; p < star; p++) c ^= (uint8_t)*p;
    char hx[3] = {star[1], star[2], 0};
    char *end = NULL;
    long v = strtol(hx, &end, 16);
    return end == hx + 2 && v == c;
}

// split into at most 20 fields, in place
static int fields(char *s, char **f, int max) {
    int n = 0;
    char *star = strchr(s, '*'); if (star) *star = 0;
    f[n++] = s;
    for (char *p = s; *p && n < max; p++) if (*p == ',') { *p = 0; f[n++] = p + 1; }
    return n;
}

static double nmea_deg(const char *v, const char *hemi) {
    if (!v || strlen(v) < 4) return 0;
    double raw = atof(v);
    int deg = (int)(raw / 100);
    double d = deg + (raw - deg * 100) / 60.0;
    if (hemi && (*hemi == 'S' || *hemi == 'W')) d = -d;
    return d;
}

typedef struct { uint32_t sentences, bad_ck; int fix, sats_used, sats_view; float hdop, alt; double lat, lon;
                 char utc[10], talkers[24]; int baud; } gps_t;
static gps_t s_gps;

static void parse_line(char *line) {
    if (line[0] != '$' || strlen(line) < 7) return;
    if (!nmea_checksum_ok(line)) { s_gps.bad_ck++; return; }
    s_gps.sentences++;
    char tk[3] = {line[1], line[2], 0};                                 // GP, GN, GL, GA, BD...
    if (!strstr(s_gps.talkers, tk) && strlen(s_gps.talkers) + 3 < sizeof s_gps.talkers) {
        strcat(s_gps.talkers, tk); strcat(s_gps.talkers, " ");
    }
    char *f[22]; int n = fields(line, f, 22);
    const char *type = f[0] + 3;
    if (!strcmp(type, "GGA") && n >= 10) {
        s_gps.fix = atoi(f[6]); s_gps.sats_used = atoi(f[7]); s_gps.hdop = atof(f[8]); s_gps.alt = atof(f[9]);
        if (s_gps.fix > 0) { s_gps.lat = nmea_deg(f[2], f[3]); s_gps.lon = nmea_deg(f[4], f[5]); }
        if (strlen(f[1]) >= 6) snprintf(s_gps.utc, sizeof s_gps.utc, "%.2s:%.2s:%.2s", f[1], f[1] + 2, f[1] + 4);
    } else if (!strcmp(type, "GSV") && n >= 4 && !strcmp(f[2], "1")) {
        // each constellation (GP, GL, GA, BD/GB) reports its own count: keep one per talker, show the total
        static const char *tks[] = {"GP", "GL", "GA", "BD", "GB", "GQ"};
        static int per[6];
        int v = atoi(f[3]);
        for (int i = 0; i < 6; i++) if (!strcmp(tk, tks[i]) && v >= 0 && v < 100) per[i] = v;
        int sum = 0; for (int i = 0; i < 6; i++) sum += per[i];
        s_gps.sats_view = sum;
    }
}

static void gps_task(void *) {
    static const int bauds[] = {9600, 38400, 115200, 57600, 4800};
    uart_config_t c = {};
    c.data_bits = UART_DATA_8_BITS; c.parity = UART_PARITY_DISABLE; c.stop_bits = UART_STOP_BITS_1;
    c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE; c.source_clk = UART_SCLK_DEFAULT;
    c.baud_rate = 9600;
    if (uart_driver_install(GPS_UART, 2048, 0, 0, NULL, 0) != ESP_OK || uart_param_config(GPS_UART, &c) != ESP_OK ||
        uart_set_pin(GPS_UART, GPS_TX, GPS_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
        row_set(ROW_GPS, ST_FAIL, "UART1 init failed"); vTaskDelete(NULL);
    }
    row_set(ROW_GPS, ST_WAIT, "Looking for NMEA on UART1 (GPIO48 RX / 47 TX)...");
    // auto-baud: listen 2.5 s per rate for a valid checksummed sentence
    char line[100]; size_t ll = 0; uint8_t buf[256];
    for (int b = 0; b < (int)(sizeof bauds / sizeof bauds[0]) && !s_gps.baud; b++) {
        uart_set_baudrate(GPS_UART, bauds[b]); uart_flush_input(GPS_UART);
        int64_t t0 = esp_timer_get_time(); ll = 0;
        while (esp_timer_get_time() - t0 < 2500000 && !s_gps.baud) {
            int r = uart_read_bytes(GPS_UART, buf, sizeof buf, pdMS_TO_TICKS(100));
            for (int i = 0; i < r; i++) {
                char ch = (char)buf[i];
                if (ch == '$') ll = 0;
                if (ch == '\r' || ch == '\n') { line[ll] = 0; if (ll > 6 && line[0] == '$' && nmea_checksum_ok(line)) s_gps.baud = bauds[b]; ll = 0; }
                else if (ll + 1 < sizeof line) line[ll++] = ch;
            }
        }
    }
    if (!s_gps.baud) {
        row_set(ROW_GPS, ST_WARN, "No NMEA at 4800-115200 baud. GPS TX -> header pin 1 (RX1)? Powered?");
        uart_driver_delete(GPS_UART); vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "GPS found at %d baud", s_gps.baud);
    ll = 0;
    int64_t last_ui = 0;
    for (;;) {
        int r = uart_read_bytes(GPS_UART, buf, sizeof buf, pdMS_TO_TICKS(200));
        for (int i = 0; i < r; i++) {
            char ch = (char)buf[i];
            if (ch == '$') ll = 0;
            if (ch == '\r' || ch == '\n') { line[ll] = 0; if (ll) parse_line(line); ll = 0; }
            else if (ll + 1 < sizeof line) line[ll++] = ch;
            else ll = 0;                                                  // overlong line: drop it
        }
        int64_t now = esp_timer_get_time();
        if (now - last_ui > 2000000) {
            last_ui = now;
            if (s_gps.fix > 0)
                row_set(ROW_GPS, ST_PASS, "%d baud, FIX %d | %d sats used / %d seen, HDOP %.1f, alt %.0f m | %s UTC | %s",
                        s_gps.baud, s_gps.fix, s_gps.sats_used, s_gps.sats_view, s_gps.hdop, s_gps.alt, s_gps.utc, s_gps.talkers);
            else
                row_set(ROW_GPS, ST_INFO, "%d baud, talking (%lu sentences, %lu bad) | no fix yet, %d sats seen | %s",
                        s_gps.baud, (unsigned long)s_gps.sentences, (unsigned long)s_gps.bad_ck, s_gps.sats_view, s_gps.talkers);
            if (s_gps.fix > 0) ESP_LOGI(TAG, "GPS fix lat %.5f lon %.5f", s_gps.lat, s_gps.lon);   // serial only, not on screen
        }
    }
}

// ---- 2x12 expansion header (J7): free GPIO. IO54/53 are free on V1.2+ (LoRa moved to 27/28).
static const int HDR_PINS[] = {2, 3, 4, 5, 25, 49, 50, 51, 52, 53, 54};

static void test_header(void) {
    char ok[96] = "", odd[96] = ""; int nok = 0, nodd = 0;
    for (int pin : HDR_PINS) {
        gpio_config_t c = {}; c.pin_bit_mask = 1ULL << pin; c.mode = GPIO_MODE_INPUT;
        c.pull_up_en = GPIO_PULLUP_ENABLE; gpio_config(&c); vTaskDelay(pdMS_TO_TICKS(3));
        int hi = gpio_get_level((gpio_num_t)pin);
        c.pull_up_en = GPIO_PULLUP_DISABLE; c.pull_down_en = GPIO_PULLDOWN_ENABLE; gpio_config(&c); vTaskDelay(pdMS_TO_TICKS(3));
        int lo = gpio_get_level((gpio_num_t)pin);
        c.pull_down_en = GPIO_PULLDOWN_DISABLE; gpio_config(&c);                 // leave floating input
        char *dst = (hi == 1 && lo == 0) ? ok : odd;
        size_t l = strlen(dst);
        snprintf(dst + l, 96 - l, "%d%s ", pin, (hi == 1 && lo == 0) ? "" : (hi ? "(H)" : "(L)"));
        if (hi == 1 && lo == 0) nok++; else nodd++;
    }
    row_set(ROW_GPIO, nodd ? ST_INFO : ST_PASS, "%d free: %s%s%s", nok, ok, nodd ? "| in use/stuck: " : "", nodd ? odd : "");
}

// ---- STC8H1K08 power MCU on the 3V3 I2C side (0x2F): battery ADC, charge status, LEDs.
// Protocol is unpublished, so READ ONLY: one plain read, nothing is ever written to it.
static void test_stc8(i2c_master_bus_handle_t bus) {
    i2c_device_config_t d = {}; d.dev_addr_length = I2C_ADDR_BIT_LEN_7; d.device_address = 0x2F; d.scl_speed_hz = 100000;
    i2c_master_dev_handle_t h;
    if (i2c_master_bus_add_device(bus, &d, &h) != ESP_OK) { row_set(ROW_POWER, ST_WARN, "could not add 0x2F"); return; }
    uint8_t b[8] = {0};
    esp_err_t e = i2c_master_receive(h, b, sizeof b, 100);
    i2c_master_bus_rm_device(h);
    if (e != ESP_OK) row_set(ROW_POWER, ST_INFO, "STC8H1K08 at 0x2F (battery/charge MCU), read: %s", esp_err_to_name(e));
    else row_set(ROW_POWER, ST_INFO, "STC8H1K08 at 0x2F (battery ADC, charge LEDs). Raw: %02X %02X %02X %02X %02X %02X %02X %02X",
                 b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
}

extern "C" void extras_start(i2c_master_bus_handle_t bus) {
    test_header();
    if (bus) test_stc8(bus);
    xTaskCreate(gps_task, "gps", 4096, NULL, 3, NULL);
}
