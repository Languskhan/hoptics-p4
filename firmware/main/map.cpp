// Live map. Sources: OpenStreetMap, USGS Topo and USGS Imagery (US, public domain). Tiles are only fetched for
// the area on screen (never bulk), one at a time, with an identifying User-Agent, cached on the SD card per source
// and shown with the source's credit. Looks (night vision, red, ops) and an MGRS grid are drawn on the console.
// Security: only the fixed https hosts below (CA-checked), responses size-capped, a tile is cached only after it
// decodes as a 256x256 PNG or JPEG, file paths are built from numbers we compute (never from network data).
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_lvgl_port.h"
#include "driver/jpeg_decode.h"
#include "nvs.h"
#include "mgrs.h"
#include "node.h"
#include "net.h"
#include "hw.h"
#include "map.h"
#include "prefs.h"
#include "prefs_fmt.h"
extern "C" void holo_open(void);   // ui_holo.cpp: the 3D terrain view
void reachpg_open(int tab);         // ui_reachpg.cpp: the Reach page
bool map_banner_busy(int x1, int y1, int x2, int y2);   // ui_home.cpp: the attention banner covers this box
#include "fonts.h"
#include "theme.h"
#include "ui_fieldtest.h"   // [FT]
#include "area.h"            // quakes and fires from the Area desk
#include "chasqui.h"         // Chasqui team layer
#include "fieldtest_calc.h"  // ft_utf8_trim

static const char *TAG = "MAP";
#define TS 256
#define NCACHE 32
#define NWANT 24
#define MAX_PNG (200 * 1024)
#define ZMIN 3
#define ZMAX 17
#define NMARK 160

// ---------------- sources and looks ----------------
typedef struct { const char *name, *dir, *url, *credit; bool zyx; int zmax; } msrc_t;
static const msrc_t SRC[] = {
    { "Street",       "/sd/tiles",    "https://tile.openstreetmap.org/%d/%d/%d.png", "\xC2\xA9 OpenStreetMap contributors", false, 17 },
    { "USGS Topo",    "/sd/tiles_ut", "https://basemap.nationalmap.gov/arcgis/rest/services/USGSTopo/MapServer/tile/%d/%d/%d", "USGS The National Map", true, 16 },
    { "USGS Imagery", "/sd/tiles_ui", "https://basemap.nationalmap.gov/arcgis/rest/services/USGSImageryOnly/MapServer/tile/%d/%d/%d", "USGS The National Map: Orthoimagery", true, 16 },   // (USGSImageryTopo was retired)
};
#define NSRC ((int)(sizeof SRC / sizeof SRC[0]))
enum { LOOK_NORMAL = 0, LOOK_NV, LOOK_RED, LOOK_OPS, NLOOK,
       LOOK_TH_LINE = NLOOK, LOOK_TH_PHOTO };       // behind Reach: the theme's own colours, dark (drawn maps inverted; photos not)
static const char *LOOK_NAME[NLOOK] = { "Normal", "Night vision", "Red", "Ops dark" };
static volatile int s_src, s_look;               // UI writes (LVGL lock), loader reads
static volatile uint32_t s_gen;                  // +1 on a source/look change: tiles from before are dropped
static bool s_grid, s_haz = true;                 // s_haz: quake and fire markers (Area desk data)
static void mprefs_load(void) {
    nvs_handle_t h; uint8_t a = 0, b = 0, g = 0, hz = 1;      // markers on unless turned off
    if (nvs_open("hxui", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, "msrc", &a); nvs_get_u8(h, "mlook", &b); nvs_get_u8(h, "mgrid", &g); nvs_get_u8(h, "mhaz", &hz); nvs_close(h); }
    s_src = a < NSRC ? a : 0; s_look = b < NLOOK ? b : 0; s_grid = g == 1; s_haz = hz != 0;
}
static void mprefs_save(void) {
    nvs_handle_t h;
    if (nvs_open("hxui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "msrc", (uint8_t)s_src); nvs_set_u8(h, "mlook", (uint8_t)s_look); nvs_set_u8(h, "mgrid", s_grid ? 1 : 0); nvs_set_u8(h, "mhaz", s_haz ? 1 : 0);
        nvs_commit(h); nvs_close(h);
    }
}
// Behind Reach's routes the map is only a backdrop: one quiet ramp from the card colour towards the theme's soft text
// colour, so it suits every theme (Night red stays all red) and lines, dots and names stay the brightest things.
static uint16_t s_ramp[256];
static void ramp_make(void) {
    uint32_t a = hx_th()->card, b = hx_th()->soft;
    for (int i = 0; i < 256; i++) {
        unsigned c[3]; for (int k = 0; k < 3; k++) { int x = (a >> (16 - 8 * k)) & 255, y = (b >> (16 - 8 * k)) & 255; c[k] = (unsigned)(x + (y - x) * i / 420); }
        s_ramp[i] = (uint16_t)(((c[0] >> 3) << 11) | ((c[1] >> 2) << 5) | (c[2] >> 3));
    }
}
// one pixel through the look (Night red theme: always dim red, nothing else at night)
static inline uint16_t look_px(unsigned r, unsigned g, unsigned b, int look) {
    unsigned l = (r * 77u + g * 150u + b * 29u) >> 8;
    if (look == LOOK_TH_LINE) {                                    // pale land goes dark, water a step up, writing bright
        unsigned v = (255u - l) * 7u / 4u + (b > r + 24u ? 40u : 0u);
        return s_ramp[v > 255 ? 255 : v];
    }
    if (look == LOOK_TH_PHOTO) return s_ramp[hx_th()->light ? 255 - l : l];      // a light theme's ramp runs light to dark
    if (hx_th()->night || look == LOOK_RED) return (uint16_t)(((l * 120u / 255u) >> 3) << 11);
    if (look == LOOK_NV) {                                         // phosphor green, a little extra contrast
        unsigned v = l * 5u / 4u; if (v > 255) v = 255;
        return (uint16_t)((((v * 40u) >> 8 >> 3) << 11) | ((v >> 2) << 5) | ((v * 60u) >> 8 >> 3));
    }
    if (look == LOOK_OPS) {                                        // dark, mostly grey, a cold tint
        unsigned gr = l * 3u / 5u;
        unsigned R = (r * 2u / 10u + gr * 6u / 10u) * 7u / 10u, G = (g * 2u / 10u + gr * 7u / 10u) * 7u / 10u, B = (b * 2u / 10u + gr * 8u / 10u) * 7u / 10u;
        return (uint16_t)(((R >> 3) << 11) | ((G >> 2) << 5) | (B >> 3));
    }
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

// ---------------- Web Mercator (pixels at zoom z) ----------------
static double lon2px(double lon, int z) { return (lon + 180.0) / 360.0 * (TS << z); }
static double lat2px(double lat, int z) {
    if (lat > 85.0511) lat = 85.0511;
    if (lat < -85.0511) lat = -85.0511;
    double r = lat * M_PI / 180.0;
    return (1.0 - log(tan(r) + 1.0 / cos(r)) / M_PI) / 2.0 * (TS << z);
}
static double px2lon(double x, int z) { return x / (TS << z) * 360.0 - 180.0; }
static double px2lat(double y, int z) { double n = M_PI - 2.0 * M_PI * y / (TS << z); return 180.0 / M_PI * atan(sinh(n)); }

// ---------------- tile cache (touched only with the LVGL lock held) ----------------
typedef struct { int z, x, y, look; bool valid; uint32_t used; uint16_t *px; lv_image_dsc_t dsc; } tile_t;
static tile_t s_tiles[NCACHE];
static uint32_t s_use_clock;
static tile_t *cache_find(int z, int x, int y, int look) {
    for (int i = 0; i < NCACHE; i++) if (s_tiles[i].valid && s_tiles[i].z == z && s_tiles[i].x == x && s_tiles[i].y == y && s_tiles[i].look == look) return &s_tiles[i];
    return NULL;
}

// ---------------- wanted list (UI writes, loader reads) ----------------
typedef struct { int z, x, y, look; } tkey_t;
static SemaphoreHandle_t s_wlock;
static tkey_t s_want[NWANT]; static int s_want_n;
typedef struct { tkey_t k; int64_t until; } fail_t;
static fail_t s_fail[32]; static int s_fail_i;

// ---------------- view state (LVGL lock) ----------------
static lv_obj_t *s_view, *s_status, **s_img, *s_credit, *s_mg, *s_cross, *s_panel;
static int s_w, s_h, s_cols, s_rows, s_z = 9;
static double s_cx, s_cy;
static bool s_visible, s_user_moved, s_have_center;
typedef struct { lv_obj_t *dot, *lbl; } mark_t;
EXT_RAM_BSS_ATTR static mark_t s_mk[NMARK];
static lv_obj_t *s_me;
static hx_contact_t *s_ct; static int s_ct_n;
static volatile int s_loading;

static void relayout(void);
static void under_layout(void);
static int s_ua = -1;                           // the Reach map being shown (index into s_un), -1 none
static void grid_draw(double ox, double oy);
static bool s_dragged;                          // the finger moved the map since it went down (not a tap)
// map_focus / map_fit before map_build (no view size yet): kept and applied when the map is built
static bool s_pend, s_pend_fit; static double s_pend_ll[4];
extern "C" void map_fit(double lat1, double lon1, double lat2, double lon2);
extern "C" void map_focus(double lat, double lon);

// ---------------- loader task ----------------
static bool failed_recently(const tkey_t &k) {
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < 32; i++) if (s_fail[i].until > now && s_fail[i].k.z == k.z && s_fail[i].k.x == k.x && s_fail[i].k.y == k.y) return true;
    return false;
}
static void mark_failed(const tkey_t &k, int secs) { s_fail[s_fail_i] = {k, esp_timer_get_time() + (int64_t)secs * 1000000}; s_fail_i = (s_fail_i + 1) % 32; }

static int fetch(const tkey_t &k, int src, uint8_t *buf, int cap) {
    char url[160];
    if (SRC[src].zyx) snprintf(url, sizeof url, SRC[src].url, k.z, k.y, k.x); else snprintf(url, sizeof url, SRC[src].url, k.z, k.x, k.y);
    char ua[96]; snprintf(ua, sizeof ua, "HopticsP4/%.24s (MeshCore console; +https://github.com/Languskhan)", esp_app_get_description()->version);
    esp_http_client_config_t c = {};
    c.url = url; c.user_agent = ua; c.timeout_ms = 10000; c.crt_bundle_attach = esp_crt_bundle_attach;
    c.disable_auto_redirect = true; c.buffer_size = 2048;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return -1;
    int n = -1;
    if (esp_http_client_open(h, 0) == ESP_OK) {
        int64_t cl = esp_http_client_fetch_headers(h);
        int st = esp_http_client_get_status_code(h);
        if (st == 200 && cl <= cap) {
            int got = 0, r;
            while (got < cap && (r = esp_http_client_read(h, (char *)buf + got, cap - got)) > 0) got += r;
            if (got > 8 && (cl < 0 || got == cl) && got < cap) n = got;
        } else ESP_LOGW(TAG, "tile %d/%d/%d: HTTP %d", k.z, k.x, k.y, st);
    }
    esp_http_client_cleanup(h);
    return n;
}
static void mkdirs(const char *dir, int z, int x) {
    char p[48];
    snprintf(p, sizeof p, "%s", dir); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/%d", dir, z); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/%d/%d", dir, z, x); mkdir(p, 0755);
}
// LVGL's bundled lodepng is modified: it returns an lv_draw_buf_t* (not raw bytes). With LCT_RGBA/8 the pixels
// are R,G,B,A per pixel in buf->data with stride 4*w. It must be freed with lv_draw_buf_destroy.
extern "C" unsigned lodepng_decode32(unsigned char **out, unsigned *w, unsigned *h, const unsigned char *in, size_t insize);
static bool decode_png(const uint8_t *png, int n, uint16_t *out, int look) {
    // Check the PNG signature and that the header says 256x256 before decoding: lodepng would otherwise allocate
    // whatever size a damaged or hostile file claims.
    static const uint8_t SIG[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (n < 24 || memcmp(png, SIG, 8) || memcmp(png + 12, "IHDR", 4)) return false;
    uint32_t pw = ((uint32_t)png[16] << 24) | ((uint32_t)png[17] << 16) | ((uint32_t)png[18] << 8) | png[19];
    uint32_t ph = ((uint32_t)png[20] << 24) | ((uint32_t)png[21] << 16) | ((uint32_t)png[22] << 8) | png[23];
    if (pw != TS || ph != TS) return false;
    // LVGL's lodepng sizes its output buffer for 8-bit RGBA (4 bytes a pixel) but unfilters the PNG's own format
    // into it: a 16-bit image (6 or 8 bytes a pixel) would overrun the heap. Map tiles are 8-bit; refuse the rest.
    if (n < 26 || png[24] > 8) return false;
    unsigned char *o = NULL; unsigned w = 0, h = 0;
    unsigned e = lodepng_decode32(&o, &w, &h, png, (size_t)n);
    lv_draw_buf_t *b = (lv_draw_buf_t *)o;
    bool ok = !e && b && b->data && w == TS && h == TS && b->header.stride >= TS * 4 && b->data_size >= (uint32_t)b->header.stride * TS;
    if (ok) for (int y = 0; y < TS; y++) {
        const uint8_t *row = b->data + (size_t)y * b->header.stride;
        for (int x = 0; x < TS; x++) { const uint8_t *p = row + 4 * x; out[y * TS + x] = look_px(p[0], p[1], p[2], look); }
    }
    if (b) lv_draw_buf_destroy(b);
    return ok;
}

// JPEG (USGS tiles) on the P4's JPEG hardware: checked to be 256x256 before it decodes, RGB888 out
static jpeg_decoder_handle_t s_jdec; static uint8_t *s_jin, *s_jout; static size_t s_jin_n, s_jout_n;
static bool decode_jpg(const uint8_t *jpg, int n, uint16_t *out, int look) {
    if (n < 4 || jpg[0] != 0xFF || jpg[1] != 0xD8) return false;
    if (!s_jdec) {
        jpeg_decode_engine_cfg_t ec = {}; ec.timeout_ms = 200;
        if (jpeg_new_decoder_engine(&ec, &s_jdec) != ESP_OK) { s_jdec = NULL; return false; }
        jpeg_decode_memory_alloc_cfg_t ic = {}; ic.buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER;
        jpeg_decode_memory_alloc_cfg_t oc = {}; oc.buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER;
        s_jin = (uint8_t *)jpeg_alloc_decoder_mem(MAX_PNG, &ic, &s_jin_n);
        s_jout = (uint8_t *)jpeg_alloc_decoder_mem(TS * TS * 3, &oc, &s_jout_n);
        if (!s_jin || !s_jout) { ESP_LOGE(TAG, "no memory for JPEG"); return false; }
    }
    if (!s_jin || !s_jout || (size_t)n > s_jin_n) return false;
    jpeg_decode_picture_info_t pi = {};
    if (jpeg_decoder_get_info(jpg, (uint32_t)n, &pi) != ESP_OK || pi.width != TS || pi.height != TS) return false;
    memcpy(s_jin, jpg, (size_t)n);
    jpeg_decode_cfg_t dc = {}; dc.output_format = JPEG_DECODE_OUT_FORMAT_RGB888; dc.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_RGB;
    uint32_t got = 0;
    if (jpeg_decoder_process(s_jdec, &dc, s_jin, (uint32_t)n, s_jout, (uint32_t)s_jout_n, &got) != ESP_OK || got < TS * TS * 3) return false;
    for (int i = 0; i < TS * TS; i++) { const uint8_t *p = s_jout + 3 * i; out[i] = look_px(p[0], p[1], p[2], look); }
    return true;
}
static bool decode(const uint8_t *b, int n, uint16_t *out, int look) {
    return n > 2 && b[0] == 0xFF && b[1] == 0xD8 ? decode_jpg(b, n, out, look) : decode_png(b, n, out, look);
}

static void loader_task(void *) {
    uint8_t *png = (uint8_t *)heap_caps_malloc(MAX_PNG, MALLOC_CAP_SPIRAM);
    uint16_t *scratch = (uint16_t *)heap_caps_malloc(TS * TS * 2, MALLOC_CAP_SPIRAM);
    if (!png || !scratch) { ESP_LOGE(TAG, "no memory"); vTaskDelete(NULL); return; }
    // SD card after ESP-Hosted has started the shared SDMMC controller (a few seconds after boot)
    for (int i = 0; i < 8 && !hw_sd_mount(); i++) vTaskDelay(pdMS_TO_TICKS(4000));
    if (!hw_sd_ok()) ESP_LOGW(TAG, "no SD card: map tiles won't be saved");
    for (;;) {
        tkey_t k = {}; bool have = false; int left = 0;
        xSemaphoreTake(s_wlock, portMAX_DELAY);
        for (int i = 0; i < s_want_n; i++) if (!failed_recently(s_want[i])) { if (!have) { k = s_want[i]; have = true; } left++; }
        xSemaphoreGive(s_wlock);
        s_loading = left;
        if (!have) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }

        const int src = s_src, look = k.look; const uint32_t gen = s_gen;     // this tile's source and look
        const char *dir = SRC[src].dir, *ext = src == 0 ? "png" : "t";      // USGS tiles are JPEG or PNG ("t")
        char path[48]; snprintf(path, sizeof path, "%s/%d/%d/%d.%s", dir, k.z, k.x, k.y, ext);
        int n = -1; bool from_net = false;
        if (hw_sd_ok()) {
            FILE *f = fopen(path, "rb");
            if (f) { n = (int)fread(png, 1, MAX_PNG, f); fclose(f); if (n >= MAX_PNG) n = -1; }
        }
        if (n <= 0) {
            net_status_t ns; net_get_status(&ns);
            if (!ns.connected || !prefs()->maps) { mark_failed(k, 15); continue; }   // Options > Map pictures: saved ones only
            n = fetch(k, src, png, MAX_PNG); from_net = true;
            if (n <= 0) { mark_failed(k, 60); continue; }
        }
        if (!decode(png, n, scratch, look)) {
            ESP_LOGW(TAG, "bad tile %d/%d/%d", k.z, k.x, k.y);
            if (!from_net) remove(path);
            mark_failed(k, 300); continue;
        }
        if (from_net && hw_sd_ok()) {                     // keep it for offline use: write .tmp then rename
            mkdirs(dir, k.z, k.x);
            char tmp[48]; snprintf(tmp, sizeof tmp, "%s/%d/%d/%d.tmp", dir, k.z, k.x, k.y);
            FILE *f = fopen(tmp, "wb");
            if (f) { bool w = fwrite(png, 1, n, f) == (size_t)n; fclose(f); if (w) { remove(path); rename(tmp, path); } else remove(tmp); }
        }
        // hand the pixels to the cache: swap buffers with the least recently used slot
        if (lvgl_port_lock(1000)) {
            if (gen == s_gen && !cache_find(k.z, k.x, k.y, look)) {          // not if the source or look changed meanwhile
                tile_t *t = &s_tiles[0];
                for (int i = 0; i < NCACHE; i++) { if (!s_tiles[i].valid) { t = &s_tiles[i]; break; } if (s_tiles[i].used < t->used) t = &s_tiles[i]; }
                if (t->valid) lv_image_cache_drop(&t->dsc);
                uint16_t *old = t->px; t->px = scratch; scratch = old;
                if (!scratch) scratch = (uint16_t *)heap_caps_malloc(TS * TS * 2, MALLOC_CAP_SPIRAM);
                t->z = k.z; t->x = k.x; t->y = k.y; t->look = look; t->valid = true; t->used = ++s_use_clock;
                memset(&t->dsc, 0, sizeof t->dsc);
                t->dsc.header.magic = LV_IMAGE_HEADER_MAGIC; t->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
                t->dsc.header.w = TS; t->dsc.header.h = TS; t->dsc.header.stride = TS * 2;
                t->dsc.data_size = TS * TS * 2; t->dsc.data = (const uint8_t *)t->px;
                if (s_ua >= 0) under_layout(); else if (s_visible) relayout();
            }
            lvgl_port_unlock();
        }
        if (!scratch) { vTaskDelay(pdMS_TO_TICKS(1000)); scratch = (uint16_t *)heap_caps_malloc(TS * TS * 2, MALLOC_CAP_SPIRAM); }
        if (from_net) vTaskDelay(pdMS_TO_TICKS(100));   // be gentle with the tile server
    }
}

// ---------------- your fleet (set by the UI) ----------------
static uint8_t s_mine[16][6]; static int s_mine_n;
extern "C" void map_set_mine(const uint8_t (*keys)[6], int n) {
    s_mine_n = n < 16 ? (n > 0 ? n : 0) : 16;
    if (s_mine_n) memcpy(s_mine, keys, (size_t)s_mine_n * 6);
    if (s_visible) relayout();
}

// ---------------- drawing (LVGL lock held) ----------------
// Night red: every map colour comes from the palette instead (nothing bright or non-red at night). MC is for the panels and
// labels, which follow a light theme too; MM is for what is drawn on the map itself, whose ground is dark in every other theme
#define MM(day, field) lv_color_hex(hx_th()->night ? hx_th()->field : (uint32_t)(day))
#define MC(day, field) lv_color_hex(hx_th()->night || hx_th()->light ? hx_th()->field : (uint32_t)(day))
static lv_color_t type_color(uint8_t t) {
    if (hx_th()->night) return lv_color_hex(t == 2 ? hx_th()->warn : t == 3 ? hx_th()->soft : t == 1 ? hx_th()->good : hx_th()->mute);
    switch (t) { case 2: return lv_color_hex(0xF59E0B); case 3: return lv_color_hex(0xA78BFA); case 1: return lv_color_hex(0x34D399); default: return lv_color_hex(0x7A8A9A); }
}
// Show/hide only on a change: clearing HIDDEN on a visible object still invalidates it
static void vis(lv_obj_t *o, bool on) {
    if (on == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }
}
// ---- quakes and fires from the Area desk (its last refresh; nothing is fetched here) ----
// A quake is a ring sized by magnitude, a fire a filled dot; each with a short label. Under your nodes' markers.
#define HZ_N (2 * AR_N)
static struct { lv_obj_t *dot, *lbl; } s_hz[HZ_N];
EXT_RAM_BSS_ATTR static ar_snap_t s_ar;
static bool s_ar_ok;
static void haz_build(void) {
    for (int i = 0; i < HZ_N; i++) {
        lv_obj_t *d = lv_obj_create(s_view); lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_pad_all(d, 0, 0);
        lv_obj_remove_flag(d, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE)); lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
        lv_obj_t *l = lv_label_create(s_view); lv_obj_set_style_text_font(l, &hx_mono12, 0);
        lv_obj_set_style_bg_color(l, lv_color_hex(hx_th()->bg), 0); lv_obj_set_style_bg_opa(l, hx_th()->light ? LV_OPA_90 : LV_OPA_70, 0); lv_obj_set_style_pad_hor(l, 3, 0);
        lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        s_hz[i] = {d, l};
    }
}
static void haz_place(double ox, double oy, int world) {
    int k = 0;
    if (s_haz && s_ar_ok) {
        for (int pass = 0; pass < 2; pass++) {
            int n = pass ? s_ar.f_n : s_ar.q_n;
            for (int i = 0; i < n && i < AR_N && k < HZ_N; i++) {
                float la = pass ? s_ar.f[i].lat : s_ar.q[i].lat, lo = pass ? s_ar.f[i].lon : s_ar.q[i].lon;
                if (!(la >= -85 && la <= 85 && lo >= -180 && lo <= 180)) continue;       // skips NaN too
                double px = lon2px(lo, s_z) - ox, py = lat2px(la, s_z) - oy;
                if (px < 0 && px + world < s_w) px += world; else if (px > s_w && px - world >= 0) px -= world;
                if (px < -20 || py < -20 || px > s_w + 20 || py > s_h + 20) continue;
                lv_obj_t *d = s_hz[k].dot, *l = s_hz[k].lbl; k++;
                char t[32];
                if (!pass) {                                       // quake: ring, 14..40 px by magnitude
                    float m = s_ar.q[i].mag; int sz = (int)(14 + (m > 0 ? m : 0) * 5); if (sz > 40) sz = 40;
                    lv_obj_set_size(d, sz, sz); lv_obj_set_pos(d, (int)px - sz / 2, (int)py - sz / 2);
                    lv_obj_set_style_bg_opa(d, LV_OPA_20, 0); lv_obj_set_style_bg_color(d, MM(0xFFB13B, warn), 0);
                    lv_obj_set_style_border_color(d, MM(0xFFB13B, warn), 0); lv_obj_set_style_border_width(d, 3, 0);
                    snprintf(t, sizeof t, "M%.1f", (double)m);
                    lv_obj_set_style_text_color(l, MM(0xFFD08A, warn), 0);
                    lv_obj_set_pos(l, (int)px + sz / 2 + 2, (int)py - 8);
                } else {                                           // fire: filled dot
                    lv_obj_set_size(d, 16, 16); lv_obj_set_pos(d, (int)px - 8, (int)py - 8);
                    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(d, MM(0xFF5A3C, bad), 0);
                    lv_obj_set_style_border_color(d, MM(0xFFE0B0, text), 0); lv_obj_set_style_border_width(d, 2, 0);
                    char nm[18]; snprintf(nm, sizeof nm, "%s", s_ar.f[i].name); ft_utf8_trim(nm);
                    if (s_ar.f[i].pct >= 0) snprintf(t, sizeof t, "%s %d%%", nm, s_ar.f[i].pct); else snprintf(t, sizeof t, "%s", nm);
                    lv_obj_set_style_text_color(l, MM(0xFFB49C, bad), 0);
                    lv_obj_set_pos(l, (int)px + 11, (int)py - 8);
                }
                if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
                vis(d, true); vis(l, true);
            }
        }
    }
    for (; k < HZ_N; k++) { vis(s_hz[k].dot, false); vis(s_hz[k].lbl, false); }
}

// ---- Chasqui team layer: runners (dot in their status colour, name, age) and team markers (tag with a letter) ----
#define CQN (CHQ_RUNNERS + CHQ_MARKS)
static struct { lv_obj_t *dot, *lbl; } s_cq[CQN];
EXT_RAM_BSS_ATTR static chq_runner_t s_cqr[CHQ_RUNNERS];
EXT_RAM_BSS_ATTR static chq_mark_t s_cqm[CHQ_MARKS];
static uint32_t on_light(uint32_t c) { return hx_th()->light ? (c >> 1) & 0x7F7F7F : c; }      // pale words would not show on a light card
static int s_cqrn, s_cqmn;
extern "C" uint32_t chq_st_color(int st) { static const uint32_t C[ST_N] = {0x3BE38A, 0x4FC3FF, 0xFFC46B, 0xFF4D4D, 0x8A94A6, 0x6FA8FF, 0x6FA8FF, 0x6FA8FF}; return on_light(C[st < ST_N ? st : 0]); }
extern "C" uint32_t chq_mk_color(int k) { static const uint32_t C[MK_N] = {0xFFC46B, 0xFF6A3D, 0x4FC3FF, 0xFF4D7A, 0xC79BFF, 0xE6EDF7}; return on_light(C[k < MK_N ? k : MK_N - 1]); }
extern "C" const char *chq_mk_letter(int k) { static const char *L[MK_N] = {"R", "!", "W", "+", "CP", "i"}; return L[k < MK_N ? k : MK_N - 1]; }
static void cq_build(void) {
    for (int i = 0; i < CQN; i++) {
        lv_obj_t *d = lv_obj_create(s_view); lv_obj_set_style_pad_all(d, 0, 0);
        lv_obj_remove_flag(d, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE)); lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
        lv_obj_t *l = lv_label_create(s_view); lv_obj_set_style_text_font(l, i < CHQ_RUNNERS ? &hx_f14 : &hx_mono12, 0);
        lv_obj_set_style_bg_color(l, lv_color_hex(hx_th()->bg), 0); lv_obj_set_style_bg_opa(l, hx_th()->light ? LV_OPA_90 : LV_OPA_80, 0); lv_obj_set_style_pad_hor(l, 4, 0);
        lv_obj_set_style_radius(l, 3, 0); lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        if (i >= CHQ_RUNNERS) {                                     // marker: a small tag with a letter in it
            lv_obj_t *t = lv_label_create(d); lv_obj_set_style_text_font(t, &hx_mono12, 0); lv_obj_center(t);
        }
        s_cq[i] = {d, l};
    }
}
static void cq_place(double ox, double oy, int world) {
    uint32_t now = 0; { hx_status_t st; hx_get_status(&st); if (st.clock_set) now = st.clock; }
    for (int i = 0; i < CQN; i++) {
        bool run = i < CHQ_RUNNERS; int k = run ? i : i - CHQ_RUNNERS;
        lv_obj_t *d = s_cq[i].dot, *l = s_cq[i].lbl;
        double la, lo;
        if (run ? (k >= s_cqrn || !s_cqr[k].has_pos || s_cqr[k].me) : k >= s_cqmn) { vis(d, false); vis(l, false); continue; }
        if (run) { la = s_cqr[k].lat; lo = s_cqr[k].lon; } else { la = s_cqm[k].lat; lo = s_cqm[k].lon; }
        double px = lon2px(lo, s_z) - ox, py = lat2px(la, s_z) - oy;
        if (px < 0 && px + world < s_w) px += world; else if (px > s_w && px - world >= 0) px -= world;
        if (px < -30 || py < -30 || px > s_w + 30 || py > s_h + 30) { vis(d, false); vis(l, false); continue; }
        char t[48];
        if (run) {
            const chq_runner_t *r = &s_cqr[k]; lv_color_t c = lv_color_hex(chq_st_color(r->st));
            int sz = r->help ? 26 : 18;
            lv_obj_set_size(d, sz, sz); lv_obj_set_pos(d, (int)px - sz / 2, (int)py - sz / 2); lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(d, c, 0); lv_obj_set_style_border_color(d, lv_color_white(), 0); lv_obj_set_style_border_width(d, r->help ? 4 : 2, 0);
            lv_obj_set_style_shadow_color(d, c, 0); lv_obj_set_style_shadow_width(d, r->help ? 24 : 10, 0);
            uint32_t age = now && r->t_pos && now >= r->t_pos ? (now - r->t_pos) / 60 : 0;
            bool old = age >= 15 && !r->help;                               // where they were, not where they are: faded
            lv_obj_set_style_bg_opa(d, old ? LV_OPA_40 : LV_OPA_COVER, 0); lv_obj_set_style_shadow_opa(d, old ? LV_OPA_TRANSP : LV_OPA_70, 0);
            if (age >= 60) snprintf(t, sizeof t, "%s  %luh", r->name, (unsigned long)(age / 60)); else snprintf(t, sizeof t, "%s  %lum", r->name, (unsigned long)age);
            lv_obj_set_style_text_color(l, c, 0);
            lv_obj_set_pos(l, (int)px + sz / 2 + 4, (int)py - 9);
        } else {
            const chq_mark_t *m = &s_cqm[k]; lv_color_t c = lv_color_hex(chq_mk_color(m->kind));
            lv_obj_set_size(d, 24, 20); lv_obj_set_pos(d, (int)px - 12, (int)py - 10); lv_obj_set_style_radius(d, 4, 0);
            lv_obj_set_style_bg_color(d, lv_color_hex(hx_th()->bg), 0); lv_obj_set_style_bg_opa(d, LV_OPA_90, 0);
            lv_obj_set_style_border_color(d, c, 0); lv_obj_set_style_border_width(d, 2, 0); lv_obj_set_style_shadow_width(d, 0, 0);
            lv_obj_t *tl = lv_obj_get_child(d, 0); lv_obj_set_style_text_color(tl, c, 0);
            if (strcmp(lv_label_get_text(tl), chq_mk_letter(m->kind))) lv_label_set_text(tl, chq_mk_letter(m->kind));
            snprintf(t, sizeof t, "%s", m->label[0] ? m->label : CHQ_MK[m->kind]);
            lv_obj_set_style_text_color(l, c, 0);
            lv_obj_set_pos(l, (int)px + 15, (int)py - 8);
        }
        if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
        vis(d, true); vis(l, true);
    }
}
static void relayout(void) {
    if (!s_view || s_ua >= 0) return;                // Reach covers this page and has the loader and the tile cache
    const int world = TS << s_z;
    double ox = s_cx - s_w / 2.0, oy = s_cy - s_h / 2.0;
    // Panning or zooming moves 16 tiles and up to 160 markers, each invalidating its old and new spot; past 32 dirty
    // areas LVGL redraws the whole screen (side drawer and top bar too). Invalidate just the map area once instead.
    static int lz = -1; static double lcx, lcy;
    bool inv = false;
    if (s_z != lz || s_cx != lcx || s_cy != lcy) { lz = s_z; lcx = s_cx; lcy = s_cy; lv_obj_invalidate(s_view); inv = true; }
    ft_map_view(ox, oy, s_z, s_w, s_h);              // [FT] (moves with the view; the map invalidation above redraws it)
    haz_place(ox, oy, world);
    cq_place(ox, oy, world);
    int tx0 = (int)floor(ox / TS), ty0 = (int)floor(oy / TS);
    tkey_t want[NWANT]; int nw = 0;
    for (int r = 0; r < s_rows; r++) for (int c = 0; c < s_cols; c++) {
        lv_obj_t *im = s_img[r * s_cols + c];
        int tx = tx0 + c, ty = ty0 + r;
        int sx = (int)lround(tx * (double)TS - ox), sy = (int)lround(ty * (double)TS - oy);
        if (ty < 0 || ty >= (1 << s_z) || sx >= s_w || sy >= s_h || sx + TS <= 0 || sy + TS <= 0) { lv_obj_add_flag(im, LV_OBJ_FLAG_HIDDEN); continue; }
        int wx = ((tx % (1 << s_z)) + (1 << s_z)) % (1 << s_z);
        tile_t *t = cache_find(s_z, wx, ty, s_look);
        lv_obj_set_pos(im, sx, sy);
        if (t) {
            t->used = ++s_use_clock;
            if (lv_image_get_src(im) != &t->dsc) lv_image_set_src(im, &t->dsc);
            vis(im, true);
        } else {
            lv_obj_add_flag(im, LV_OBJ_FLAG_HIDDEN);
            if (nw < NWANT) want[nw++] = {s_z, wx, ty, s_look};
        }
    }
    xSemaphoreTake(s_wlock, portMAX_DELAY); memcpy(s_want, want, sizeof(tkey_t) * nw); s_want_n = nw; xSemaphoreGive(s_wlock);

    // markers: your fleet first (bigger, accent colour, always labelled), then everyone else.
    // A label is skipped if it would overlap one already placed or sit under the zoom buttons; someone else's label
    // also gives way to the field test track and its legend (yours stay: they are always labelled).
    int m = 0, nr = 0, nm = 0;
    EXT_RAM_BSS_ATTR static lv_area_t used[NMARK];
    struct { int x, y; mark_t *k; int used_i; } mp[16];      // fleet markers placed so far (to merge stacked ones)
    for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < s_ct_n && m < NMARK; i++) {
        const hx_contact_t *c = &s_ct[i];
        if (!c->lat && !c->lon) continue;
        bool mine = false;
        for (int k = 0; k < s_mine_n; k++) if (!memcmp(s_mine[k], c->pub, 6)) { mine = true; break; }
        if ((pass == 0) != mine) continue;
        double px = lon2px(c->lon / 1e6, s_z) - ox, py = lat2px(c->lat / 1e6, s_z) - oy;
        if (px < 0 && px + world < s_w) px += world; else if (px > s_w && px - world >= 0) px -= world;
        if (px < -6 || py < -6 || px > s_w + 6 || py > s_h + 6) continue;
        if (mine) {                                    // same spot as another of yours: one label, "A + B"
            int j = 0;
            for (; j < nm; j++) if ((mp[j].x - (int)px) * (mp[j].x - (int)px) + (mp[j].y - (int)py) * (mp[j].y - (int)py) < 100) break;
            if (j < nm) {
                char t[96]; snprintf(t, sizeof t, "%s + %s", lv_label_get_text(mp[j].k->lbl), c->name); ft_utf8_trim(t);
                lv_label_set_text(mp[j].k->lbl, t);
                if (mp[j].used_i >= 0) {
                    lv_point_t ts; lv_text_get_size(&ts, t, &hx_f14, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
                    used[mp[j].used_i].x2 = used[mp[j].used_i].x1 + ts.x + 6;
                }
                continue;
            }
        }
        mark_t *k = &s_mk[m++];
        int sz = mine ? 16 : 12, x0 = (int)px - sz / 2, y0 = (int)py - sz / 2;
        lv_color_t col = mine ? MM(0x5CC8F0, acc) : type_color(c->type);
        bool resize = lv_obj_get_style_width(k->dot, 0) != sz, recol = !lv_color_eq(lv_obj_get_style_bg_color(k->dot, 0), col);
        if (!inv && (resize || recol || lv_obj_has_flag(k->dot, LV_OBJ_FLAG_HIDDEN) || lv_obj_get_style_x(k->dot, 0) != x0 || lv_obj_get_style_y(k->dot, 0) != y0)) {
            lv_obj_invalidate(s_view); inv = true;                 // markers reassigned (contact order changed): one redraw
        }
        if (resize) { lv_obj_set_size(k->dot, sz, sz); lv_obj_set_style_radius(k->dot, sz / 2, 0); }
        lv_obj_set_pos(k->dot, x0, y0);
        if (recol) lv_obj_set_style_bg_color(k->dot, col, 0);
        vis(k->dot, true);
        bool show = mine || s_z >= 11 || c->type != 2;
        if (show) {
            lv_point_t ts; lv_text_get_size(&ts, c->name, &hx_f14, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            lv_area_t a = {(int32_t)px + 9, (int32_t)py - 10, (int32_t)px + 9 + ts.x + 6, (int32_t)py + 10};
            if (a.x2 > s_w - 76 && a.y1 < 210) show = false;                       // zoom / GPS buttons
            if (show && !mine && ft_map_busy(a.x1, a.y1, a.x2, a.y2)) show = false;   // [FT]
            if (show && map_banner_busy(a.x1, a.y1, a.x2, a.y2)) show = false;      // under the attention banner (ui_home.cpp)
            for (int j = 0; show && j < nr; j++)
                if (a.x1 <= used[j].x2 && a.x2 >= used[j].x1 && a.y1 <= used[j].y2 && a.y2 >= used[j].y1) show = false;
            if (show && nr < NMARK) used[nr++] = a;
        }
        if (mine && nm < 16) mp[nm++] = {(int)px, (int)py, k, show ? nr - 1 : -1};
        if (show) {
            if (strcmp(lv_label_get_text(k->lbl), c->name)) lv_label_set_text(k->lbl, c->name);
            lv_obj_set_pos(k->lbl, (int)px + 9, (int)py - 9);
            vis(k->lbl, true);
        } else lv_obj_add_flag(k->lbl, LV_OBJ_FLAG_HIDDEN);
    }
    if (!inv && m < NMARK && !lv_obj_has_flag(s_mk[m].dot, LV_OBJ_FLAG_HIDDEN)) lv_obj_invalidate(s_view);   // fewer markers than before
    for (; m < NMARK; m++) { lv_obj_add_flag(s_mk[m].dot, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_mk[m].lbl, LV_OBJ_FLAG_HIDDEN); }

    grid_draw(ox, oy);
    hx_status_t st; hx_get_status(&st);
    if (st.gps_fix) {
        double px = lon2px(st.lon, s_z) - ox, py = lat2px(st.lat, s_z) - oy;
        lv_obj_set_pos(s_me, (int)px - 9, (int)py - 9);
        vis(s_me, px > -9 && py > -9 && px < s_w + 9 && py < s_h + 9);
    } else lv_obj_add_flag(s_me, LV_OBJ_FLAG_HIDDEN);
}

static void center_on(double lat, double lon, int z) { s_z = z; s_cx = lon2px(lon, z); s_cy = lat2px(lat, z); s_have_center = true; }
static void clamp(void) {
    const double world = (double)(TS << s_z);
    s_cx = fmod(fmod(s_cx, world) + world, world);
    if (s_cy < 0) s_cy = 0;
    if (s_cy > world) s_cy = world;
}
// Pinch: two fingers zoom in or out one level each time their spread grows past x1.6 or shrinks past /1.6, holding
// the point between them still; moving both fingers pans. After a pinch the map ignores the remaining finger
// until it lifts (LVGL only follows one finger, which would otherwise jump).
static bool s_pinch, s_pinched; static double s_pd0, s_pmx, s_pmy;
static void zoom_at(int d, double mx, double my) {                 // mx,my: point in the view that stays put
    int nz = s_z + d; if (nz < ZMIN || nz > ZMAX || nz > SRC[s_src].zmax) return;
    double wx = s_cx - s_w / 2.0 + mx, wy = s_cy - s_h / 2.0 + my;
    if (d > 0) { wx *= 2; wy *= 2; } else { wx /= 2; wy /= 2; }
    s_z = nz; s_cx = wx - mx + s_w / 2.0; s_cy = wy - my + s_h / 2.0;
    clamp(); relayout();
}
static bool pinch_step(void) {
    int x0, y0, x1, y1;
    if (!hw_touch_two(&x0, &y0, &x1, &y1)) { s_pinch = false; return s_pinched; }
    lv_area_t a; lv_obj_get_coords(s_view, &a);
    double mx = (x0 + x1) / 2.0 - a.x1, my = (y0 + y1) / 2.0 - a.y1, d = hypot((double)(x1 - x0), (double)(y1 - y0));
    if (d < 20) return true;
    if (!s_pinch) { s_pinch = true; s_pinched = true; s_pd0 = d; s_pmx = mx; s_pmy = my; s_dragged = true; return true; }
    s_cx -= mx - s_pmx; s_cy -= my - s_pmy; s_pmx = mx; s_pmy = my;        // both fingers moving: pan
    if (d > s_pd0 * 1.6) { s_pd0 = d; zoom_at(1, mx, my); }
    else if (d < s_pd0 / 1.6) { s_pd0 = d; zoom_at(-1, mx, my); }
    else { clamp(); relayout(); }
    s_user_moved = true;
    return true;
}
static void drag_cb(lv_event_t *) {
    if (pinch_step()) return;
    lv_point_t v; lv_indev_get_vect(lv_indev_active(), &v);
    if (!v.x && !v.y) return;
    s_cx -= v.x; s_cy -= v.y; s_user_moved = true; s_dragged = true; clamp(); relayout();
}
static void zoom(int d) {
    int nz = s_z + d; if (nz < ZMIN || nz > ZMAX || nz > SRC[s_src].zmax) return;
    if (d > 0) { s_cx *= 2; s_cy *= 2; } else { s_cx /= 2; s_cy /= 2; }
    s_z = nz; clamp(); relayout();
}
static void zin_cb(lv_event_t *) { zoom(1); }
static void zout_cb(lv_event_t *) { zoom(-1); }
static void me_cb(lv_event_t *) {
    hx_status_t st; hx_get_status(&st);
    if (!st.gps_fix) return;
    center_on(st.lat, st.lon, s_z < 12 ? 12 : s_z); s_user_moved = false; relayout();
}
static lv_obj_t *mapbtn(lv_obj_t *p, int x, int y, const char *t, lv_event_cb_t cb) {
    lv_obj_t *b = lv_button_create(p); lv_obj_set_pos(b, x, y); lv_obj_set_size(b, 56, 56);
    lv_obj_set_style_bg_color(b, MC(0x121A24, card), 0); lv_obj_set_style_bg_opa(b, LV_OPA_90, 0);
    lv_obj_set_style_radius(b, 12, 0); lv_obj_set_style_border_color(b, MC(0x1F2C3A, line), 0); lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t); lv_obj_set_style_text_font(l, &hx_f24, 0); lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

// ---------------- MGRS grid and readout (LVGL lock) ----------------
#define NGRID 40
static lv_obj_t *s_gl[NGRID], *s_glb[NGRID];
static lv_point_precise_t s_gp[NGRID][5];
static double s_tap_lat, s_tap_lon; static bool s_tap;            // last tapped point (crosshair + readout)
static void readout(void) {
    if (!s_mg) return;
    double la, lo; const char *what;
    hx_status_t st; hx_get_status(&st);
    if (s_tap) { la = s_tap_lat; lo = s_tap_lon; what = "Tapped"; }
    else if (st.gps_fix) { la = st.lat; lo = st.lon; what = "You"; }
    else { la = px2lat(s_cy, s_z); lo = px2lon(s_cx, s_z); what = "Centre"; }
    char m[32], b[96];
    if (ll_to_mgrs(la, lo, 5, m, sizeof m)) snprintf(b, sizeof b, "%s  %s", what, m);
    else snprintf(b, sizeof b, "%s  %.5f, %.5f", what, la, lo);
    if (strcmp(lv_label_get_text(s_mg), b)) { lv_label_set_text(s_mg, b); lv_obj_align_to(s_mg, s_view, LV_ALIGN_BOTTOM_RIGHT, -4, -84); }   // grows left from the corner
    vis(s_mg, s_grid || s_tap);
}
static void grid_draw(double ox, double oy) {
    int used = 0;
    if (s_grid) {
        double clat = px2lat(s_cy, s_z), clon = px2lon(s_cx, s_z);
        utm_t c;
        if (fabs(clat) < 83 && ll_to_utm(clat, clon, 0, &c)) {
            double mpp = 156543.03392 * cos(clat * M_PI / 180) / (1 << s_z);
            static const double SP[] = { 100, 1000, 10000, 100000 };
            double sp = 100000; for (double v : SP) if (v / mpp >= 90) { sp = v; break; }
            // extent of the view in this zone's UTM (corners)
            double E0 = 1e12, E1 = -1e12, N0 = 1e12, N1 = -1e12;
            for (int i = 0; i < 4; i++) {
                double x = ox + (i & 1 ? s_w : 0), y = oy + (i & 2 ? s_h : 0); utm_t u;
                if (!ll_to_utm(px2lat(y, s_z), px2lon(x, s_z), c.zone, &u)) continue;
                if (u.e < E0) E0 = u.e;
                if (u.e > E1) E1 = u.e;
                if (u.n < N0) N0 = u.n;
                if (u.n > N1) N1 = u.n;
            }
            for (int axis = 0; axis < 2 && E0 < E1; axis++) {
                double a0 = axis ? N0 : E0, a1 = axis ? N1 : E1;
                for (double v = ceil(a0 / sp) * sp; v <= a1 && used < NGRID; v += sp) {
                    lv_point_precise_t *pt = s_gp[used];
                    for (int k = 0; k < 5; k++) {                     // 5 points: UTM lines bend a little on the map
                        double t = (axis ? E0 : N0) + ((axis ? E1 : N1) - (axis ? E0 : N0)) * k / 4.0, la, lo;
                        if (!utm_to_ll(c.zone, c.north, axis ? t : v, axis ? v : t, &la, &lo)) la = lo = 0;
                        pt[k].x = (lv_value_precise_t)(lon2px(lo, s_z) - ox); pt[k].y = (lv_value_precise_t)(lat2px(la, s_z) - oy);
                    }
                    lv_line_set_points(s_gl[used], pt, 5); vis(s_gl[used], true);
                    char b[12]; long km = ((long)llround(v) % 100000) / 1000;
                    if (sp >= 100000) b[0] = 0; else if (sp >= 1000) snprintf(b, sizeof b, "%02ld", km);
                    else snprintf(b, sizeof b, "%02ld.%ld", km, ((long)llround(v) % 1000) / 100);
                    lv_label_set_text(s_glb[used], b);
                    if (axis) lv_obj_set_pos(s_glb[used], 4, (int)pt[0].y - 9); else lv_obj_set_pos(s_glb[used], (int)pt[4].x + 3, 4);
                    vis(s_glb[used], b[0] != 0 && (axis ? pt[0].y > 20 && pt[0].y < s_h - 20 : pt[4].x > 20 && pt[4].x < s_w - 90));
                    used++;
                }
            }
        }
    }
    for (int i = used; i < NGRID; i++) { lv_obj_add_flag(s_gl[i], LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_glb[i], LV_OBJ_FLAG_HIDDEN); }
    if (s_tap) {
        double px = lon2px(s_tap_lon, s_z) - ox, py = lat2px(s_tap_lat, s_z) - oy;
        lv_obj_set_pos(s_cross, (int)px - 12, (int)py - 12); vis(s_cross, px > -12 && py > -12 && px < s_w + 12 && py < s_h + 12);
    } else lv_obj_add_flag(s_cross, LV_OBJ_FLAG_HIDDEN);
    readout();
}
static void press_cb(lv_event_t *) { s_dragged = false; s_pinch = false; s_pinched = false; }
static void tap_cb(lv_event_t *) {
    if (s_dragged) return;
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a; lv_obj_get_coords(s_view, &a);
    double x = s_cx - s_w / 2.0 + (p.x - a.x1), y = s_cy - s_h / 2.0 + (p.y - a.y1);
    double la = px2lat(y, s_z), lo = px2lon(fmod(fmod(x, (double)(TS << s_z)) + (TS << s_z), (double)(TS << s_z)), s_z);
    if (s_tap && fabs(la - s_tap_lat) < 1e-9 && fabs(lo - s_tap_lon) < 1e-9) s_tap = false;   // second tap on it: clear
    else { s_tap = true; s_tap_lat = la; s_tap_lon = lo; }
    relayout();
}

// ---------------- map style panel ----------------
static lv_obj_t *s_srcb[NSRC], *s_lookb[NLOOK], *s_gridsw, *s_hazsw;
static void style_changed(void) {
    __atomic_add_fetch(&s_gen, 1, __ATOMIC_RELAXED);
    for (int i = 0; i < NCACHE; i++) if (s_tiles[i].valid) { lv_image_cache_drop(&s_tiles[i].dsc); s_tiles[i].valid = false; }
    memset(s_fail, 0, sizeof s_fail);
    while (s_z > SRC[s_src].zmax) zoom(-1);
    lv_label_set_text(s_credit, SRC[s_src].credit);
    mprefs_save(); relayout();
}
static void style_marks(void) {
    for (int i = 0; i < NSRC; i++) { bool on = i == s_src; lv_obj_set_style_border_color(s_srcb[i], on ? MC(0x5CC8F0, acc) : MC(0x1F2C3A, line), 0); lv_obj_set_style_border_width(s_srcb[i], on ? 3 : 1, 0); }
    for (int i = 0; i < NLOOK; i++) { bool on = i == s_look; lv_obj_set_style_border_color(s_lookb[i], on ? MC(0x5CC8F0, acc) : MC(0x1F2C3A, line), 0); lv_obj_set_style_border_width(s_lookb[i], on ? 3 : 1, 0); }
    if (s_grid != lv_obj_has_state(s_gridsw, LV_STATE_CHECKED)) { if (s_grid) lv_obj_add_state(s_gridsw, LV_STATE_CHECKED); else lv_obj_remove_state(s_gridsw, LV_STATE_CHECKED); }
    if (s_haz != lv_obj_has_state(s_hazsw, LV_STATE_CHECKED)) { if (s_haz) lv_obj_add_state(s_hazsw, LV_STATE_CHECKED); else lv_obj_remove_state(s_hazsw, LV_STATE_CHECKED); }
}
static lv_obj_t *chip(lv_obj_t *p, int x, int y, int w, const char *t, lv_event_cb_t cb, int i) {
    lv_obj_t *b = lv_button_create(p); lv_obj_set_pos(b, x, y); lv_obj_set_size(b, w, 44);
    lv_obj_set_style_bg_color(b, MC(0x121A24, card), 0); lv_obj_set_style_radius(b, 8, 0); lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, t); lv_obj_set_style_text_font(l, &hx_f16, 0);
    lv_obj_set_style_text_color(l, MC(0xFFFFFF, text), 0); lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    return b;
}
static void src_cb(lv_event_t *e) { int i = (int)(intptr_t)lv_event_get_user_data(e); if (i == s_src) return; s_src = i; style_marks(); style_changed(); }
static void look_cb(lv_event_t *e) { int i = (int)(intptr_t)lv_event_get_user_data(e); if (i == s_look) return; s_look = i; style_marks(); style_changed(); }
static void panel_cb(lv_event_t *) { vis(s_panel, lv_obj_has_flag(s_panel, LV_OBJ_FLAG_HIDDEN)); if (!lv_obj_has_flag(s_panel, LV_OBJ_FLAG_HIDDEN)) { style_marks(); lv_obj_move_foreground(s_panel); } }
static void build_panel(lv_obj_t *page, int w) {
    s_panel = lv_obj_create(page);
    lv_obj_set_size(s_panel, 420, 348); lv_obj_set_pos(s_panel, w - 68 - 430, 12);
    lv_obj_set_style_bg_color(s_panel, MC(0x0B0F14, bg), 0); lv_obj_set_style_bg_opa(s_panel, LV_OPA_90, 0);
    lv_obj_set_style_border_color(s_panel, MC(0x1F2C3A, line), 0); lv_obj_set_style_radius(s_panel, 10, 0); lv_obj_set_style_pad_all(s_panel, 12, 0);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *t = lv_label_create(s_panel); lv_label_set_text(t, "MAP"); lv_obj_set_style_text_font(t, &hx_f14, 0); lv_obj_set_style_text_color(t, MC(0x7A8A9A, dim), 0);
    for (int i = 0; i < NSRC; i++) s_srcb[i] = chip(s_panel, i * 132, 20, 126, SRC[i].name, src_cb, i);
    lv_obj_t *t2 = lv_label_create(s_panel); lv_label_set_text(t2, "LOOK"); lv_obj_set_pos(t2, 0, 76); lv_obj_set_style_text_font(t2, &hx_f14, 0); lv_obj_set_style_text_color(t2, MC(0x7A8A9A, dim), 0);
    for (int i = 0; i < NLOOK; i++) s_lookb[i] = chip(s_panel, (i % 2) * 198, 96 + (i / 2) * 52, 192, LOOK_NAME[i], look_cb, i);
    lv_obj_t *t3 = lv_label_create(s_panel); lv_label_set_text(t3, "MGRS grid and tap for grid reference");
    lv_obj_set_pos(t3, 0, 218); lv_obj_set_style_text_font(t3, &hx_f16, 0); lv_obj_set_style_text_color(t3, MC(0xFFFFFF, text), 0);
    s_gridsw = lv_switch_create(s_panel); lv_obj_set_pos(s_gridsw, 330, 210); lv_obj_set_size(s_gridsw, 64, 34); lv_obj_set_ext_click_area(s_gridsw, 6);
    lv_obj_add_event_cb(s_gridsw, [](lv_event_t *) { s_grid = lv_obj_has_state(s_gridsw, LV_STATE_CHECKED); mprefs_save(); relayout(); }, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t *t4 = lv_label_create(s_panel); lv_label_set_text(t4, "Quakes and fires (Area desk)");
    lv_obj_set_pos(t4, 0, 262); lv_obj_set_style_text_font(t4, &hx_f16, 0); lv_obj_set_style_text_color(t4, MC(0xFFFFFF, text), 0);
    s_hazsw = lv_switch_create(s_panel); lv_obj_set_pos(s_hazsw, 330, 254); lv_obj_set_size(s_hazsw, 64, 34); lv_obj_set_ext_click_area(s_hazsw, 6);
    lv_obj_add_event_cb(s_hazsw, [](lv_event_t *) { s_haz = lv_obj_has_state(s_hazsw, LV_STATE_CHECKED); mprefs_save(); relayout(); }, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t *n = lv_label_create(s_panel); lv_label_set_text(n, "USGS maps cover the US only. Quakes and fires come from the Area desk (Alerts).");
    lv_obj_set_width(n, 396); lv_label_set_long_mode(n, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(n, 0, 298); lv_obj_set_style_text_font(n, &hx_f14, 0); lv_obj_set_style_text_color(n, MC(0x7A8A9A, dim), 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_HIDDEN);
}

extern "C" void map_build(lv_obj_t *page, int w, int h) {
    s_wlock = xSemaphoreCreateMutex();
    mprefs_load(); ramp_make();
    s_w = w; s_h = h; s_cols = w / TS + 2; s_rows = h / TS + 2;
    s_ct = (hx_contact_t *)heap_caps_calloc(HX_CONTACTS_MAX, sizeof(hx_contact_t), MALLOC_CAP_SPIRAM);
    s_img = (lv_obj_t **)heap_caps_calloc(s_cols * s_rows, sizeof(lv_obj_t *), MALLOC_CAP_SPIRAM);

    s_view = lv_obj_create(page);
    lv_obj_set_pos(s_view, 0, 0); lv_obj_set_size(s_view, w, h);
    lv_obj_set_style_bg_color(s_view, MM(0x0E151D, bg), 0); lv_obj_set_style_border_width(s_view, 0, 0);
    lv_obj_set_style_radius(s_view, 0, 0); lv_obj_set_style_pad_all(s_view, 0, 0);
    lv_obj_remove_flag(s_view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_view, drag_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_view, press_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_view, tap_cb, LV_EVENT_SHORT_CLICKED, NULL);
    for (int i = 0; i < s_cols * s_rows; i++) { s_img[i] = lv_image_create(s_view); lv_obj_add_flag(s_img[i], LV_OBJ_FLAG_HIDDEN); }
    for (int i = 0; i < NGRID; i++) {                // MGRS grid: above the tiles, under everything else
        s_gl[i] = lv_line_create(s_view); lv_obj_set_style_line_width(s_gl[i], 1, 0);
        lv_obj_set_style_line_color(s_gl[i], MM(0x9BE7FF, acc), 0); lv_obj_set_style_line_opa(s_gl[i], LV_OPA_70, 0);
        lv_obj_remove_flag(s_gl[i], (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE)); lv_obj_add_flag(s_gl[i], LV_OBJ_FLAG_HIDDEN);
        s_glb[i] = lv_label_create(s_view); lv_obj_set_style_text_font(s_glb[i], &hx_mono12, 0);
        lv_obj_set_style_text_color(s_glb[i], MC(0xFFFFFF, text), 0); lv_obj_set_style_bg_color(s_glb[i], lv_color_hex(hx_th()->bg), 0);
        lv_obj_set_style_bg_opa(s_glb[i], hx_th()->light ? LV_OPA_90 : LV_OPA_60, 0); lv_obj_set_style_pad_hor(s_glb[i], 2, 0); lv_obj_add_flag(s_glb[i], LV_OBJ_FLAG_HIDDEN);
    }
    ft_map_attach(s_view);                           // [FT] field test points: above the tiles, under the markers
    haz_build();                                     // quakes and fires: under your nodes' markers
    cq_build();                                      // Chasqui runners and team markers
    for (int i = 0; i < NMARK; i++) {
        lv_obj_t *d = lv_obj_create(s_view); lv_obj_set_size(d, 12, 12); lv_obj_set_style_radius(d, 6, 0);
        lv_obj_set_style_border_color(d, lv_color_hex(hx_th()->bg), 0); lv_obj_set_style_border_width(d, 2, 0);
        lv_obj_remove_flag(d, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE)); lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
        lv_obj_t *l = lv_label_create(s_view); lv_obj_set_style_text_font(l, &hx_f14, 0);
        lv_obj_set_style_text_color(l, MC(0xFFFFFF, text), 0); lv_obj_set_style_bg_color(l, lv_color_hex(hx_th()->bg), 0);
        lv_obj_set_style_bg_opa(l, hx_th()->light ? LV_OPA_90 : LV_OPA_60, 0); lv_obj_set_style_pad_hor(l, 3, 0);
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        s_mk[i] = {d, l};
    }
    s_cross = lv_label_create(s_view); lv_label_set_text(s_cross, LV_SYMBOL_PLUS);
    lv_obj_set_style_text_font(s_cross, &hx_f24, 0); lv_obj_set_style_text_color(s_cross, MM(0xFF4D4D, bad), 0);
    lv_obj_add_flag(s_cross, LV_OBJ_FLAG_HIDDEN);
    s_me = lv_obj_create(s_view); lv_obj_set_size(s_me, 18, 18); lv_obj_set_style_radius(s_me, 9, 0);
    lv_obj_set_style_bg_color(s_me, MM(0x22D3EE, acc), 0); lv_obj_set_style_border_color(s_me, MM(0xFFFFFF, text), 0);
    lv_obj_set_style_border_width(s_me, 3, 0); lv_obj_remove_flag(s_me, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_add_flag(s_me, LV_OBJ_FLAG_HIDDEN);

    mapbtn(page, w - 68, 12, LV_SYMBOL_PLUS, zin_cb);
    mapbtn(page, w - 68, 76, LV_SYMBOL_MINUS, zout_cb);
    mapbtn(page, w - 68, 140, LV_SYMBOL_GPS, me_cb);
    mapbtn(page, w - 68, 204, LV_SYMBOL_IMAGE, panel_cb);          // map style: source, look, MGRS grid
    mapbtn(page, w - 68, 268, "3D", [](lv_event_t *) { holo_open(); });   // Holo Terrain: 3D view of the SMF area
    lv_obj_t *rb = mapbtn(page, w - 68, 332, "Reach", [](lv_event_t *) { reachpg_open(0); });   // Reach: where your packets go
    lv_obj_set_style_text_font(lv_obj_get_child(rb, 0), &hx_f14, 0);
    lv_obj_t *a = lv_label_create(page); lv_label_set_text(a, SRC[s_src].credit); s_credit = a;
    lv_obj_set_style_text_font(a, &hx_f14, 0); lv_obj_set_style_text_color(a, MC(0x0B0F14, dim), 0);
    lv_obj_set_style_bg_color(a, MC(0xFFFFFF, card), 0); lv_obj_set_style_bg_opa(a, hx_th()->light ? LV_OPA_90 : LV_OPA_70, 0); lv_obj_set_style_pad_hor(a, 4, 0);
    lv_obj_align_to(a, s_view, LV_ALIGN_BOTTOM_RIGHT, -4, -4);     // stays on the map, not under a side panel
    s_status = lv_label_create(page); lv_obj_set_style_text_font(s_status, &hx_f16, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(hx_th()->text), 0); lv_obj_set_style_bg_color(s_status, lv_color_hex(hx_th()->bg), 0);
    lv_obj_set_style_bg_opa(s_status, hx_th()->light ? LV_OPA_90 : LV_OPA_70, 0); lv_obj_set_style_pad_all(s_status, 6, 0); lv_obj_set_pos(s_status, 8, 8);
    lv_label_set_text(s_status, ""); lv_obj_add_flag(s_status, LV_OBJ_FLAG_HIDDEN);   // no empty dark box before the first tick
    s_mg = lv_label_create(page); lv_obj_set_style_text_font(s_mg, &hx_mono16, 0);   // grid reference (bottom left)
    lv_obj_set_style_text_color(s_mg, lv_color_hex(hx_th()->text), 0); lv_obj_set_style_bg_color(s_mg, lv_color_hex(hx_th()->bg), 0);
    lv_obj_set_style_bg_opa(s_mg, LV_OPA_80, 0); lv_obj_set_style_pad_all(s_mg, 6, 0);
    lv_label_set_text(s_mg, ""); lv_obj_align_to(s_mg, s_view, LV_ALIGN_BOTTOM_RIGHT, -4, -84);   // above the credit and the attention banner
    lv_obj_add_flag(s_mg, LV_OBJ_FLAG_HIDDEN);
    build_panel(page, w);
    if (s_z > SRC[s_src].zmax) s_z = SRC[s_src].zmax;

    center_on(38.58, -121.49, 9);                    // Sacramento until GPS has a fix
    s_have_center = false;
    if (s_pend) { s_pend = false; if (s_pend_fit) map_fit(s_pend_ll[0], s_pend_ll[1], s_pend_ll[2], s_pend_ll[3]); else map_focus(s_pend_ll[0], s_pend_ll[1]); }
    xTaskCreatePinnedToCore(loader_task, "maptiles", 8192, NULL, 2, NULL, 0);
}

// ---------------- a map behind another drawing (Reach) ----------------
// Reach asks for "this place at this pixel, this zoom" in one of its three boxes; the tiles come from the same loader,
// SD card folders, source and credit as the Map page. One box is live at a time. While one is, the Map page (which
// Reach covers) gives up the loader and the tile cache, so a tile on screen is never replaced under it.
#define UN_COLS 4                                    // the widest box is 578 px: 578 / 256 + 2
#define UN_ROWS 4
static struct { lv_obj_t *box, *img[UN_COLS * UN_ROWS]; int w, h; } s_un[MAP_UNDER_N];
static double s_uox, s_uoy; static int s_uz;         // world pixel at the box's top left, zoom
extern "C" void map_under_build(int i, lv_obj_t *parent, int x, int y, int w, int h) {
    if (i < 0 || i >= MAP_UNDER_N || s_un[i].box) return;
    if (w > (UN_COLS - 1) * TS) w = (UN_COLS - 1) * TS;
    if (h > (UN_ROWS - 1) * TS) h = (UN_ROWS - 1) * TS;
    lv_obj_t *b = lv_obj_create(parent); lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y); lv_obj_set_size(b, w, h);
    lv_obj_remove_flag(b, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE)); lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
    for (int k = 0; k < UN_COLS * UN_ROWS; k++) { s_un[i].img[k] = lv_image_create(b); lv_obj_add_flag(s_un[i].img[k], LV_OBJ_FLAG_HIDDEN); }
    s_un[i].box = b; s_un[i].w = w; s_un[i].h = h;
}
static void want_none(void) { xSemaphoreTake(s_wlock, portMAX_DELAY); s_want_n = 0; xSemaphoreGive(s_wlock); }
static void under_layout(void) {
    if (s_ua < 0) return;
    const auto &u = s_un[s_ua];
    const int look = s_src == 2 ? LOOK_TH_PHOTO : LOOK_TH_LINE, n = 1 << s_uz;
    int tx0 = (int)floor(s_uox / TS), ty0 = (int)floor(s_uoy / TS), nw = 0;
    tkey_t want[UN_COLS * UN_ROWS];
    for (int r = 0; r < UN_ROWS; r++) for (int c = 0; c < UN_COLS; c++) {
        lv_obj_t *im = u.img[r * UN_COLS + c];
        int tx = tx0 + c, ty = ty0 + r, sx = (int)lround(tx * (double)TS - s_uox), sy = (int)lround(ty * (double)TS - s_uoy);
        if (ty < 0 || ty >= n || sx >= u.w || sy >= u.h || sx + TS <= 0 || sy + TS <= 0) { vis(im, false); continue; }
        int wx = ((tx % n) + n) % n;
        tile_t *t = cache_find(s_uz, wx, ty, look);
        if (!t) { vis(im, false); want[nw++] = {s_uz, wx, ty, look}; continue; }
        t->used = ++s_use_clock;
        lv_obj_set_pos(im, sx, sy);
        if (lv_image_get_src(im) != &t->dsc) lv_image_set_src(im, &t->dsc); else lv_obj_invalidate(im);   // same slot, maybe new pixels
        vis(im, true);
    }
    xSemaphoreTake(s_wlock, portMAX_DELAY); memcpy(s_want, want, sizeof(tkey_t) * nw); s_want_n = nw; xSemaphoreGive(s_wlock);
}
extern "C" bool map_under_show(int i, double lat, double lon, int z, int px, int py) {
    if (i < 0 || i >= MAP_UNDER_N || !s_un[i].box || !s_view || z < ZMIN || z > map_under_zmax() || !isfinite(lat) || !isfinite(lon)) { map_under_hide(); return false; }
    if (s_ua != i) { if (s_ua >= 0) vis(s_un[s_ua].box, false); s_ua = i; }
    double world = (double)(TS << z);
    s_uz = z; s_uox = hx_mx(lon) * world - px; s_uoy = hx_my(lat) * world - py;
    under_layout(); vis(s_un[i].box, true);
    return true;
}
extern "C" void map_under_pan(int dx, int dy) {       // while a finger drags: the drawing over it moves by the same
    if (s_ua < 0) return;
    s_uox -= dx; s_uoy -= dy; under_layout();
}
extern "C" void map_under_hide(void) {
    if (s_ua < 0) return;
    vis(s_un[s_ua].box, false); s_ua = -1;
    if (s_visible) relayout(); else want_none();
}
extern "C" int map_under_zmax(void) { return SRC[s_src].zmax < 16 ? SRC[s_src].zmax : 16; }
extern "C" const char *map_credit(void) { return SRC[s_src].credit; }

extern "C" void map_show(bool v) {
    s_visible = v;
    if (v) { s_ct_n = hx_get_contacts(s_ct, HX_CONTACTS_MAX); relayout(); }
    else { xSemaphoreTake(s_wlock, portMAX_DELAY); s_want_n = 0; xSemaphoreGive(s_wlock); }
}

// Centre on one point (Fleet: "Show on map"), at street level or closer if already zoomed in. Counts as a user
// move, so the GPS auto-centre leaves it alone. Nonsense coordinates are ignored. Before map_build it is kept for later.
// (a latitude past the Mercator limit of 85.05 is still shown: lat2px pins it to the top or bottom of the world)
static bool ll_ok(double lat, double lon) { return isfinite(lat) && isfinite(lon) && fabs(lat) <= 90.0 && fabs(lon) <= 180.0; }
extern "C" void map_focus(double lat, double lon) {
    if (!ll_ok(lat, lon)) return;
    if (!s_view) { s_pend = true; s_pend_fit = false; s_pend_ll[0] = lat; s_pend_ll[1] = lon; return; }
    center_on(lat, lon, s_z < 13 ? 13 : s_z); s_user_moved = true;
    if (s_visible) relayout();
}
// Fit a box (field test track) in the view with a margin: the closest zoom (up to 16) where it all shows.
extern "C" void map_fit(double lat1, double lon1, double lat2, double lon2) {
    if (!ll_ok(lat1, lon1) || !ll_ok(lat2, lon2)) return;
    if (!s_view || s_w <= 0 || s_h <= 0) { s_pend = true; s_pend_fit = true; s_pend_ll[0] = lat1; s_pend_ll[1] = lon1; s_pend_ll[2] = lat2; s_pend_ll[3] = lon2; return; }
    int z = 16;
    for (; z > ZMIN; z--)
        if (fabs(lon2px(lon2, z) - lon2px(lon1, z)) <= s_w - 160 && fabs(lat2px(lat2, z) - lat2px(lat1, z)) <= s_h - 120) break;
    s_z = z;
    s_cx = (lon2px(lon1, z) + lon2px(lon2, z)) / 2; s_cy = (lat2px(lat1, z) + lat2px(lat2, z)) / 2;
    s_have_center = true; s_user_moved = true; clamp();
    if (s_visible) relayout();
}

extern "C" void map_tick(void) {
    if (!s_visible) return;
    static int n = 0;
    hx_status_t st; hx_get_status(&st);
    if (!s_have_center && !s_user_moved && st.gps_fix) { center_on(st.lat, st.lon, 12); relayout(); }
    if (++n % 5 == 0) {
        s_ct_n = hx_get_contacts(s_ct, HX_CONTACTS_MAX);
        static uint32_t arv; uint32_t v = area_version();
        if (v != arv) { arv = v; s_ar_ok = area_get(&s_ar); }
        relayout();
    }
    { static uint32_t cqv; chq_state_t cs; chq_get(&cs);           // team layer: refresh when anything changed
        if (cs.ver != cqv || n % 30 == 0) { cqv = cs.ver; s_cqrn = cs.on ? chq_runners(s_cqr, CHQ_RUNNERS) : 0; s_cqmn = cs.on ? chq_marks(s_cqm, CHQ_MARKS) : 0; relayout(); }
    }
    net_status_t ns; net_get_status(&ns);
    char b[96];
    int left = s_loading;
    if (!hw_sd_ok() && !ns.connected) snprintf(b, sizeof b, "No SD card and no Wi-Fi: map tiles can't load");
    else if (left && !prefs()->maps) snprintf(b, sizeof b, "Map downloads are off (Settings > Options): only saved tiles show");
    else if (left && !ns.connected) snprintf(b, sizeof b, "Offline: only saved tiles show");
    else if (left) snprintf(b, sizeof b, "Loading %d tiles...", left);
    else snprintf(b, sizeof b, "Zoom %d%s", s_z, hw_sd_ok() ? "" : "  (no SD card: tiles aren't saved)");
    if (strcmp(lv_label_get_text(s_status), b)) lv_label_set_text(s_status, b);
    vis(s_status, b[0] != 0);
}

extern "C" bool map_debug_center(uint16_t *out, int *z, int *x, int *y) {
    bool ok = false;
    if (!s_view || !lvgl_port_lock(1000)) return false;
    int tx = (int)floor(s_cx / TS), ty = (int)floor(s_cy / TS), n = 1 << s_z;
    tx = ((tx % n) + n) % n;
    tile_t *t = cache_find(s_z, tx, ty, s_look);
    if (t && t->px) { memcpy(out, t->px, TS * TS * 2); *z = s_z; *x = tx; *y = ty; ok = true; }
    lvgl_port_unlock();
    return ok;
}

// where a team marker would go: the tapped point, else the centre of the view (LVGL lock held)
extern "C" bool map_target(double *la, double *lo, bool *tapped) {
    if (!s_view) return false;
    if (s_tap) { *la = s_tap_lat; *lo = s_tap_lon; if (tapped) *tapped = true; return true; }
    *la = px2lat(s_cy, s_z); *lo = px2lon(s_cx, s_z); if (tapped) *tapped = false; return true;
}
