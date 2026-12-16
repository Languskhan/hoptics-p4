// Live map. OSM tile policy: tiles are only fetched for the area on screen (never bulk), one at a time, with an
// identifying User-Agent, cached on the SD card and shown with "© OpenStreetMap contributors".
// Security: only https://tile.openstreetmap.org (CA-checked), responses size-capped, a tile is cached only after
// it decodes as a 256x256 PNG, file paths are built from numbers we compute (never from network data).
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
#include "node.h"
#include "net.h"
#include "hw.h"
#include "map.h"
bool map_banner_busy(int x1, int y1, int x2, int y2);   // ui_home.cpp: the attention banner covers this box
#include "fonts.h"
#include "theme.h"
#include "ui_fieldtest.h"   // [FT]
#include "fieldtest_calc.h"  // ft_utf8_trim

static const char *TAG = "MAP";
#define TS 256
#define NCACHE 32
#define NWANT 24
#define MAX_PNG (200 * 1024)
#define ZMIN 3
#define ZMAX 17
#define NMARK 160

// ---------------- Web Mercator (pixels at zoom z) ----------------
static double lon2px(double lon, int z) { return (lon + 180.0) / 360.0 * (TS << z); }
static double lat2px(double lat, int z) {
    if (lat > 85.0511) lat = 85.0511;
    if (lat < -85.0511) lat = -85.0511;
    double r = lat * M_PI / 180.0;
    return (1.0 - log(tan(r) + 1.0 / cos(r)) / M_PI) / 2.0 * (TS << z);
}

// ---------------- tile cache (touched only with the LVGL lock held) ----------------
typedef struct { int z, x, y; bool valid; uint32_t used; uint16_t *px; lv_image_dsc_t dsc; } tile_t;
static tile_t s_tiles[NCACHE];
static uint32_t s_use_clock;
static tile_t *cache_find(int z, int x, int y) {
    for (int i = 0; i < NCACHE; i++) if (s_tiles[i].valid && s_tiles[i].z == z && s_tiles[i].x == x && s_tiles[i].y == y) return &s_tiles[i];
    return NULL;
}

// ---------------- wanted list (UI writes, loader reads) ----------------
typedef struct { int z, x, y; } tkey_t;
static SemaphoreHandle_t s_wlock;
static tkey_t s_want[NWANT]; static int s_want_n;
typedef struct { tkey_t k; int64_t until; } fail_t;
static fail_t s_fail[32]; static int s_fail_i;

// ---------------- view state (LVGL lock) ----------------
static lv_obj_t *s_view, *s_status, **s_img;
static int s_w, s_h, s_cols, s_rows, s_z = 9;
static double s_cx, s_cy;
static bool s_visible, s_user_moved, s_have_center;
typedef struct { lv_obj_t *dot, *lbl; } mark_t;
EXT_RAM_BSS_ATTR static mark_t s_mk[NMARK];
static lv_obj_t *s_me;
static hx_contact_t *s_ct; static int s_ct_n;
static volatile int s_loading;

static void relayout(void);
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

static int fetch(const tkey_t &k, uint8_t *buf, int cap) {
    char url[96]; snprintf(url, sizeof url, "https://tile.openstreetmap.org/%d/%d/%d.png", k.z, k.x, k.y);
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
static void mkdirs(int z, int x) {
    char p[48];
    snprintf(p, sizeof p, "/sd/tiles"); mkdir(p, 0755);
    snprintf(p, sizeof p, "/sd/tiles/%d", z); mkdir(p, 0755);
    snprintf(p, sizeof p, "/sd/tiles/%d/%d", z, x); mkdir(p, 0755);
}
// LVGL's bundled lodepng is modified: it returns an lv_draw_buf_t* (not raw bytes). With LCT_RGBA/8 the pixels
// are R,G,B,A per pixel in buf->data with stride 4*w. It must be freed with lv_draw_buf_destroy.
extern "C" unsigned lodepng_decode32(unsigned char **out, unsigned *w, unsigned *h, const unsigned char *in, size_t insize);
static bool decode(const uint8_t *png, int n, uint16_t *out) {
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
    const bool night = hx_th()->night;                 // Night red theme: dim red map (luminance only), no other colour
    if (ok) for (int y = 0; y < TS; y++) {
        const uint8_t *row = b->data + (size_t)y * b->header.stride;
        for (int x = 0; x < TS; x++) {
            const uint8_t *p = row + 4 * x;
            if (night) { unsigned l = (p[0] * 77u + p[1] * 150u + p[2] * 29u) >> 8; out[y * TS + x] = (uint16_t)(((l * 120u / 255u) >> 3) << 11); }
            else out[y * TS + x] = (uint16_t)(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
        }
    }
    if (b) lv_draw_buf_destroy(b);
    return ok;
}

static void loader_task(void *) {
    uint8_t *png = (uint8_t *)heap_caps_malloc(MAX_PNG, MALLOC_CAP_SPIRAM);
    uint16_t *scratch = (uint16_t *)heap_caps_malloc(TS * TS * 2, MALLOC_CAP_SPIRAM);
    if (!png || !scratch) { ESP_LOGE(TAG, "no memory"); vTaskDelete(NULL); return; }
    // SD card after ESP-Hosted has started the shared SDMMC controller (a few seconds after boot)
    for (int i = 0; i < 8 && !hw_sd_mount(); i++) vTaskDelay(pdMS_TO_TICKS(4000));
    if (!hw_sd_ok()) ESP_LOGW(TAG, "no SD card: map tiles won't be saved");
    for (;;) {
        tkey_t k; bool have = false; int left = 0;
        xSemaphoreTake(s_wlock, portMAX_DELAY);
        for (int i = 0; i < s_want_n; i++) if (!failed_recently(s_want[i])) { if (!have) { k = s_want[i]; have = true; } left++; }
        xSemaphoreGive(s_wlock);
        s_loading = left;
        if (!have) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }

        char path[48]; snprintf(path, sizeof path, "/sd/tiles/%d/%d/%d.png", k.z, k.x, k.y);
        int n = -1; bool from_net = false;
        if (hw_sd_ok()) {
            FILE *f = fopen(path, "rb");
            if (f) { n = (int)fread(png, 1, MAX_PNG, f); fclose(f); if (n >= MAX_PNG) n = -1; }
        }
        if (n <= 0) {
            net_status_t ns; net_get_status(&ns);
            if (!ns.connected) { mark_failed(k, 15); continue; }
            n = fetch(k, png, MAX_PNG); from_net = true;
            if (n <= 0) { mark_failed(k, 60); continue; }
        }
        if (!decode(png, n, scratch)) {
            ESP_LOGW(TAG, "bad tile %d/%d/%d", k.z, k.x, k.y);
            if (!from_net) remove(path);
            mark_failed(k, 300); continue;
        }
        if (from_net && hw_sd_ok()) {                     // keep it for offline use: write .tmp then rename
            mkdirs(k.z, k.x);
            char tmp[48]; snprintf(tmp, sizeof tmp, "/sd/tiles/%d/%d/%d.tmp", k.z, k.x, k.y);
            FILE *f = fopen(tmp, "wb");
            if (f) { bool w = fwrite(png, 1, n, f) == (size_t)n; fclose(f); if (w) { remove(path); rename(tmp, path); } else remove(tmp); }
        }
        // hand the pixels to the cache: swap buffers with the least recently used slot
        if (lvgl_port_lock(1000)) {
            if (!cache_find(k.z, k.x, k.y)) {
                tile_t *t = &s_tiles[0];
                for (int i = 0; i < NCACHE; i++) { if (!s_tiles[i].valid) { t = &s_tiles[i]; break; } if (s_tiles[i].used < t->used) t = &s_tiles[i]; }
                if (t->valid) lv_image_cache_drop(&t->dsc);
                uint16_t *old = t->px; t->px = scratch; scratch = old;
                if (!scratch) scratch = (uint16_t *)heap_caps_malloc(TS * TS * 2, MALLOC_CAP_SPIRAM);
                t->z = k.z; t->x = k.x; t->y = k.y; t->valid = true; t->used = ++s_use_clock;
                memset(&t->dsc, 0, sizeof t->dsc);
                t->dsc.header.magic = LV_IMAGE_HEADER_MAGIC; t->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
                t->dsc.header.w = TS; t->dsc.header.h = TS; t->dsc.header.stride = TS * 2;
                t->dsc.data_size = TS * TS * 2; t->dsc.data = (const uint8_t *)t->px;
                if (s_visible) relayout();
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
// Night red theme: every map colour comes from the palette instead (nothing bright or non-red at night)
#define MC(day, field) lv_color_hex(hx_th()->night ? hx_th()->field : (uint32_t)(day))
static lv_color_t type_color(uint8_t t) {
    if (hx_th()->night) return lv_color_hex(t == 2 ? hx_th()->warn : t == 3 ? hx_th()->soft : t == 1 ? hx_th()->good : hx_th()->mute);
    switch (t) { case 2: return lv_color_hex(0xF59E0B); case 3: return lv_color_hex(0xA78BFA); case 1: return lv_color_hex(0x34D399); default: return lv_color_hex(0x7A8A9A); }
}
// Show/hide only on a change: clearing HIDDEN on a visible object still invalidates it
static void vis(lv_obj_t *o, bool on) {
    if (on == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }
}
static void relayout(void) {
    if (!s_view) return;
    const int world = TS << s_z;
    double ox = s_cx - s_w / 2.0, oy = s_cy - s_h / 2.0;
    // Panning or zooming moves 16 tiles and up to 160 markers, each invalidating its old and new spot; past 32 dirty
    // areas LVGL redraws the whole screen (side drawer and top bar too). Invalidate just the map area once instead.
    static int lz = -1; static double lcx, lcy;
    bool inv = false;
    if (s_z != lz || s_cx != lcx || s_cy != lcy) { lz = s_z; lcx = s_cx; lcy = s_cy; lv_obj_invalidate(s_view); inv = true; }
    ft_map_view(ox, oy, s_z, s_w, s_h);              // [FT] (moves with the view; the map invalidation above redraws it)
    int tx0 = (int)floor(ox / TS), ty0 = (int)floor(oy / TS);
    tkey_t want[NWANT]; int nw = 0;
    for (int r = 0; r < s_rows; r++) for (int c = 0; c < s_cols; c++) {
        lv_obj_t *im = s_img[r * s_cols + c];
        int tx = tx0 + c, ty = ty0 + r;
        int sx = (int)lround(tx * (double)TS - ox), sy = (int)lround(ty * (double)TS - oy);
        if (ty < 0 || ty >= (1 << s_z) || sx >= s_w || sy >= s_h || sx + TS <= 0 || sy + TS <= 0) { lv_obj_add_flag(im, LV_OBJ_FLAG_HIDDEN); continue; }
        int wx = ((tx % (1 << s_z)) + (1 << s_z)) % (1 << s_z);
        tile_t *t = cache_find(s_z, wx, ty);
        lv_obj_set_pos(im, sx, sy);
        if (t) {
            t->used = ++s_use_clock;
            if (lv_image_get_src(im) != &t->dsc) lv_image_set_src(im, &t->dsc);
            vis(im, true);
        } else {
            lv_obj_add_flag(im, LV_OBJ_FLAG_HIDDEN);
            if (nw < NWANT) want[nw++] = {s_z, wx, ty};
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
        lv_color_t col = mine ? MC(0x5CC8F0, acc) : type_color(c->type);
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
static void drag_cb(lv_event_t *) {
    lv_point_t v; lv_indev_get_vect(lv_indev_active(), &v);
    if (!v.x && !v.y) return;
    s_cx -= v.x; s_cy -= v.y; s_user_moved = true; clamp(); relayout();
}
static void zoom(int d) {
    int nz = s_z + d; if (nz < ZMIN || nz > ZMAX) return;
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

extern "C" void map_build(lv_obj_t *page, int w, int h) {
    s_wlock = xSemaphoreCreateMutex();
    s_w = w; s_h = h; s_cols = w / TS + 2; s_rows = h / TS + 2;
    s_ct = (hx_contact_t *)heap_caps_calloc(HX_CONTACTS_MAX, sizeof(hx_contact_t), MALLOC_CAP_SPIRAM);
    s_img = (lv_obj_t **)heap_caps_calloc(s_cols * s_rows, sizeof(lv_obj_t *), MALLOC_CAP_SPIRAM);

    s_view = lv_obj_create(page);
    lv_obj_set_pos(s_view, 0, 0); lv_obj_set_size(s_view, w, h);
    lv_obj_set_style_bg_color(s_view, MC(0x0E151D, bg), 0); lv_obj_set_style_border_width(s_view, 0, 0);
    lv_obj_set_style_radius(s_view, 0, 0); lv_obj_set_style_pad_all(s_view, 0, 0);
    lv_obj_remove_flag(s_view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_view, drag_cb, LV_EVENT_PRESSING, NULL);
    for (int i = 0; i < s_cols * s_rows; i++) { s_img[i] = lv_image_create(s_view); lv_obj_add_flag(s_img[i], LV_OBJ_FLAG_HIDDEN); }
    ft_map_attach(s_view);                           // [FT] field test points: above the tiles, under the markers
    for (int i = 0; i < NMARK; i++) {
        lv_obj_t *d = lv_obj_create(s_view); lv_obj_set_size(d, 12, 12); lv_obj_set_style_radius(d, 6, 0);
        lv_obj_set_style_border_color(d, lv_color_hex(hx_th()->bg), 0); lv_obj_set_style_border_width(d, 2, 0);
        lv_obj_remove_flag(d, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE)); lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
        lv_obj_t *l = lv_label_create(s_view); lv_obj_set_style_text_font(l, &hx_f14, 0);
        lv_obj_set_style_text_color(l, MC(0xFFFFFF, text), 0); lv_obj_set_style_bg_color(l, lv_color_hex(hx_th()->bg), 0);
        lv_obj_set_style_bg_opa(l, LV_OPA_60, 0); lv_obj_set_style_pad_hor(l, 3, 0);
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        s_mk[i] = {d, l};
    }
    s_me = lv_obj_create(s_view); lv_obj_set_size(s_me, 18, 18); lv_obj_set_style_radius(s_me, 9, 0);
    lv_obj_set_style_bg_color(s_me, MC(0x22D3EE, acc), 0); lv_obj_set_style_border_color(s_me, MC(0xFFFFFF, text), 0);
    lv_obj_set_style_border_width(s_me, 3, 0); lv_obj_remove_flag(s_me, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_add_flag(s_me, LV_OBJ_FLAG_HIDDEN);

    mapbtn(page, w - 68, 12, LV_SYMBOL_PLUS, zin_cb);
    mapbtn(page, w - 68, 76, LV_SYMBOL_MINUS, zout_cb);
    mapbtn(page, w - 68, 140, LV_SYMBOL_GPS, me_cb);
    lv_obj_t *a = lv_label_create(page); lv_label_set_text(a, "\xC2\xA9 OpenStreetMap contributors");
    lv_obj_set_style_text_font(a, &hx_f14, 0); lv_obj_set_style_text_color(a, MC(0x0B0F14, dim), 0);
    lv_obj_set_style_bg_color(a, MC(0xFFFFFF, card), 0); lv_obj_set_style_bg_opa(a, LV_OPA_70, 0); lv_obj_set_style_pad_hor(a, 4, 0);
    lv_obj_align_to(a, s_view, LV_ALIGN_BOTTOM_RIGHT, -4, -4);     // stays on the map, not under a side panel
    s_status = lv_label_create(page); lv_obj_set_style_text_font(s_status, &hx_f16, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(hx_th()->text), 0); lv_obj_set_style_bg_color(s_status, lv_color_hex(hx_th()->bg), 0);
    lv_obj_set_style_bg_opa(s_status, LV_OPA_70, 0); lv_obj_set_style_pad_all(s_status, 6, 0); lv_obj_set_pos(s_status, 8, 8);
    lv_label_set_text(s_status, ""); lv_obj_add_flag(s_status, LV_OBJ_FLAG_HIDDEN);   // no empty dark box before the first tick

    center_on(38.58, -121.49, 9);                    // Sacramento until GPS has a fix
    s_have_center = false;
    if (s_pend) { s_pend = false; if (s_pend_fit) map_fit(s_pend_ll[0], s_pend_ll[1], s_pend_ll[2], s_pend_ll[3]); else map_focus(s_pend_ll[0], s_pend_ll[1]); }
    xTaskCreatePinnedToCore(loader_task, "maptiles", 8192, NULL, 2, NULL, 0);
}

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
    if (++n % 5 == 0) { s_ct_n = hx_get_contacts(s_ct, HX_CONTACTS_MAX); relayout(); }
    net_status_t ns; net_get_status(&ns);
    char b[96];
    int left = s_loading;
    if (!hw_sd_ok() && !ns.connected) snprintf(b, sizeof b, "No SD card and no Wi-Fi: map tiles can't load");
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
    tile_t *t = cache_find(s_z, tx, ty);
    if (t && t->px) { memcpy(out, t->px, TS * TS * 2); *z = s_z; *x = tx; *y = ty; ok = true; }
    lvgl_port_unlock();
    return ok;
}
