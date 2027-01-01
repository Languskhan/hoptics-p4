// Hoptics P4 hardware layer. Display/touch/audio settings are the ones verified on board V1.3 with Hoptics Bench:
// EK79007 RGB565 no byte swap, GT911 read before LVGL polls it, amp active low, GPS auto-baud with checksums.
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "esp_ldo_regulator.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/uart.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_ek79007.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lvgl_port.h"
#include "board.h"
#include "hw.h"
#include "node.h"
#include "fieldtest.h"   // [FT]
#include "gps_nmea.h"

static const char *TAG = "HW";

// ---------------- display ----------------
static lv_display_t *s_disp;
static i2c_master_bus_handle_t s_i2c;
// Two-finger state for pinch zoom: written in the touch read (LVGL task), read by the map (LVGL task too)
static uint8_t s_tn; static uint16_t s_tx[2], s_ty[2]; static int64_t s_tt;
static void touch_points(esp_lcd_touch_handle_t, uint16_t *x, uint16_t *y, uint16_t *, uint8_t *n, uint8_t max) {
    uint8_t k = *n < max ? *n : max;
    s_tn = k; for (int i = 0; i < 2 && i < k; i++) { s_tx[i] = x[i]; s_ty[i] = y[i]; }
    s_tt = esp_timer_get_time();
}
bool hw_touch_two(int *x0, int *y0, int *x1, int *y1) {
    if (s_tn < 2 || esp_timer_get_time() - s_tt > 120000) return false;   // no read with two fingers just now
    *x0 = s_tx[0]; *y0 = s_ty[0]; *x1 = s_tx[1]; *y1 = s_ty[1];
    return true;
}
void *hw_i2c_bus(void) { return s_i2c; }                 // devices.cpp (the bus is thread-safe in ESP-IDF 5)

static esp_lcd_panel_handle_t s_panel;
void *hw_frame_buffer(void) {
    void *fb = NULL;
    return s_panel && esp_lcd_dpi_panel_get_frame_buffer(s_panel, 1, &fb) == ESP_OK ? fb : NULL;
}

void hw_backlight(uint8_t pct) {
    if (pct > 100) pct = 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, pct ? pct * 18 + 200 : 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

esp_err_t hw_display_init(void) {
    static esp_ldo_channel_handle_t ldo3, ldo4;                  // 2.5 V MIPI PHY, 3.3 V
    esp_ldo_channel_config_t l3 = {}; l3.chan_id = 3; l3.voltage_mv = 2500; esp_ldo_acquire_channel(&l3, &ldo3);
    esp_ldo_channel_config_t l4 = {}; l4.chan_id = 4; l4.voltage_mv = 3300; esp_ldo_acquire_channel(&l4, &ldo4);

    ledc_timer_config_t tc = {};
    tc.speed_mode = LEDC_LOW_SPEED_MODE; tc.duty_resolution = LEDC_TIMER_11_BIT; tc.timer_num = LEDC_TIMER_0;
    tc.freq_hz = 30000; tc.clk_cfg = LEDC_USE_PLL_DIV_CLK;
    ESP_RETURN_ON_ERROR(ledc_timer_config(&tc), TAG, "ledc");
    ledc_channel_config_t cc = {};
    cc.gpio_num = HX_PIN_BL_PWM; cc.speed_mode = LEDC_LOW_SPEED_MODE; cc.channel = LEDC_CHANNEL_0; cc.timer_sel = LEDC_TIMER_0;
    ESP_RETURN_ON_ERROR(ledc_channel_config(&cc), TAG, "ledc ch");

    esp_lcd_dsi_bus_handle_t bus;
    esp_lcd_dsi_bus_config_t bc = {};
    bc.bus_id = 0; bc.num_data_lanes = 2; bc.phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT; bc.lane_bit_rate_mbps = 900;
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bc, &bus), TAG, "dsi");
    esp_lcd_panel_io_handle_t dbi;
    esp_lcd_dbi_io_config_t dc = {}; dc.virtual_channel = 0; dc.lcd_cmd_bits = 8; dc.lcd_param_bits = 8;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(bus, &dc, &dbi), TAG, "dbi");
    esp_lcd_dpi_panel_config_t dpi = {};
    dpi.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT; dpi.dpi_clock_freq_mhz = 51; dpi.virtual_channel = 0;
    dpi.pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565; dpi.num_fbs = 1;
    dpi.video_timing.h_size = HX_LCD_H; dpi.video_timing.v_size = HX_LCD_V;
    dpi.video_timing.hsync_back_porch = 160; dpi.video_timing.hsync_pulse_width = 70; dpi.video_timing.hsync_front_porch = 160;
    dpi.video_timing.vsync_back_porch = 23; dpi.video_timing.vsync_pulse_width = 10; dpi.video_timing.vsync_front_porch = 12;
    dpi.flags.use_dma2d = true;                                   // P4 2D-DMA moves frames, not the CPU
    ek79007_vendor_config_t vc = {}; vc.mipi_config.dsi_bus = bus; vc.mipi_config.dpi_config = &dpi;
    esp_lcd_panel_dev_config_t pc = {};
    pc.reset_gpio_num = -1; pc.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB; pc.bits_per_pixel = 16; pc.vendor_config = &vc;
    esp_lcd_panel_handle_t panel;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ek79007(dbi, &pc, &panel), TAG, "panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), TAG, "init");

    lvgl_port_cfg_t lc = ESP_LVGL_PORT_INIT_CONFIG();
    lc.task_priority = 4; lc.task_stack = 16384; lc.task_affinity = 0;   // UI on core 0, mesh on core 1
    lc.task_max_sleep_ms = 10; lc.timer_period_ms = 5;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lc), TAG, "lvgl");
    lvgl_port_display_cfg_t d = {};
    d.io_handle = dbi; d.panel_handle = panel; d.control_handle = panel;
    d.buffer_size = HX_LCD_H * 100; d.double_buffer = true; d.hres = HX_LCD_H; d.vres = HX_LCD_V;
    d.color_format = LV_COLOR_FORMAT_RGB565;
    d.flags.buff_spiram = true; d.flags.swap_bytes = false;
    lvgl_port_display_dsi_cfg_t ddsi = {};
    esp_log_level_set("lcd_panel", ESP_LOG_NONE);   // the port asks for swap_xy, which this panel lacks: harmless
    s_disp = lvgl_port_add_disp_dsi(&d, &ddsi);
    esp_log_level_set("lcd_panel", ESP_LOG_WARN);
    if (!s_disp) return ESP_FAIL;
    s_panel = panel;

    // touch (GT911 on the P4-side I2C bus)
    i2c_master_bus_config_t ib = {};
    ib.i2c_port = I2C_NUM_0; ib.sda_io_num = (gpio_num_t)HX_PIN_I2C_SDA; ib.scl_io_num = (gpio_num_t)HX_PIN_I2C_SCL;
    ib.clk_source = I2C_CLK_SRC_DEFAULT; ib.glitch_ignore_cnt = 7; ib.flags.enable_internal_pullup = true;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&ib, &s_i2c), TAG, "i2c");
    esp_lcd_panel_io_i2c_config_t io = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    io.transaction_timeout_ms = 50;     // the default waits forever: a stuck I2C bus would freeze the whole screen
    io.dev_addr = ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP;   // this board answers at 0x14; 0x5D is the fallback
    io.scl_speed_hz = 400000;
    esp_lcd_touch_config_t tcfg = {};
    tcfg.process_coordinates = touch_points;         // keeps the first two fingers for pinch zoom (LVGL sees one)
    tcfg.x_max = HX_LCD_H; tcfg.y_max = HX_LCD_V; tcfg.rst_gpio_num = (gpio_num_t)HX_PIN_TP_RST; tcfg.int_gpio_num = (gpio_num_t)HX_PIN_TP_INT;
    // The GT911 picks its I2C address from the INT pin level while it leaves reset. Without driving INT the
    // address is random after some resets (touch dead). Passing driver_data makes the driver do that sequence.
    static esp_lcd_touch_io_gt911_config_t gcfg = {};
    gcfg.dev_addr = io.dev_addr; tcfg.driver_data = &gcfg;
    esp_lcd_panel_io_handle_t tio = NULL; esp_lcd_touch_handle_t tp = NULL;
    esp_err_t e = esp_lcd_new_panel_io_i2c(s_i2c, &io, &tio);
    if (e == ESP_OK) e = esp_lcd_touch_new_i2c_gt911(tio, &tcfg, &tp);
    if (e != ESP_OK) {
        if (tio) esp_lcd_panel_io_del(tio);
        tio = NULL;
        io.dev_addr = ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS; gcfg.dev_addr = io.dev_addr;
        e = esp_lcd_new_panel_io_i2c(s_i2c, &io, &tio);
        if (e == ESP_OK) e = esp_lcd_touch_new_i2c_gt911(tio, &tcfg, &tp);
    }
    if (e == ESP_OK) { lvgl_port_touch_cfg_t t = {}; t.disp = s_disp; t.handle = tp; lvgl_port_add_touch(&t); }
    else ESP_LOGE(TAG, "touch init failed: %s", esp_err_to_name(e));
    return ESP_OK;
}

// ---------------- sound ----------------
static i2s_chan_handle_t s_spk;
typedef struct { uint16_t hz, ms; uint8_t wave, vol; } beep_t;   // hz 0 = rest
static QueueHandle_t s_beep_q;

static void beep_task(void *) {
    const int SR = 16000;
    EXT_RAM_BSS_ATTR static int16_t buf[SR / 10 * 2];                                    // 100 ms stereo chunk
    beep_t b; bool amp_on = false;
    for (;;) {
        if (xQueueReceive(s_beep_q, &b, portMAX_DELAY) != pdTRUE || !s_spk) continue;
        if (!amp_on) { gpio_set_level((gpio_num_t)HX_PIN_AMP_EN, 0); vTaskDelay(pdMS_TO_TICKS(15)); amp_on = true; }   // notes of one tone run back to back
        int total = SR * b.ms / 1000, done = 0;
        float amp = 80.0f * (b.vol > 100 ? 100 : b.vol);       // 100 % = 8000 of 32767: loud on this amp, no clipping
        if (b.wave == HW_WAVE_SQUARE) amp *= 0.45f;             // same loudness by ear as the sine
        while (done < total) {
            int n = total - done; if (n > SR / 10) n = SR / 10;
            for (int i = 0; i < n; i++) {
                int k = done + i;
                float env = k < 80 ? k / 80.0f : (total - k < 80 ? (total - k) / 80.0f : 1.0f);
                float ph = b.hz * (float)k / SR; ph -= (int)ph;  // 0..1
                float w = b.hz == 0 ? 0.0f
                        : b.wave == HW_WAVE_SQUARE ? (ph < 0.5f ? 1.0f : -1.0f)
                        : b.wave == HW_WAVE_TRIANGLE ? (ph < 0.5f ? 4 * ph - 1 : 3 - 4 * ph)
                        : sinf(2 * (float)M_PI * ph);
                int16_t s = (int16_t)(amp * env * w);
                buf[2 * i] = s; buf[2 * i + 1] = s;
            }
            size_t w; i2s_channel_write(s_spk, buf, n * 4, &w, pdMS_TO_TICKS(500));
            done += n;
        }
        if (uxQueueMessagesWaiting(s_beep_q) == 0) {           // last note: flush silence, then the amp off
            memset(buf, 0, sizeof buf); size_t w; i2s_channel_write(s_spk, buf, 1024, &w, pdMS_TO_TICKS(100));
            vTaskDelay(pdMS_TO_TICKS(40));
            if (uxQueueMessagesWaiting(s_beep_q) == 0) { gpio_set_level((gpio_num_t)HX_PIN_AMP_EN, 1); amp_on = false; }
        }
    }
}

void hw_sound_init(void) {
    gpio_config_t g = {}; g.pin_bit_mask = 1ULL << HX_PIN_AMP_EN; g.mode = GPIO_MODE_OUTPUT;
    gpio_config(&g); gpio_set_level((gpio_num_t)HX_PIN_AMP_EN, 1);          // amp off
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    if (i2s_new_channel(&cc, &s_spk, NULL) != ESP_OK) { s_spk = NULL; return; }
    i2s_std_config_t sc = {};
    sc.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000);
    sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    sc.gpio_cfg.mclk = I2S_GPIO_UNUSED; sc.gpio_cfg.bclk = (gpio_num_t)HX_PIN_I2S_BCLK; sc.gpio_cfg.ws = (gpio_num_t)HX_PIN_I2S_WS;
    sc.gpio_cfg.dout = (gpio_num_t)HX_PIN_I2S_DOUT; sc.gpio_cfg.din = I2S_GPIO_UNUSED;
    if (i2s_channel_init_std_mode(s_spk, &sc) != ESP_OK || i2s_channel_enable(s_spk) != ESP_OK) { s_spk = NULL; return; }
    s_beep_q = xQueueCreate(HW_TONE_QUEUE, sizeof(beep_t));
    xTaskCreate(beep_task, "beep", 4096, NULL, 2, NULL);
}

void hw_beep(uint16_t hz, uint16_t ms) {
    if (!s_beep_q || hz < 100 || hz > 8000 || ms > 2000) return;
    beep_t b = {hz, ms, HW_WAVE_SINE, 62}; xQueueSend(s_beep_q, &b, 0);   // 62 % = the level beeps always had
}
void hw_note(uint16_t hz, uint16_t ms, uint8_t wave, uint8_t vol) {
    if (!s_beep_q || (hz && (hz < 100 || hz > 8000)) || ms > 2000 || wave > HW_WAVE_TRIANGLE) return;
    beep_t b = {hz, ms, wave, vol}; xQueueSend(s_beep_q, &b, 0);
}
void hw_sound_stop(void) { if (s_beep_q) xQueueReset(s_beep_q); }   // the note playing now still ends (<= 2 s)
bool hw_sound_busy(void) { return s_beep_q && uxQueueMessagesWaiting(s_beep_q) > 0; }

// ---------------- GPS (UART1 header) ----------------

static void gps_task(void *) {
    static const int bauds[] = {9600, 38400, 115200, 57600, 4800};
    uart_config_t c = {};
    c.baud_rate = 9600; c.data_bits = UART_DATA_8_BITS; c.parity = UART_PARITY_DISABLE; c.stop_bits = UART_STOP_BITS_1;
    c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE; c.source_clk = UART_SCLK_DEFAULT;
    if (uart_driver_install(UART_NUM_1, 2048, 0, 0, NULL, 0) != ESP_OK || uart_param_config(UART_NUM_1, &c) != ESP_OK ||
        uart_set_pin(UART_NUM_1, HX_PIN_GPS_TX, HX_PIN_GPS_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) vTaskDelete(NULL);
    char line[100]; size_t ll = 0; uint8_t buf[256]; int baud = 0;
    for (;;) {
        for (int b = 0; !baud; b = (b + 1) % 5) {                                 // auto-baud, keeps retrying
            uart_set_baudrate(UART_NUM_1, bauds[b]); uart_flush_input(UART_NUM_1);
            int64_t t0 = esp_timer_get_time(); ll = 0;
            while (esp_timer_get_time() - t0 < 2500000 && !baud) {
                int r = uart_read_bytes(UART_NUM_1, buf, sizeof buf, pdMS_TO_TICKS(100));
                for (int i = 0; i < r; i++) {
                    char ch = (char)buf[i];
                    if (ch == '$') ll = 0;
                    if (ch == '\r' || ch == '\n') { line[ll] = 0; if (ll > 6 && line[0] == '$' && nmea_ok(line)) baud = bauds[b]; ll = 0; }
                    else if (ll + 1 < sizeof line) line[ll++] = ch;
                }
            }
        }
        ESP_LOGI(TAG, "GPS at %d baud", baud);
        hx_node_set_gps_link(true, 0);
        int gp_view = 0, gl_view = 0;                       // in view per system (GP = GPS, others summed)
        int fix = 0, sats = 0; float hdop = 99; double lat = NAN, lon = NAN; int64_t last_ok = esp_timer_get_time();
        while (baud) {
            int r = uart_read_bytes(UART_NUM_1, buf, sizeof buf, pdMS_TO_TICKS(200));
            for (int i = 0; i < r; i++) {
                char ch = (char)buf[i];
                if (ch == '$') ll = 0;
                if (ch == '\r' || ch == '\n') {
                    line[ll] = 0;
                    if (ll > 6 && line[0] == '$' && nmea_ok(line)) {
                        last_ok = esp_timer_get_time();
                        char *f[22]; int n = nmea_split(line, f, 22); const char *type = f[0] + 3;
                        if (!strcmp(type, "GGA") && n >= 10) {
                            fix = atoi(f[6]); sats = atoi(f[7]); hdop = f[8][0] ? (float)atof(f[8]) : 99;   // empty: unknown, not 0.0
                            if (!(hdop >= 0 && hdop < 100)) hdop = 99;                  // "nan", "inf", junk: unknown
                            lat = nmea_deg(f[2], f[3], 90); lon = nmea_deg(f[4], f[5], 180);
                            bool ok = fix > 0 && !isnan(lat) && !isnan(lon);
                            hx_node_set_position(ok, ok ? lat : 0, ok ? lon : 0, (uint8_t)(sats < 0 ? 0 : sats > 99 ? 99 : sats), hdop);
                            ft_set_alt(ok && f[9][0] ? (float)atof(f[9]) : NAN);   // [FT] altitude (m) for field test samples
                        } else if (!strcmp(type, "GSV") && n >= 4 && !strcmp(f[2], "1")) {
                            // First GSV sentence of each cycle carries the total in view for that system
                            int v = atoi(f[3]); if (v < 0) v = 0; if (v > 99) v = 99;
                            if (f[0][1] == 'G' && f[0][2] == 'P') gp_view = v; else gl_view = v;   // $GPGSV vs $GLGSV/$GAGSV/$BDGSV...
                            int tot = gp_view + gl_view; hx_node_set_gps_link(true, (uint8_t)(tot > 99 ? 99 : tot));
                        } else if (!strcmp(type, "RMC") && n >= 10 && f[2][0] == 'A' && strlen(f[1]) >= 6 && strlen(f[9]) == 6) {
                            int hh = nmea_dig2(f[1]), mi = nmea_dig2(f[1] + 2), ss = nmea_dig2(f[1] + 4);
                            int dd = nmea_dig2(f[9]), mo = nmea_dig2(f[9] + 2), yy = nmea_dig2(f[9] + 4);
                            if (hh >= 0 && hh < 24 && mi >= 0 && mi < 60 && ss >= 0 && ss < 61 && dd >= 1 && dd <= 31 && mo >= 1 && mo <= 12 && yy >= 0) {
                                int64_t t = days_from_civil(2000 + yy, (unsigned)mo, (unsigned)dd) * 86400 + hh * 3600 + mi * 60 + ss;
                                static int64_t last_set = 0;
                                if (esp_timer_get_time() - last_set > 600000000LL || last_set == 0) { last_set = esp_timer_get_time(); hx_node_set_time((uint32_t)t); }
                            }
                        }
                    }
                    ll = 0;
                } else if (ll + 1 < sizeof line) line[ll++] = ch;
                else ll = 0;
            }
            if (esp_timer_get_time() - last_ok > 10000000) { baud = 0; hx_node_set_position(false, 0, 0, 0, 99); hx_node_set_gps_link(false, 0); }   // unplugged: search again
        }
    }
}

void hw_gps_start(void) { xTaskCreate(gps_task, "gps", 4096, NULL, 3, NULL); }

// ---------------- microSD (slot 0, 1-bit: CLK43 CMD44 D0 39) ----------------
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "esp_vfs_fat.h"
static volatile bool s_sd_ok;
bool hw_sd_ok(void) { return s_sd_ok; }
// The SDMMC controller is shared with ESP-Hosted (C6 on slot 1). Hosted starts the controller, so the SD card
// must NOT start or stop it again (Espressif host_sdcard_with_hosted example / IDF issue 16233).
static esp_err_t sd_host_init_noop(void) { return ESP_OK; }
static esp_err_t sd_host_deinit_noop(void) { return ESP_OK; }
// Called from the map tile task (boot-time retries) and the field test logger: one mount at a time, and a caller
// that waited behind another one sees its result. Never held across anything but the mount itself.
bool hw_sd_mount(void) {
    if (s_sd_ok) return true;
    static SemaphoreHandle_t m = xSemaphoreCreateMutex();   // C++ local static: created once, thread-safe
    if (!m || xSemaphoreTake(m, pdMS_TO_TICKS(15000)) != pdTRUE) return s_sd_ok;
    if (s_sd_ok) { xSemaphoreGive(m); return true; }
    esp_vfs_fat_sdmmc_mount_config_t mc = {};
    // Open at once, at most: a map tile (read or write, never both), the field test CSV, one web download or tile,
    // = 3; 6 leaves room. Each slot is a FIL with a 4 KB sector buffer (FATFS_SECTOR_4096), in PSRAM
    // (FATFS_ALLOC_PREFER_EXTRAM): about 8 KB more than 4 slots.
    mc.format_if_mount_failed = false; mc.max_files = 6; mc.allocation_unit_size = 16 * 1024;
    sdmmc_slot_config_t sc = SDMMC_SLOT_CONFIG_DEFAULT();
    sc.clk = (gpio_num_t)HX_PIN_SD_CLK; sc.cmd = (gpio_num_t)HX_PIN_SD_CMD; sc.d0 = (gpio_num_t)HX_PIN_SD_D0; sc.width = 1;
    sc.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    sdmmc_host_t h = SDMMC_HOST_DEFAULT(); h.slot = SDMMC_HOST_SLOT_0; h.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    h.init = &sd_host_init_noop; h.deinit = &sd_host_deinit_noop;
    sdmmc_card_t *card = NULL;
    esp_err_t e = esp_vfs_fat_sdmmc_mount("/sd", &h, &sc, &mc, &card);
    if (e == ESP_OK) { s_sd_ok = true; ESP_LOGI(TAG, "SD card mounted at /sd"); }
    else ESP_LOGW(TAG, "SD card not ready (%s)", esp_err_to_name(e));
    xSemaphoreGive(m);
    return s_sd_ok;
}
