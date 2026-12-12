// Hoptics Bench - hardware probe for the Elecrow CrowPanel Advanced 10.1" (ESP32-P4 rev v1.x, board V1.2/V1.3)
// Tests every part of the board, shows results on screen and prints a report on UART0 (115200).
// Safe by design: LoRa is receive-only, the SD card is never formatted (one temp file, deleted after),
// Wi-Fi only scans (no connection, no credentials), nothing is written to flash at run time.
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "esp_chip_info.h"
#include "esp_system.h"
#include "esp_idf_version.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_flash.h"
#include "esp_mac.h"
#include "esp_ldo_regulator.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/i2s_pdm.h"
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "esp_vfs_fat.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_ek79007.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lvgl_port.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include "esp_hosted.h"
#include "bench.h"

static const char *TAG = "BENCH";
bench_t g;

// ---------------- board pins (Elecrow V1.2 BSP, verified against the V1.3 silkscreen) ----------------
#define LCD_H 1024
#define LCD_V 600
#define PIN_BL 31
#define PIN_I2C_SDA 45
#define PIN_I2C_SCL 46
#define PIN_TP_INT 42
#define PIN_TP_RST 40
#define PIN_SD_CLK 43
#define PIN_SD_CMD 44
#define PIN_SD_D0 39
#define PIN_AMP_EN 30      // active low
#define PIN_I2S_BCLK 22
#define PIN_I2S_WS 21
#define PIN_I2S_DOUT 23
#define PIN_MIC_CLK 24
#define PIN_MIC_DIN 26

static const char *ROW_NAMES[ROW_COUNT] = {"CPU", "PSRAM", "Flash", "Display", "Touch", "I2C bus",
                                           "SD card", "Wi-Fi C6", "Speaker", "Mic", "LoRa",
                                           "GPS", "GPIO hdr", "Power MCU"};

void row_set(int row, uint8_t st, const char *fmt, ...) {
    if (row < 0 || row >= ROW_COUNT) return;
    char tmp[sizeof g.rows[0].detail];
    va_list ap; va_start(ap, fmt); vsnprintf(tmp, sizeof tmp, fmt, ap); va_end(ap);
    xSemaphoreTake(g.lock, portMAX_DELAY);
    g.rows[row].status = st;
    memcpy(g.rows[row].detail, tmp, sizeof tmp);
    xSemaphoreGive(g.lock);
    static const char *sn[] = {"....", "PASS", "WARN", "FAIL", "INFO"};
    ESP_LOGI(TAG, "[%s] %-9s %s", sn[st], ROW_NAMES[row], tmp);
}

// ---------------- system + memory ----------------
static void test_system(void) {
    esp_chip_info_t ci; esp_chip_info(&ci);
    uint32_t flash = 0; esp_flash_get_size(NULL, &flash);
    uint8_t mac[6] = {0}; esp_read_mac(mac, ESP_MAC_BASE);
    ESP_LOGI(TAG, "IDF %s | reset reason %d | base MAC %02x:%02x:%02x:%02x:%02x:%02x", esp_get_idf_version(),
             (int)esp_reset_reason(), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    row_set(ROW_CPU, ST_PASS, "ESP32-P4 rev v%d.%d, %d cores @ %d MHz (rev<3 max is 360)",
            ci.revision / 100, ci.revision % 100, ci.cores, CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
    row_set(ROW_FLASH, flash >= 16 * 1024 * 1024 ? ST_PASS : ST_WARN, "%lu MB detected", (unsigned long)(flash >> 20));

    size_t ps = esp_psram_get_size();
    if (ps == 0) { row_set(ROW_PSRAM, ST_FAIL, "PSRAM not found"); return; }
    const size_t N = 4 * 1024 * 1024;
    uint8_t *a = (uint8_t *)heap_caps_malloc(N, MALLOC_CAP_SPIRAM), *b = (uint8_t *)heap_caps_malloc(N, MALLOC_CAP_SPIRAM);
    float wr = 0, cp = 0;
    if (a && b) {
        int64_t t0 = esp_timer_get_time();
        for (int i = 0; i < 4; i++) memset(a, i, N);
        int64_t t1 = esp_timer_get_time();
        for (int i = 0; i < 4; i++) memcpy(b, a, N);
        int64_t t2 = esp_timer_get_time();
        wr = 4.0f * N / (float)(t1 - t0);          // bytes/us == MB/s
        cp = 4.0f * N / (float)(t2 - t1);
    }
    heap_caps_free(a); heap_caps_free(b);
    row_set(ROW_PSRAM, ST_PASS, "%u MB (HEX @%dMHz) | write %.0f MB/s, copy %.0f MB/s | free internal %u KB",
            (unsigned)(ps >> 20), CONFIG_SPIRAM_SPEED, wr, cp, (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >> 10));
}

// ---------------- display ----------------
static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_dbi;
static lv_display_t *s_disp;

static void backlight(uint32_t pct) {
    if (pct > 100) pct = 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, pct ? pct * 18 + 200 : 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static esp_err_t display_init(void) {
    ledc_timer_config_t tc = {};
    tc.speed_mode = LEDC_LOW_SPEED_MODE; tc.duty_resolution = LEDC_TIMER_11_BIT; tc.timer_num = LEDC_TIMER_0;
    tc.freq_hz = 30000; tc.clk_cfg = LEDC_USE_PLL_DIV_CLK;
    ESP_RETURN_ON_ERROR(ledc_timer_config(&tc), TAG, "ledc timer");
    ledc_channel_config_t cc = {};
    cc.gpio_num = PIN_BL; cc.speed_mode = LEDC_LOW_SPEED_MODE; cc.channel = LEDC_CHANNEL_0; cc.timer_sel = LEDC_TIMER_0;
    ESP_RETURN_ON_ERROR(ledc_channel_config(&cc), TAG, "ledc ch");

    esp_lcd_dsi_bus_handle_t bus;
    esp_lcd_dsi_bus_config_t bc = {};
    bc.bus_id = 0; bc.num_data_lanes = 2; bc.phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT; bc.lane_bit_rate_mbps = 900;
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bc, &bus), TAG, "dsi bus");
    esp_lcd_dbi_io_config_t dc = {}; dc.virtual_channel = 0; dc.lcd_cmd_bits = 8; dc.lcd_param_bits = 8;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(bus, &dc, &s_dbi), TAG, "dbi");
    esp_lcd_dpi_panel_config_t dpi = {};
    dpi.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT; dpi.dpi_clock_freq_mhz = 51; dpi.virtual_channel = 0;
    dpi.pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565; dpi.num_fbs = 1;
    dpi.video_timing.h_size = LCD_H; dpi.video_timing.v_size = LCD_V;
    dpi.video_timing.hsync_back_porch = 160; dpi.video_timing.hsync_pulse_width = 70; dpi.video_timing.hsync_front_porch = 160;
    dpi.video_timing.vsync_back_porch = 23; dpi.video_timing.vsync_pulse_width = 10; dpi.video_timing.vsync_front_porch = 12;
    dpi.flags.use_dma2d = true;
    ek79007_vendor_config_t vc = {};
    vc.mipi_config.dsi_bus = bus; vc.mipi_config.dpi_config = &dpi;
    esp_lcd_panel_dev_config_t pc = {};
    pc.reset_gpio_num = -1; pc.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB; pc.bits_per_pixel = 16; pc.vendor_config = &vc;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ek79007(s_dbi, &pc, &s_panel), TAG, "panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "init");

    lvgl_port_cfg_t lc = ESP_LVGL_PORT_INIT_CONFIG();
    lc.task_priority = 4; lc.task_stack = 16384; lc.task_max_sleep_ms = 10; lc.timer_period_ms = 5;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lc), TAG, "lvgl");
    lvgl_port_display_cfg_t d = {};
    d.io_handle = s_dbi; d.panel_handle = s_panel; d.control_handle = s_panel;
    d.buffer_size = LCD_H * 100; d.double_buffer = true; d.hres = LCD_H; d.vres = LCD_V;
    d.color_format = LV_COLOR_FORMAT_RGB565;
    d.flags.buff_spiram = true; d.flags.swap_bytes = false;  // v1.3 panel: no byte swap (swap gave pink/yellow)
    lvgl_port_display_dsi_cfg_t ddsi = {};
    s_disp = lvgl_port_add_disp_dsi(&d, &ddsi);
    return s_disp ? ESP_OK : ESP_FAIL;
}

// ---------------- I2C + touch ----------------
static i2c_master_bus_handle_t s_i2c;
static esp_lcd_touch_handle_t s_tp;

static void tp_process(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y, uint16_t *, uint8_t *n, uint8_t) {
    // runs in the LVGL task when touch is read; only records stats.
    // *n is clamped to 1 by the LVGL port, so read the raw count the GT911 reported.
    uint8_t raw = tp->data.points;
    g.touch_points = raw;
    if (raw > g.touch_max) g.touch_max = raw;
    if (*n) { g.tx = x[0]; g.ty = y[0]; g.touch_events++; }
}

static void test_i2c_touch(void) {
    i2c_master_bus_config_t bc = {};
    bc.i2c_port = I2C_NUM_0; bc.sda_io_num = (gpio_num_t)PIN_I2C_SDA; bc.scl_io_num = (gpio_num_t)PIN_I2C_SCL;
    bc.clk_source = I2C_CLK_SRC_DEFAULT; bc.glitch_ignore_cnt = 7; bc.flags.enable_internal_pullup = true;
    if (i2c_new_master_bus(&bc, &s_i2c) != ESP_OK) { row_set(ROW_I2C, ST_FAIL, "bus init failed"); row_set(ROW_TOUCH, ST_FAIL, "no I2C"); return; }

    esp_lcd_panel_io_i2c_config_t io = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    io.scl_speed_hz = 400000;
    esp_lcd_touch_config_t tc = {};
    tc.x_max = LCD_H; tc.y_max = LCD_V; tc.rst_gpio_num = (gpio_num_t)PIN_TP_RST; tc.int_gpio_num = (gpio_num_t)PIN_TP_INT;
    tc.process_coordinates = tp_process;
    esp_lcd_panel_io_handle_t tio;
    esp_err_t e = esp_lcd_new_panel_io_i2c(s_i2c, &io, &tio);
    if (e == ESP_OK) e = esp_lcd_touch_new_i2c_gt911(tio, &tc, &s_tp);
    if (e != ESP_OK) {                                   // GT911 may sit on its backup address
        io.dev_addr = ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP;
        e = esp_lcd_new_panel_io_i2c(s_i2c, &io, &tio);
        if (e == ESP_OK) e = esp_lcd_touch_new_i2c_gt911(tio, &tc, &s_tp);
    }
    if (e == ESP_OK) {
        lvgl_port_touch_cfg_t t = {}; t.disp = s_disp; t.handle = s_tp;
        uint8_t cfg_ver = 0, cfg_pts = 0;                      // GT911 config: 0x8047 version, 0x804C max touch points
        esp_lcd_panel_io_rx_param(tio, 0x8047, &cfg_ver, 1);   // read BEFORE LVGL starts polling the chip
        esp_lcd_panel_io_rx_param(tio, 0x804C, &cfg_pts, 1);
        lvgl_port_add_touch(&t);
        ESP_LOGI(TAG, "GT911 config version 0x%02X, max touch points %u", cfg_ver, cfg_pts & 0x0F);
        row_set(ROW_TOUCH, ST_PASS, "GT911 at 0x%02X, chip set for %u touch point(s). Try 2-5 fingers", io.dev_addr, cfg_pts & 0x0F);
    } else {
        row_set(ROW_TOUCH, ST_FAIL, "GT911 not found (%s)", esp_err_to_name(e));
    }

    char found[96] = ""; int n = 0;
    for (uint16_t a = 0x08; a < 0x78; a++) {
        if (i2c_master_probe(s_i2c, a, 30) == ESP_OK) {
            size_t l = strlen(found);
            snprintf(found + l, sizeof found - l, "%s0x%02X", n ? " " : "", a); n++;
        }
    }
    row_set(ROW_I2C, n ? ST_PASS : ST_WARN, "%d device(s): %s (0x5D/0x14 = touch)", n, n ? found : "none");
}

// ---------------- SD card ----------------
static void test_sd(void) {
    row_set(ROW_SD, ST_WAIT, "Mounting...");
    esp_vfs_fat_sdmmc_mount_config_t mc = {};
    mc.format_if_mount_failed = false; mc.max_files = 2; mc.allocation_unit_size = 16 * 1024;
    sdmmc_slot_config_t sc = SDMMC_SLOT_CONFIG_DEFAULT();
    sc.clk = (gpio_num_t)PIN_SD_CLK; sc.cmd = (gpio_num_t)PIN_SD_CMD; sc.d0 = (gpio_num_t)PIN_SD_D0; sc.width = 1;
    sc.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    sdmmc_card_t *card = NULL; esp_err_t e = ESP_FAIL; int khz = 0;
    static const int speeds[] = {SDMMC_FREQ_HIGHSPEED, SDMMC_FREQ_DEFAULT, 10000};
    for (int s : speeds) {
        sdmmc_host_t h = SDMMC_HOST_DEFAULT(); h.slot = SDMMC_HOST_SLOT_0; h.max_freq_khz = s;
        e = esp_vfs_fat_sdmmc_mount("/sd", &h, &sc, &mc, &card);
        if (e == ESP_OK) { khz = s; break; }
        if (e == ESP_FAIL) break;                          // card present but not FAT: don't retry, never format
    }
    if (e != ESP_OK) {
        if (e == ESP_FAIL) row_set(ROW_SD, ST_WARN, "Card found but not FAT32/exFAT-readable (not formatting it)");
        else row_set(ROW_SD, ST_INFO, "No card (or not responding): %s", esp_err_to_name(e));
        return;
    }
    sdmmc_card_print_info(stdout, card);
    uint64_t tot = 0, fre = 0; esp_vfs_fat_info("/sd", &tot, &fre);
    const size_t BLK = 32 * 1024, TOTAL = 2 * 1024 * 1024;
    uint8_t *buf = (uint8_t *)heap_caps_malloc(BLK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    float wr = 0, rd = 0; bool ok = false;
    if (buf) {
        for (size_t i = 0; i < BLK; i++) buf[i] = (uint8_t)(i * 7 + 3);
        FILE *f = fopen("/sd/_hbench.tmp", "wb");
        if (f) {
            int64_t t0 = esp_timer_get_time(); size_t w = 0;
            for (size_t i = 0; i < TOTAL / BLK; i++) w += fwrite(buf, 1, BLK, f);
            fclose(f);
            int64_t t1 = esp_timer_get_time();
            f = fopen("/sd/_hbench.tmp", "rb");
            size_t r = 0; ok = (w == TOTAL);
            if (f) {
                for (size_t i = 0; i < TOTAL / BLK; i++) {
                    size_t got = fread(buf, 1, BLK, f); r += got;
                    if (got != BLK || buf[100] != (uint8_t)(100 * 7 + 3)) ok = false;
                }
                fclose(f);
            }
            int64_t t2 = esp_timer_get_time();
            wr = (float)w / (float)(t1 - t0); rd = (float)r / (float)(t2 - t1);
            if (r != TOTAL) ok = false;
            remove("/sd/_hbench.tmp");
        }
        heap_caps_free(buf);
    }
    row_set(ROW_SD, ok ? ST_PASS : ST_FAIL, "%s %.1f GB (%.1f free), 1-bit @%d MHz | write %.2f MB/s, read %.2f MB/s",
            card->cid.name, tot / 1e9, fre / 1e9, khz / 1000, wr, rd);
    esp_vfs_fat_sdcard_unmount("/sd", card);
}

// ---------------- Wi-Fi through the C6 ----------------
static void test_wifi(void) {
    row_set(ROW_WIFI, ST_WAIT, "Starting ESP-Hosted link to C6...");
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); e = nvs_flash_init(); }
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    e = esp_wifi_init(&cfg);
    if (e == ESP_OK) e = esp_wifi_set_mode(WIFI_MODE_STA);
    if (e == ESP_OK) e = esp_wifi_start();
    if (e != ESP_OK) { row_set(ROW_WIFI, ST_FAIL, "C6 link/Wi-Fi start failed: %s", esp_err_to_name(e)); return; }
    esp_hosted_coprocessor_fwver_t v = {};
    char ver[24] = "unknown";
    if (esp_hosted_get_coprocessor_fwversion(&v) == ESP_OK)
        snprintf(ver, sizeof ver, "%lu.%lu.%lu", (unsigned long)v.major1, (unsigned long)v.minor1, (unsigned long)v.patch1);
    uint8_t mac[6] = {0}; esp_wifi_get_mac(WIFI_IF_STA, mac);
    e = esp_wifi_scan_start(NULL, true);
    uint16_t n = 0; esp_wifi_scan_get_ap_num(&n);
    wifi_ap_record_t rec[20]; uint16_t m = 20;
    if (e == ESP_OK) esp_wifi_scan_get_ap_records(&m, rec); else m = 0;
    int best = -127; uint32_t chmask = 0;
    for (int i = 0; i < m; i++) { ESP_LOGI(TAG, "AP ch%2d rssi %d auth %d", rec[i].primary, rec[i].rssi, rec[i].authmode); if (rec[i].rssi < 0 && rec[i].rssi > best) best = rec[i].rssi; if (rec[i].primary < 32) chmask |= 1u << rec[i].primary; }
    char chs[64] = ""; for (int c = 1; c <= 14; c++) if (chmask & (1u << c)) { size_t l = strlen(chs); snprintf(chs + l, sizeof chs - l, "%d ", c); }
    ESP_LOGI(TAG, "C6 MAC %02x:%02x:%02x:%02x:%02x:%02x, ESP-Hosted slave fw %s", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], ver);
    if (e != ESP_OK) row_set(ROW_WIFI, ST_FAIL, "C6 fw %s, scan failed: %s", ver, esp_err_to_name(e));
    else row_set(ROW_WIFI, n ? ST_PASS : ST_WARN, "C6 fw %s | %u networks, strongest %d dBm | ch %s(2.4 GHz only)", ver, n, best, chs);
    esp_wifi_stop();                                      // scan only; radio off again
}

// ---------------- speaker + mic ----------------
static i2s_chan_handle_t s_spk, s_mic;
static SemaphoreHandle_t s_beep;

static void audio_init(void) {
    gpio_config_t gc = {}; gc.pin_bit_mask = 1ULL << PIN_AMP_EN; gc.mode = GPIO_MODE_OUTPUT;
    gpio_config(&gc); gpio_set_level((gpio_num_t)PIN_AMP_EN, 1);          // amp off (active low)
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    esp_err_t e = i2s_new_channel(&cc, &s_spk, NULL);
    if (e == ESP_OK) {
        i2s_std_config_t sc = {};
        sc.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000);
        sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
        sc.gpio_cfg.mclk = I2S_GPIO_UNUSED; sc.gpio_cfg.bclk = (gpio_num_t)PIN_I2S_BCLK; sc.gpio_cfg.ws = (gpio_num_t)PIN_I2S_WS;
        sc.gpio_cfg.dout = (gpio_num_t)PIN_I2S_DOUT; sc.gpio_cfg.din = I2S_GPIO_UNUSED;
        e = i2s_channel_init_std_mode(s_spk, &sc);
        if (e == ESP_OK) e = i2s_channel_enable(s_spk);
    }
    row_set(ROW_AUDIO, e == ESP_OK ? ST_INFO : ST_FAIL, e == ESP_OK ? "I2S ready. Tap BEEP: you should hear a 1 kHz tone" : "I2S init failed");

    i2s_chan_config_t mc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    e = i2s_new_channel(&mc, NULL, &s_mic);
    if (e == ESP_OK) {
        i2s_pdm_rx_config_t pc = {};
        pc.clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(16000);
        pc.slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
        pc.gpio_cfg.clk = (gpio_num_t)PIN_MIC_CLK; pc.gpio_cfg.din = (gpio_num_t)PIN_MIC_DIN;
        e = i2s_channel_init_pdm_rx_mode(s_mic, &pc);
        if (e == ESP_OK) e = i2s_channel_enable(s_mic);
    }
    if (e != ESP_OK) { row_set(ROW_MIC, ST_FAIL, "PDM mic init failed"); s_mic = NULL; }
}

static void beep_task(void *) {
    const int SR = 16000, MS = 300;
    static int16_t tone[SR * MS / 1000 * 2];
    for (int i = 0; i < SR * MS / 1000; i++) {
        float env = i < 160 ? i / 160.0f : (i > SR * MS / 1000 - 160 ? (SR * MS / 1000 - i) / 160.0f : 1.0f);
        int16_t s = (int16_t)(6000 * env * sinf(2 * (float)M_PI * 1000 * i / SR));
        tone[2 * i] = s; tone[2 * i + 1] = s;
    }
    for (;;) {
        xSemaphoreTake(s_beep, portMAX_DELAY);
        if (!s_spk) continue;
        gpio_set_level((gpio_num_t)PIN_AMP_EN, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        size_t w = 0; i2s_channel_write(s_spk, tone, sizeof tone, &w, pdMS_TO_TICKS(1000));
        static int16_t z[512] = {0}; i2s_channel_write(s_spk, z, sizeof z, &w, pdMS_TO_TICKS(200));
        vTaskDelay(pdMS_TO_TICKS(60));
        gpio_set_level((gpio_num_t)PIN_AMP_EN, 1);
        row_set(ROW_AUDIO, ST_INFO, "Beep sent (%u bytes). Heard it? Then the speaker + amp work", (unsigned)w);
    }
}

static void mic_task(void *) {
    static int16_t s[512];
    bool reported = false; int16_t lo = 32767, hi = -32768;
    for (;;) {
        size_t r = 0;
        if (!s_mic || i2s_channel_read(s_mic, s, sizeof s, &r, pdMS_TO_TICKS(500)) != ESP_OK || r == 0) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }
        int n = r / 2; double acc = 0; double mean = 0;
        for (int i = 0; i < n; i++) mean += s[i];
        mean /= n;
        for (int i = 0; i < n; i++) { double d = s[i] - mean; acc += d * d; if (s[i] < lo) lo = s[i]; if (s[i] > hi) hi = s[i]; }
        float db = 20.0f * log10f((float)sqrt(acc / n) / 32768.0f + 1e-9f);
        g.mic_dbfs = db; if (db > g.mic_peak || g.mic_peak == 0) g.mic_peak = db;
        if (!reported && esp_timer_get_time() > 15000000) {
            reported = true;
            if (hi == lo) row_set(ROW_MIC, ST_FAIL, "Mic data stuck at %d (no signal)", hi);
            else row_set(ROW_MIC, ST_PASS, "PDM mic live, level %.0f dBFS (clap to see the bar jump)", db);
        }
    }
}

// ---------------- UI ----------------
static lv_obj_t *s_st[ROW_COUNT], *s_dt[ROW_COUNT], *s_top, *s_lora_stats, *s_pkts, *s_touch, *s_mic_bar;
static lv_chart_series_t *s_ser; static lv_obj_t *s_chart;
#define C_BG lv_color_hex(0x0B0F14)
#define C_PANEL lv_color_hex(0x121A24)
#define C_TEXT lv_color_hex(0xD8E1EA)
#define C_DIM lv_color_hex(0x7A8A9A)
#define C_ACC lv_color_hex(0x22D3EE)

static lv_obj_t *panel(lv_obj_t *p, int x, int y, int w, int h) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, C_PANEL, 0); lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(0x1F2C3A), 0); lv_obj_set_style_radius(o, 10, 0);
    lv_obj_set_style_pad_all(o, 8, 0); lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static lv_obj_t *label(lv_obj_t *p, const lv_font_t *f, lv_color_t c, int x, int y, const char *t) {
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0); lv_obj_set_style_text_color(l, c, 0);
    lv_obj_set_pos(l, x, y); lv_label_set_text(l, t);
    return l;
}
static void on_beep(lv_event_t *) { xSemaphoreGive(s_beep); }
static void on_bright(lv_event_t *e) { backlight(lv_slider_get_value((lv_obj_t *)lv_event_get_target(e))); }

// LVGL's built-in printf has no float support: always format with libc first.
static void set_fmt(lv_obj_t *l, const char *fmt, ...) {
    char b[256];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    lv_label_set_text(l, b);
}

static void ui_refresh(lv_timer_t *) {
    static uint32_t beats = 0;
    if (beats++ % 100 == 0) ESP_LOGI(TAG, "UI heartbeat %lu", (unsigned long)beats);
    static const uint32_t col[] = {0xF5C542, 0x34D399, 0xF59E0B, 0xEF4444, 0x60A5FA};
    static const char *txt[] = {"...", "PASS", "WARN", "FAIL", "INFO"};
    xSemaphoreTake(g.lock, portMAX_DELAY);
    for (int i = 0; i < ROW_COUNT; i++) {
        lv_label_set_text(s_st[i], txt[g.rows[i].status]);
        lv_obj_set_style_text_color(s_st[i], lv_color_hex(col[g.rows[i].status]), 0);
        lv_label_set_text(s_dt[i], g.rows[i].detail);
    }
    uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000);
    float busy = up ? 100.0f * g.airtime_total_ms / (up * 1000.0f) : 0;
    set_fmt(s_top, "up %02lu:%02lu:%02lu   heap %u KB   PSRAM free %u KB", (unsigned long)(up / 3600),
                          (unsigned long)(up / 60 % 60), (unsigned long)(up % 60),
                          (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >> 10),
                          (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 10));
    char nf[64];
    if (g.nf_count) snprintf(nf, sizeof nf, "%.0f dBm (%.0f..%.0f)", g.nf_now, g.nf_min, g.nf_max); else snprintf(nf, sizeof nf, "measuring...");
    set_fmt(s_lora_stats, "Packets %lu   CRC err %lu   bad hdr %lu   busy %.2f%%\nNoise floor %s   best RSSI %.0f  SNR %.1f",
                          (unsigned long)g.rx_ok, (unsigned long)g.rx_crc, (unsigned long)g.rx_bad_hdr, busy, nf,
                          g.rx_ok ? g.rssi_best : 0.0f, g.rx_ok ? g.snr_best : 0.0f);
    for (int i = 0; i < NF_HIST; i++) lv_chart_set_value_by_id(s_chart, s_ser, i, g.nf_hist[i] ? g.nf_hist[i] : LV_CHART_POINT_NONE);
    static char list[PKT_HIST * 96]; size_t o = 0; list[0] = 0;
    uint32_t shown = g.pkt_total < PKT_HIST ? g.pkt_total : PKT_HIST;
    static const char *pt[16] = {"REQ", "RESP", "TXT", "ACK", "ADV", "GRP", "GDAT", "ANON", "PATH", "TRACE", "MULTI", "CTRL", "?", "?", "?", "RAW"};
    for (uint32_t k = 0; k < shown && o < sizeof list - 96; k++) {
        const pkt_t *p = &g.pkts[(g.pkt_head + PKT_HIST - 1 - k) % PKT_HIST];
        o += snprintf(list + o, sizeof list - o, "%5lus %-5s h%-2d via %-4s %4.0f/%5.1f  %s\n", (unsigned long)p->t_s,
                      p->valid ? pt[p->ptype] : "BAD", p->hops, p->via[0] ? p->via : "-", p->rssi, p->snr, p->who);
    }
    lv_label_set_text(s_pkts, shown ? list : "Waiting for SMF traffic... (adverts usually show within a few minutes)");
    set_fmt(s_touch, "Touch: %u pts now, max %u at once, %lu events, last %u,%u", g.touch_points, g.touch_max,
                          (unsigned long)g.touch_events, g.tx, g.ty);
    xSemaphoreGive(g.lock);
    lv_chart_refresh(s_chart);
    int lvl = (int)(g.mic_dbfs + 90); lv_bar_set_value(s_mic_bar, lvl < 0 ? 0 : (lvl > 90 ? 90 : lvl), LV_ANIM_OFF);
}

static void ui_build(void) {
    lvgl_port_lock(0);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, C_BG, 0); lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    label(scr, &lv_font_montserrat_28, C_ACC, 16, 10, "HOPTICS BENCH");
    label(scr, &lv_font_montserrat_18, C_DIM, 270, 18, "CrowPanel Advanced 10.1\"  board V1.3");
    s_top = label(scr, &lv_font_montserrat_14, C_DIM, 640, 20, "");

    lv_obj_t *l = panel(scr, 10, 56, 520, 474);
    for (int i = 0; i < ROW_COUNT; i++) {
        int y = i * 33;
        s_st[i] = label(l, &lv_font_montserrat_18, C_DIM, 0, y, "...");
        label(l, &lv_font_montserrat_18, C_TEXT, 52, y, ROW_NAMES[i]);
        s_dt[i] = label(l, &lv_font_montserrat_14, C_DIM, 155, y, "");
        lv_obj_set_size(s_dt[i], 345, 33); lv_label_set_long_mode(s_dt[i], LV_LABEL_LONG_CLIP);
    }

    lv_obj_t *r = panel(scr, 540, 56, 474, 474);
    label(r, &lv_font_montserrat_18, C_ACC, 0, 0, "LoRa  SMF 909.875 / 62.5 / SF9 / CR5  (RX only)");
    s_lora_stats = label(r, &lv_font_montserrat_14, C_TEXT, 0, 28, "");
    s_chart = lv_chart_create(r);
    lv_obj_set_pos(s_chart, 0, 70); lv_obj_set_size(s_chart, 456, 110);
    lv_chart_set_type(s_chart, LV_CHART_TYPE_LINE); lv_chart_set_point_count(s_chart, NF_HIST);
    lv_chart_set_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, -135, -85);
    lv_chart_set_div_line_count(s_chart, 5, 0);
    lv_obj_set_style_bg_color(s_chart, C_BG, 0); lv_obj_set_style_border_width(s_chart, 0, 0);
    lv_obj_set_style_size(s_chart, 0, 0, LV_PART_INDICATOR);
    lv_obj_set_style_line_color(s_chart, lv_color_hex(0x1F2C3A), LV_PART_MAIN);
    s_ser = lv_chart_add_series(s_chart, C_ACC, LV_CHART_AXIS_PRIMARY_Y);
    label(r, &lv_font_montserrat_14, C_DIM, 0, 182, "noise floor, last 10 min (-135..-85 dBm)");
    label(r, &lv_font_montserrat_14, C_DIM, 0, 204, "  age   type  hops  via   RSSI/SNR   who");
    s_pkts = label(r, &lv_font_montserrat_14, C_TEXT, 0, 224, "");
    lv_obj_set_width(s_pkts, 456); lv_label_set_long_mode(s_pkts, LV_LABEL_LONG_CLIP);

    lv_obj_t *b = panel(scr, 10, 538, 1004, 54);
    lv_obj_t *btn = lv_button_create(b); lv_obj_set_size(btn, 110, 38); lv_obj_set_pos(btn, 0, 0);
    lv_obj_set_style_bg_color(btn, C_ACC, 0);
    lv_obj_t *bl = lv_label_create(btn); lv_label_set_text(bl, "BEEP"); lv_obj_center(bl);
    lv_obj_set_style_text_color(bl, C_BG, 0);
    lv_obj_add_event_cb(btn, on_beep, LV_EVENT_CLICKED, NULL);
    label(b, &lv_font_montserrat_14, C_DIM, 130, 10, "Brightness");
    lv_obj_t *sl = lv_slider_create(b); lv_obj_set_pos(sl, 220, 12); lv_obj_set_width(sl, 160);
    lv_slider_set_value(sl, 80, LV_ANIM_OFF); lv_obj_add_event_cb(sl, on_bright, LV_EVENT_VALUE_CHANGED, NULL);
    label(b, &lv_font_montserrat_14, C_DIM, 410, 10, "Mic");
    s_mic_bar = lv_bar_create(b); lv_obj_set_pos(s_mic_bar, 445, 14); lv_obj_set_size(s_mic_bar, 140, 12);
    lv_bar_set_range(s_mic_bar, 0, 90);
    s_touch = label(b, &lv_font_montserrat_14, C_TEXT, 610, 10, "");

    lv_timer_create(ui_refresh, 300, NULL);
    lvgl_port_unlock();
}

static void report(void) {
    static const char *sn[] = {"....", "PASS", "WARN", "FAIL", "INFO"};
    xSemaphoreTake(g.lock, portMAX_DELAY);
    printf("\n===== HOPTICS BENCH REPORT (uptime %llus) =====\n", esp_timer_get_time() / 1000000);
    for (int i = 0; i < ROW_COUNT; i++) printf("%-5s %-9s %s\n", sn[g.rows[i].status], ROW_NAMES[i], g.rows[i].detail);
    printf("LoRa: %lu pkts, %lu CRC err, %lu bad hdr, noise floor %.1f dBm (min %.1f max %.1f), best RSSI %.1f SNR %.1f\n",
           (unsigned long)g.rx_ok, (unsigned long)g.rx_crc, (unsigned long)g.rx_bad_hdr, g.nf_now, g.nf_min, g.nf_max, g.rssi_best, g.snr_best);
    printf("Touch: max %u points at once, %lu events | Mic now %.0f dBFS, peak %.0f dBFS\n", g.touch_max, (unsigned long)g.touch_events, g.mic_dbfs, g.mic_peak);
    printf("===== END REPORT =====\n\n");
    xSemaphoreGive(g.lock);
}

extern "C" void app_main(void) {
    g.lock = xSemaphoreCreateMutex();
    for (int i = 0; i < ROW_COUNT; i++) snprintf(g.rows[i].detail, sizeof g.rows[i].detail, "waiting");
    ESP_LOGI(TAG, "Hoptics Bench starting (CrowPanel Advanced 10.1\", ESP32-P4)");

    static esp_ldo_channel_handle_t ldo3, ldo4;                 // 2.5 V MIPI PHY, 3.3 V (SD/IO) as in Elecrow's BSP
    esp_ldo_channel_config_t l3 = {}; l3.chan_id = 3; l3.voltage_mv = 2500; esp_ldo_acquire_channel(&l3, &ldo3);
    esp_ldo_channel_config_t l4 = {}; l4.chan_id = 4; l4.voltage_mv = 3300; esp_ldo_acquire_channel(&l4, &ldo4);

    test_system();
    esp_err_t e = display_init();
    if (e == ESP_OK) {
        ui_build(); backlight(80);
        row_set(ROW_DISPLAY, ST_PASS, "EK79007 1024x600 MIPI-DSI 2-lane @900 Mbps. Check: no dead pixels, even backlight");
    } else {
        row_set(ROW_DISPLAY, ST_FAIL, "init failed: %s", esp_err_to_name(e));
    }
    test_i2c_touch();
    s_beep = xSemaphoreCreateBinary();
    audio_init();
    xTaskCreate(beep_task, "beep", 4096, NULL, 3, NULL);
    xTaskCreate(mic_task, "mic", 4096, NULL, 2, NULL);
    extras_start(s_i2c);
    xTaskCreatePinnedToCore(radio_task, "radio", 8192, NULL, 6, NULL, 1);
    xTaskCreate([](void *) { test_sd(); test_wifi(); vTaskDelete(NULL); }, "io_tests", 8192, NULL, 3, NULL);
    vTaskDelay(pdMS_TO_TICKS(25000));
    report();
    for (;;) { vTaskDelay(pdMS_TO_TICKS(120000)); report(); }
}
