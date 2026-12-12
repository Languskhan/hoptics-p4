// Hoptics Bench - SX1262 receive-only test on the SMF MeshCore settings.
// Never transmits. Every byte from the air is treated as hostile: all parsing is bounds-checked.
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <RadioLib.h>
#include "bench.h"

static const char *TAG = "LORA";

// CrowPanel Advanced 10.1" board V1.2/V1.3 wireless socket (Elecrow V1.2 BSP + PCB silkscreen)
#define PIN_SCK 8
#define PIN_MISO 7
#define PIN_MOSI 6
#define PIN_NSS 10
#define PIN_BUSY 9
#define PIN_DIO1 27
#define PIN_NRST 28

// SMF preset (sacmesh.org/guides/smf-radio-settings, same as Hoptics-MC)
#define SMF_FREQ 909.875f
#define SMF_BW 62.5f
#define SMF_SF 9
#define SMF_CR 5
#define MC_SYNC 0x12      // MeshCore private sync word
#define MC_PREAMBLE 16    // MeshCore uses 16 symbols at SF>8
#define TCXO_V 1.6f       // Elecrow module TCXO voltage

// ---------------- minimal ESP-IDF HAL for RadioLib ----------------
static void (*s_isr_cb)(void) = nullptr;
static void IRAM_ATTR isr_tramp(void *) { if (s_isr_cb) s_isr_cb(); }

class P4Hal : public RadioLibHal {
public:
    P4Hal() : RadioLibHal(GPIO_MODE_INPUT, GPIO_MODE_OUTPUT, 0, 1, GPIO_INTR_POSEDGE, GPIO_INTR_NEGEDGE) {}
    void init() override { spiBegin(); }
    void term() override { spiEnd(); }
    void pinMode(uint32_t pin, uint32_t mode) override {
        if (pin == RADIOLIB_NC) return;
        gpio_config_t c = {};
        c.pin_bit_mask = 1ULL << pin;
        c.mode = (gpio_mode_t)mode;
        gpio_config(&c);
    }
    void digitalWrite(uint32_t pin, uint32_t v) override { if (pin != RADIOLIB_NC) gpio_set_level((gpio_num_t)pin, v); }
    uint32_t digitalRead(uint32_t pin) override { return pin == RADIOLIB_NC ? 0 : gpio_get_level((gpio_num_t)pin); }
    void attachInterrupt(uint32_t pin, void (*cb)(void), uint32_t mode) override {
        if (pin == RADIOLIB_NC) return;
        s_isr_cb = cb;
        esp_err_t e = gpio_install_isr_service(0);
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return;
        gpio_set_intr_type((gpio_num_t)pin, (gpio_int_type_t)(mode & 0x7));
        gpio_isr_handler_add((gpio_num_t)pin, isr_tramp, nullptr);
        gpio_intr_enable((gpio_num_t)pin);
    }
    void detachInterrupt(uint32_t pin) override {
        if (pin == RADIOLIB_NC) return;
        gpio_isr_handler_remove((gpio_num_t)pin);
        gpio_set_intr_type((gpio_num_t)pin, GPIO_INTR_DISABLE);
    }
    void delay(RadioLibTime_t ms) override { vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); }
    void delayMicroseconds(RadioLibTime_t us) override { esp_rom_delay_us(us); }
    RadioLibTime_t millis() override { return (RadioLibTime_t)(esp_timer_get_time() / 1000ULL); }
    RadioLibTime_t micros() override { return (RadioLibTime_t)esp_timer_get_time(); }
    long pulseIn(uint32_t pin, uint32_t state, RadioLibTime_t timeout) override {
        RadioLibTime_t t0 = micros();
        while (digitalRead(pin) == state) if (micros() - t0 > timeout) return 0;
        return micros() - t0;
    }
    void spiBegin() override {
        if (dev) return;
        spi_bus_config_t b = {};
        b.mosi_io_num = PIN_MOSI; b.miso_io_num = PIN_MISO; b.sclk_io_num = PIN_SCK;
        b.quadwp_io_num = -1; b.quadhd_io_num = -1; b.max_transfer_sz = 512;
        ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &b, SPI_DMA_CH_AUTO));
        spi_device_interface_config_t d = {};
        d.clock_speed_hz = 8 * 1000 * 1000; d.mode = 0; d.spics_io_num = -1; d.queue_size = 1;
        ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &d, &dev));
    }
    void spiBeginTransaction() override {}
    void spiTransfer(uint8_t *out, size_t len, uint8_t *in) override {
        spi_transaction_t t = {};
        t.length = len * 8; t.tx_buffer = out; t.rx_buffer = in; t.rxlength = in ? len * 8 : 0;
        spi_device_polling_transmit(dev, &t);
    }
    void spiEndTransaction() override {}
    void spiEnd() override {
        if (!dev) return;
        spi_bus_remove_device(dev); dev = nullptr;
        spi_bus_free(SPI2_HOST);
    }
private:
    spi_device_handle_t dev = nullptr;
};

static P4Hal s_hal;
static Module s_mod(&s_hal, PIN_NSS, PIN_DIO1, PIN_NRST, PIN_BUSY);
static SX1262 s_radio(&s_mod);
static volatile bool s_rx_flag = false;
static void IRAM_ATTR on_dio1(void) { s_rx_flag = true; }

// ---------------- safe MeshCore header decode ----------------
static void clean_copy(char *dst, size_t dst_sz, const uint8_t *src, size_t n) {
    if (dst_sz == 0) return;
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < dst_sz; i++) {
        uint8_t c = src[i];
        if (c == 0) break;
        dst[o++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';   // no control chars, no UTF-8 (font has no glyphs)
    }
    dst[o] = 0;
}

static void decode(const uint8_t *b, size_t len, pkt_t *p) {
    p->valid = false; p->via[0] = 0; p->who[0] = 0; p->hops = 0; p->hash_size = 0;
    if (len < 2) return;
    size_t i = 0;
    uint8_t h = b[i++];
    p->route = h & 0x03; p->ptype = (h >> 2) & 0x0F; p->ver = (h >> 6) & 0x03;
    if (p->route == 0 || p->route == 3) {               // transport codes present
        if (i + 4 > len) return;
        i += 4;
    }
    if (i >= len) return;
    uint8_t pl = b[i++];
    uint8_t hs = (pl >> 6) + 1, cnt = pl & 63;
    if (hs == 4) return;                                 // reserved
    size_t bl = (size_t)cnt * hs;
    if (bl > 64 || i + bl > len) return;
    p->hash_size = hs; p->hops = cnt;
    if (cnt > 0) {
        const uint8_t *last = b + i + bl - hs;
        for (int k = 0; k < hs; k++) snprintf(p->via + 2 * k, 3, "%02X", last[k]);
    }
    i += bl;
    const uint8_t *pay = b + i; size_t plen = len - i;
    p->valid = true;
    switch (p->ptype) {
    case 0x04: {                                         // ADVERT: pubkey32 ts4 sig64 appdata
        const size_t base = 32 + 4 + 64;
        if (plen < base + 1) break;
        const uint8_t *ad = pay + base; size_t adl = plen - base;
        if (adl > 32) adl = 32;                          // MAX_ADVERT_DATA_SIZE
        uint8_t fl = ad[0]; size_t j = 1;
        if (fl & 0x10) j += 8;                           // lat/lon
        if (fl & 0x20) j += 2;
        if (fl & 0x40) j += 2;
        static const char *types[] = {"?", "chat", "rptr", "room", "sens"};
        uint8_t t = fl & 0x0F;
        char name[33] = "";
        if ((fl & 0x80) && j < adl) clean_copy(name, sizeof name, ad + j, adl - j);
        snprintf(p->who, sizeof p->who, "%s %02X%02X %s", t <= 4 ? types[t] : "?", pay[0], pay[1], name);
        break;
    }
    case 0x05: case 0x06:                                // group text/data: channel hash
        if (plen >= 1) snprintf(p->who, sizeof p->who, "chan %02X", pay[0]);
        break;
    case 0x00: case 0x01: case 0x02: case 0x08:          // dest/src hashes
        if (plen >= 2) snprintf(p->who, sizeof p->who, "%02X>%02X", pay[1], pay[0]);
        break;
    default: break;
    }
}

static const char *ptype_name(uint8_t t) {
    static const char *n[16] = {"REQ", "RESP", "TXT", "ACK", "ADVERT", "GRP_TXT", "GRP_DAT", "ANON",
                                "PATH", "TRACE", "MULTI", "CTRL", "t12", "t13", "t14", "RAW"};
    return n[t & 15];
}
static const char *route_name(uint8_t r) {
    static const char *n[4] = {"T-FLOOD", "FLOOD", "DIRECT", "T-DIRECT"};
    return n[r & 3];
}

// ---------------- task ----------------
extern "C" void radio_task(void *arg) {
    row_set(ROW_LORA, ST_WAIT, "Starting SX1262...");
    int16_t st = s_radio.begin(SMF_FREQ, SMF_BW, SMF_SF, SMF_CR, MC_SYNC, 10, MC_PREAMBLE, TCXO_V, false);
    if (st != RADIOLIB_ERR_NONE) {
        ESP_LOGE(TAG, "begin failed: %d", st);
        row_set(ROW_LORA, ST_FAIL, "SX1262 not responding (RadioLib %d). Module seated? Pins 27/28?", st);
        vTaskDelete(NULL);
    }
    s_radio.setCurrentLimit(140);
    s_radio.setRxBoostedGainMode(true);
    s_radio.setCRC(true);
    s_radio.setDio1Action(on_dio1);
    st = s_radio.startReceive();
    ESP_LOGI(TAG, "SX1262 up: %.3f MHz BW %.1f SF%d CR4/%d sync 0x%02X, RX only (start=%d)",
             SMF_FREQ, SMF_BW, SMF_SF, SMF_CR, MC_SYNC, st);
    row_set(ROW_LORA, ST_PASS, "SX1262 OK, TCXO 1.6V, listening SMF 909.875/62.5/SF9 (RX only)");

    uint8_t buf[256];
    float nf_samples[25]; int nf_n = 0;
    int64_t t_nf = 0;
    const int64_t t_start = esp_timer_get_time();
    for (;;) {
        if (s_rx_flag) {
            s_rx_flag = false;
            size_t len = s_radio.getPacketLength();
            if (len > sizeof buf) len = sizeof buf;
            int16_t r = s_radio.readData(buf, len);
            pkt_t p = {};
            p.t_s = (uint32_t)(esp_timer_get_time() / 1000000);
            p.len = (uint16_t)len;
            p.rssi = s_radio.getRSSI(); p.snr = s_radio.getSNR(); p.ferr_hz = s_radio.getFrequencyError();
            p.airtime_ms = (uint32_t)(s_radio.getTimeOnAir(len) / 1000);
            s_radio.startReceive();
            xSemaphoreTake(g.lock, portMAX_DELAY);
            g.airtime_total_ms += p.airtime_ms;
            if (r == RADIOLIB_ERR_CRC_MISMATCH) { g.rx_crc++; xSemaphoreGive(g.lock); ESP_LOGW(TAG, "CRC error, RSSI %.1f", p.rssi); continue; }
            if (r != RADIOLIB_ERR_NONE) { xSemaphoreGive(g.lock); ESP_LOGW(TAG, "read err %d", r); continue; }
            decode(buf, len, &p);
            if (!p.valid) g.rx_bad_hdr++;
            g.rx_ok++;
            if (g.rx_ok == 1 || p.rssi > g.rssi_best) g.rssi_best = p.rssi;
            if (g.rx_ok == 1 || p.snr > g.snr_best) g.snr_best = p.snr;
            g.pkts[g.pkt_head] = p; g.pkt_head = (g.pkt_head + 1) % PKT_HIST; g.pkt_total++;
            xSemaphoreGive(g.lock);
            ESP_LOGI(TAG, "#%lu %s %s v%d hops=%d hash=%dB via=%s len=%u RSSI=%.1f SNR=%.1f ferr=%.0fHz air=%lums %s",
                     (unsigned long)g.rx_ok, route_name(p.route), ptype_name(p.ptype), p.ver, p.hops, p.hash_size,
                     p.via[0] ? p.via : "-", p.len, p.rssi, p.snr, p.ferr_hz, (unsigned long)p.airtime_ms, p.who);
        }
        // noise floor: instantaneous RSSI every 200 ms, 25th percentile of 25 samples (5 s)
        int64_t now = esp_timer_get_time();
        if (now - t_nf > 200000) {
            t_nf = now;
            float v = s_radio.getRSSI(false);
            if (v < 0 && v > -160) nf_samples[nf_n++] = v;
            if (nf_n == 25) {
                for (int a = 1; a < 25; a++) { float k = nf_samples[a]; int b = a - 1; while (b >= 0 && nf_samples[b] > k) { nf_samples[b + 1] = nf_samples[b]; b--; } nf_samples[b + 1] = k; }
                float nf = nf_samples[6];
                nf_n = 0;
                xSemaphoreTake(g.lock, portMAX_DELAY);
                if (g.nf_count == 0 || nf < g.nf_min) g.nf_min = nf;
                if (g.nf_count == 0 || nf > g.nf_max) g.nf_max = nf;
                g.nf_now = nf;
                memmove(g.nf_hist, g.nf_hist + 1, sizeof(int16_t) * (NF_HIST - 1));
                g.nf_hist[NF_HIST - 1] = (int16_t)lroundf(nf);
                g.nf_count++;
                float up = (float)(now - t_start) / 1000.0f;
                float busy = up > 0 ? 100.0f * g.airtime_total_ms / up : 0;
                xSemaphoreGive(g.lock);
                if (g.nf_count % 12 == 1)
                    ESP_LOGI(TAG, "noise floor %.1f dBm (min %.1f max %.1f) | pkts %lu crc %lu | channel busy %.2f%%",
                             nf, g.nf_min, g.nf_max, (unsigned long)g.rx_ok, (unsigned long)g.rx_crc, busy);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
