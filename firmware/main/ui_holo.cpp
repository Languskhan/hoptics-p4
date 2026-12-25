// Holo Terrain: a 3D view of the SMF area (Chico to Galt), or of the user's own area from a terrain file on the SD
// card (made on the Hoptics website), on real elevation, at true horizontal scale.
// Your located contacts stand on it as pillars (repeaters tall, companions short), line-of-sight paths join
// repeaters within 45 km, and each new received flood packet is traced hop by hop along its real path
// (path hashes matched to contacts) to you. Opened from the Map page; drag to orbit, pinch to zoom.
//
// The terrain is drawn in software into one of two PSRAM frames (1024x600 RGB565) by a low-priority task,
// then shown as an image; the pillars, paths and packets are LVGL objects on top, placed with the camera of
// the frame on screen so they never drift from the ground. Nothing here transmits.
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>
#include <time.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "node.h"
#include "area.h"
#include "hw.h"
#include "tm.h"
#include "ui_int.h"

#define TAG "HOLO"
#define SW 1024
#define SH 600

// ---------------- terrain data ----------------
// Built in: main/terrain/smf_dem.bin (HXD1, the SMF area). Anyone's own area: /sd/files/terrain.hxd (HXD2, made on the
// Hoptics website and uploaded on the dashboard's SD card list), read once when the 3D view is first opened. A card
// file that fails any check in dem_fmt.h is ignored (the built-in map is shown, with a note saying why).
#include <sys/stat.h>
#include "dem_fmt.h"
#define DEM_SD "/sd/files/terrain.hxd"
extern const uint8_t dem_s[] asm("_binary_smf_dem_bin_start");
extern const uint8_t dem_e[] asm("_binary_smf_dem_bin_end");
static int GW, GH;
static float W0, E0, N0, S0, KX, KY;           // bounds and size in km
static const uint8_t *DEMB;                     // little-endian u16 grid, row 0 = north
static uint8_t *s_dem_sd;                       // the card file, in PSRAM (kept: DEMB points into it)
static char s_area[DEM_NAME];                   // "" = built-in SMF map
static char s_dem_note[160];                    // why a card file wasn't used (toast, once)
static char s_dem_why[128];                      // the same, kept on the help line while the built-in map shows
static bool s_dem_skip;                         // the card map didn't fit in memory: use the built-in one
static struct stat s_dem_st;                    // the card file that was read (to notice a new one)
// Scale for areas bigger or smaller than SMF, and colours for its height range. The built-in map keeps the exact
// values it always had, so it looks the same as before.
static float SC = 1.f, H_LO = 0.f, H_SPAN = 1800.f, SLK = 90.f, RELIEF = 2431.f;
static bool dem_from_sd(dem_info_t *o) {
    struct stat st;
    if (s_dem_skip || !hw_sd_ok() || stat(DEM_SD, &st) != 0) return false;   // no card or no file: built-in, no note
    s_dem_st = st;
    if (!S_ISREG(st.st_mode) || st.st_size < DEM_HDR2 || (size_t)st.st_size > DEM_FILE_MAX) {
        const char *why = S_ISREG(st.st_mode) && st.st_size > DEM_HDR2 ? "too big (make it again on the website)" : "not a terrain file";
        snprintf(s_dem_note, sizeof s_dem_note, "Can't use terrain.hxd on the SD card: %s. Showing the built-in map.", why);
        snprintf(s_dem_why, sizeof s_dem_why, "terrain.hxd on the SD card wasn't used: %s.", why); return false;
    }
    size_t n = (size_t)st.st_size;
    uint8_t *b = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (!b) {
        snprintf(s_dem_note, sizeof s_dem_note, "Not enough memory to load terrain.hxd. Showing the built-in map. Restart the console to try again.");
        snprintf(s_dem_why, sizeof s_dem_why, "terrain.hxd on the SD card wasn't used: not enough memory. Restart the console to try again."); return false;
    }
    FILE *f = fopen(DEM_SD, "rb"); size_t got = 0;
    if (f) { got = fread(b, 1, n, f); if (fgetc(f) != EOF) got = 0; fclose(f); }   // exactly n bytes, no more
    const char *why = got == n ? dem_check(b, n, false, o) : "couldn't be read from the card";
    if (why) {
        snprintf(s_dem_note, sizeof s_dem_note, "Can't use terrain.hxd on the SD card: %s. Showing the built-in map.", why);
        snprintf(s_dem_why, sizeof s_dem_why, "terrain.hxd on the SD card wasn't used: %s.", why);
        heap_caps_free(b); return false;
    }
    s_dem_sd = b;
    return true;
}
static bool dem_init(void) {
    if (GW) return true;
    dem_info_t o;
    bool sd = dem_from_sd(&o);
    if (!sd && dem_check(dem_s, (size_t)(dem_e - dem_s), true, &o)) return false;
    W0 = o.west; E0 = o.east; N0 = o.north; S0 = o.south; KX = o.kx; KY = o.ky; DEMB = o.grid;
    if (sd) {
        snprintf(s_area, sizeof s_area, "%s", o.name);
        SC = fminf(fmaxf(fmaxf(KX, KY) / 182.4f, .1f), 4.f);                   // 182.4 km: the SMF map's longest side
        H_LO = o.hmin; RELIEF = (float)(o.hmax - o.hmin); H_SPAN = fmaxf(40.f, RELIEF * .75f);   // flat land still shades
        SLK = 90.f * fmaxf(KX / (o.w - 1), .01f) / .632f;                       // slope shading per grid cell, as on SMF
        ESP_LOGI(TAG, "terrain from SD: %s, %dx%d, %.2f..%.2f, %.2f..%.2f", s_area, o.w, o.h, W0, E0, S0, N0);
    }
    GW = o.w; GH = o.h;
    return true;
}
static void dem_builtin_again(void) {            // drop the card map, back to the built-in one with its own values
    heap_caps_free(s_dem_sd); s_dem_sd = NULL; s_dem_skip = true; s_area[0] = 0; GW = GH = 0;
    SC = 1.f; H_LO = 0.f; H_SPAN = 1800.f; SLK = 90.f; RELIEF = 2431.f;
}
static inline float hg(int i, int j) { const uint8_t *p = DEMB + 2 * ((size_t)j * GW + i); return (float)(p[0] | p[1] << 8); }
static float h_at(float lat, float lon) {         // bilinear, clamped to the grid
    float fx = (lon - W0) / (E0 - W0) * (GW - 1), fy = (N0 - lat) / (N0 - S0) * (GH - 1);
    fx = fminf(fmaxf(fx, 0.f), GW - 1.001f);
    fy = fminf(fmaxf(fy, 0.f), GH - 1.001f);
    int i = (int)fx, j = (int)fy; float a = fx - i, c = fy - j;
    return hg(i, j) * (1 - a) * (1 - c) + hg(i + 1, j) * a * (1 - c) + hg(i, j + 1) * (1 - a) * c + hg(i + 1, j + 1) * a * c;
}
static inline bool in_area(float lat, float lon) { return lat > S0 && lat < N0 && lon > W0 && lon < E0; }
static inline void to_km(float lat, float lon, float *x, float *y) {
    *x = (lon - W0) / (E0 - W0) * KX - KX / 2; *y = (lat - S0) / (N0 - S0) * KY - KY / 2;
}

// ---------------- camera and projection ----------------
typedef struct { float yaw, pitch, dist, exag, cx, cy; } cam_t;   // cx, cy: the ground point it looks at (km from the middle)
static cam_t CAM0 = {0.f, 0.70f, 270.f, 8.f, 0.f, 0.f};   // set for the loaded area in build()
static inline bool proj(const cam_t *c, float x, float y, float z, float *sx, float *sy, float *dp) {
    x -= c->cx; y -= c->cy;
    float cy = cosf(c->yaw), sy_ = sinf(c->yaw);
    float X = x * cy - y * sy_, Y = x * sy_ + y * cy;
    float cp = cosf(c->pitch), sp = sinf(c->pitch), Z = z * c->exag / 1000.f;
    float d = Y * cp - Z * sp + c->dist, up = Y * sp + Z * cp;
    if (d < 5.f * SC) return false;
    float f = 900.f / d;
    *sx = 512.f + X * f; *sy = 262.f - up * f; *dp = d;
    return true;
}

// ---------------- software renderer (task or, in the simulator, inline) ----------------
static inline uint16_t rgb(int r, int g, int b) {
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
static inline uint16_t mix(uint16_t a, uint16_t b, int t) {   // t/256 of b over a
    int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
    return (uint16_t)(((ar + ((br - ar) * t >> 8)) << 11) | ((ag + ((bg - ag) * t >> 8)) << 5) | (ab + ((bb - ab) * t >> 8)));
}
static void tri(uint16_t *px, float x0, float y0, float x1, float y1, float x2, float y2, uint16_t col) {
    if (y0 > y1) { float t = y0; y0 = y1; y1 = t; t = x0; x0 = x1; x1 = t; }
    if (y0 > y2) { float t = y0; y0 = y2; y2 = t; t = x0; x0 = x2; x2 = t; }
    if (y1 > y2) { float t = y1; y1 = y2; y2 = t; t = x1; x1 = x2; x2 = t; }
    if (y2 < 0 || y0 >= SH || y2 - y0 < 0.01f) return;
    int ya = (int)ceilf(y0), yb = (int)ceilf(y2) - 1;
    if (ya < 0) ya = 0;
    if (yb > SH - 1) yb = SH - 1;
    for (int y = ya; y <= yb; y++) {
        float fy = (float)y;
        float xa = x0 + (x2 - x0) * (fy - y0) / (y2 - y0), xb;
        if (fy < y1) xb = (y1 - y0) > 0.001f ? x0 + (x1 - x0) * (fy - y0) / (y1 - y0) : x1;
        else xb = (y2 - y1) > 0.001f ? x1 + (x2 - x1) * (fy - y1) / (y2 - y1) : x1;
        if (xa > xb) { float t = xa; xa = xb; xb = t; }
        int a = (int)ceilf(xa), b = (int)ceilf(xb) - 1;
        if (a < 0) a = 0;
        if (b > SW - 1) b = SW - 1;
        uint16_t *row = px + (size_t)y * SW;
        for (int x = a; x <= b; x++) row[x] = col;
    }
}
static void seg(uint16_t *px, float x0, float y0, float x1, float y1, uint16_t col, int t) {   // blended line
    int n = (int)fmaxf(fabsf(x1 - x0), fabsf(y1 - y0)) + 1;
    if (n > 2000) return;
    for (int k = 0; k <= n; k++) {
        int x = (int)(x0 + (x1 - x0) * k / n), y = (int)(y0 + (y1 - y0) * k / n);
        if ((unsigned)x < SW && (unsigned)y < SH) { uint16_t *p = px + (size_t)y * SW + x; *p = mix(*p, col, t); }
    }
}
static uint16_t hsl(float h, float s, float l) {
    float c = (1 - fabsf(2 * l - 1)) * s, hp = fmodf(h, 360.f) / 60.f, x = c * (1 - fabsf(fmodf(hp, 2.f) - 1)), m = l - c / 2, r, g, b;
    if (hp < 1) { r = c; g = x; b = 0; } else if (hp < 2) { r = x; g = c; b = 0; } else if (hp < 3) { r = 0; g = c; b = x; }
    else if (hp < 4) { r = 0; g = x; b = c; } else if (hp < 5) { r = x; g = 0; b = c; } else { r = c; g = 0; b = x; }
    return rgb((int)((r + m) * 255), (int)((g + m) * 255), (int)((b + m) * 255));
}
typedef struct { float x, y, d, h; uint8_t ok; } vtx_t;
static int s_vcap;                                              // vertices s_v and s_q hold
typedef struct { float d; uint16_t i, j; } hq_t;
static vtx_t *s_v; static hq_t *s_q;
#define STEP_MAX_V ((1024 / 2 + 2) * (1024 / 2 + 2))
static int qcmp(const void *a, const void *b) { float x = ((const hq_t *)a)->d, y = ((const hq_t *)b)->d; return x < y ? 1 : x > y ? -1 : 0; }
static void render(uint16_t *px, const cam_t *c, int step) {
    static const struct { float t; uint8_t r, g, b; } SKY[] = {{0, 4, 8, 24}, {.35f, 10, 22, 64}, {.48f, 36, 23, 90}, {.62f, 3, 6, 13}, {1, 3, 6, 13}};
    for (int y = 0; y < SH; y++) {                           // sky: the web view's gradient, violet at the horizon
        float t = y / (float)SH; int k = 0; while (k < 3 && t > SKY[k + 1].t) k++;
        float f = (t - SKY[k].t) / (SKY[k + 1].t - SKY[k].t);
        uint16_t col = rgb((int)(SKY[k].r + (SKY[k + 1].r - SKY[k].r) * f), (int)(SKY[k].g + (SKY[k + 1].g - SKY[k].g) * f), (int)(SKY[k].b + (SKY[k + 1].b - SKY[k].b) * f));
        uint16_t *row = px + (size_t)y * SW;
        for (int x = 0; x < SW; x++) row[x] = col;
    }
    uint32_t s = 7;                                          // fixed stars
    for (int k = 0; k < 120; k++) {
        s = s * 1103515245u + 12345u; int x = (s >> 8) % SW; s = s * 1103515245u + 12345u; int y = (s >> 8) % 260;
        px[(size_t)y * SW + x] = mix(px[(size_t)y * SW + x], 0xFFFF, 120 + (int)(s % 120));
    }
    int cols = (GW - 1) / step + 1, rows = (GH - 1) / step + 1;
    if (cols * rows > STEP_MAX_V || cols * rows > s_vcap) return;   // never past the buffers build() made
    for (int r = 0; r < rows; r++) for (int q = 0; q < cols; q++) {
        int i = q * step, j = r * step; float h = hg(i, j);
        float x = i / (float)(GW - 1) * KX - KX / 2, y = (1 - j / (float)(GH - 1)) * KY - KY / 2;
        vtx_t *v = &s_v[r * cols + q]; v->h = h; v->ok = proj(c, x, y, h, &v->x, &v->y, &v->d);
    }
    int nq = 0;
    for (int r = 0; r < rows - 1; r++) for (int q = 0; q < cols - 1; q++) {
        vtx_t *a = &s_v[r * cols + q], *b = a + 1, *d = a + cols, *e = d + 1;
        if (!(a->ok && b->ok && d->ok && e->ok)) continue;
        float mnx = fminf(fminf(a->x, b->x), fminf(d->x, e->x)), mxx = fmaxf(fmaxf(a->x, b->x), fmaxf(d->x, e->x));
        float mny = fminf(fminf(a->y, b->y), fminf(d->y, e->y)), mxy = fmaxf(fmaxf(a->y, b->y), fmaxf(d->y, e->y));
        if (mxx < 0 || mnx >= SW || mxy < 0 || mny >= SH) continue;
        s_q[nq++] = {(a->d + e->d) * .5f, (uint16_t)q, (uint16_t)r};
    }
    qsort(s_q, nq, sizeof(hq_t), qcmp);                    // far first (painter's order)
    for (int k = 0; k < nq; k++) {
        if ((k & 2047) == 2047) vTaskDelay(1);               // let the idle task run during a long frame
        int q = s_q[k].i, r = s_q[k].j;
        vtx_t *a = &s_v[r * cols + q], *b = a + 1, *d = a + cols, *e = d + 1;
        float h = (a->h + b->h + d->h + e->h) * .25f, t = fminf(1.f, fmaxf(0.f, (h - H_LO) / H_SPAN));
        float sl = (b->h - a->h) + (a->h - d->h), sh = fmaxf(-1.f, fminf(1.f, sl / SLK));
        float fog = fminf(1.f, fmaxf(0.f, (s_q[k].d - 150.f * SC) / (200.f * SC)));
        float L = (12 + t * 26 + sh * 14) * (1 - fog * .55f) / 100.f;   // same shading as the web view
        L = fmaxf(L, .04f);
        uint16_t fill = hsl(225 - t * 35, .70f, L);
        tri(px, a->x, a->y, b->x, b->y, e->x, e->y, fill);
        tri(px, a->x, a->y, e->x, e->y, d->x, d->y, fill);
        int al = (int)((.22f + t * .45f) * (1 - fog * .7f) * 180);
        uint16_t wire = hsl(190 - t * 60, 1.f, .55f + t * .15f);
        if (step > 2) continue;                              // while moving: no wire, for speed
        seg(px, a->x, a->y, b->x, b->y, wire, al);
        if ((q & 1) == 0) seg(px, a->x, a->y, d->x, d->y, wire, al / 2);
    }
}

// ---------------- state ----------------
#define N_NODE 64
#define N_LINK 120
#define N_PK 10
#define PK_PTS 9
typedef struct { float lat, lon, g; uint8_t pub[6]; uint8_t kind; char name[HX_NAME_MAX]; } nd_t;   // kind: 0 you, 1 repeater/room, 2 other
static nd_t s_nd[N_NODE]; static int s_nn;                 // live (LVGL side)
static uint8_t s_lk[N_LINK][2]; static int s_ln;
static int s_off_area, s_no_pos;
// built by the render task, copied to the live lists when its frame is shown (no sharing while one is drawn)
static struct { nd_t nd[N_NODE]; uint8_t lk[N_LINK][2]; int nn, ln, off, nopos; bool fresh; } s_st;
static lv_obj_t *s_ov, *s_img, *s_status, *s_hbtn, *s_lbtn;
static lv_obj_t *s_pil[N_NODE], *s_dot[N_NODE], *s_lab[N_NODE], *s_lline[N_LINK], *s_pkd[N_PK];
static lv_point_precise_t s_pilp[N_NODE][2], s_lp[N_LINK][3];
static float s_heat[N_LINK];
static uint16_t *s_fb[2]; static lv_image_dsc_t s_dsc;
static int s_front = -1;                                     // frame on screen (-1 none)
static cam_t s_cam = CAM0, s_view = CAM0, s_shown, s_next;   // target (input moves it) / eased toward it and drawn /               // wanted / on screen / of the frame waiting to show                          // wanted camera / camera of the frame on screen
static volatile int s_ready = -1;                            // frame index finished by the task, waiting to show
static volatile bool s_dirty, s_fast; static bool s_touching, s_gliding;
static TaskHandle_t s_task; static bool s_inline;            // inline: the simulator (no background tasks)
static lv_timer_t *s_tm; static bool s_links = true;
static uint32_t s_cver; static volatile bool s_rebuild = true;   // rebuild the node list (on open, and when contacts change)
static struct { int n; float lat[PK_PTS], lon[PK_PTS]; int64_t t0; bool on; } s_pk[N_PK];
static uint32_t s_pk_last;                                   // newest packet time already traced

static void pk_world(int k, float u, float *x, float *y, float *z) {   // u: 0..n-1 along the hop chain
    int a = (int)u; if (a >= s_pk[k].n - 1) a = s_pk[k].n - 2; float f = u - a;
    float lat = s_pk[k].lat[a] + (s_pk[k].lat[a + 1] - s_pk[k].lat[a]) * f, lon = s_pk[k].lon[a] + (s_pk[k].lon[a + 1] - s_pk[k].lon[a]) * f;
    to_km(lat, lon, x, y); *z = h_at(lat, lon) + 60.f + 400.f * sinf(f * (float)M_PI) / s_shown.exag * 2.f;
}

// rebuild the node and link lists (render task or inline: no LVGL calls)
static hx_contact_t *s_ct;
static void nodes_build(void) {
    if (!s_ct) s_ct = (hx_contact_t *)heap_caps_calloc(HX_CONTACTS_MAX, sizeof(hx_contact_t), MALLOC_CAP_SPIRAM);
    if (!s_ct) return;
    int n = hx_get_contacts(s_ct, HX_CONTACTS_MAX), k = 0, off = 0, nopos = 0;
    hx_status_t st; hx_get_status(&st);
    double mla, mlo;                                          // GPS, else your last fix (indoors)
    if (area_my_pos(&mla, &mlo, NULL) && in_area((float)mla, (float)mlo)) {
        nd_t *d = &s_st.nd[k++]; memset(d, 0, sizeof *d); d->lat = (float)mla; d->lon = (float)mlo; d->kind = 0;
        snprintf(d->name, sizeof d->name, "YOU");
    }
    for (int pass = 0; pass < 2; pass++)                     // repeaters and rooms first, then the rest
        for (int i = 0; i < n && k < N_NODE; i++) {
            const hx_contact_t *c = &s_ct[i];
            bool rpt = c->type == 2 || c->type == 3;
            if (rpt != (pass == 0)) continue;
            if (!c->lat && !c->lon) { if (pass == 0) nopos++; continue; }
            float la = c->lat / 1e6f, lo = c->lon / 1e6f;
            if (!in_area(la, lo)) { off++; continue; }
            nd_t *d = &s_st.nd[k++]; d->lat = la; d->lon = lo; d->kind = rpt ? 1 : 2; memcpy(d->pub, c->pub, 6);
            snprintf(d->name, sizeof d->name, "%s", c->name);
        }
    nd_t *S = s_st.nd;
    for (int i = 0; i < k; i++) S[i].g = h_at(S[i].lat, S[i].lon);
    int ln = 0;                                              // line of sight within 45 km, antennas 15 m (you 3 m) up
    for (int a = 0; a < k; a++) for (int b = a + 1; b < k && ln < N_LINK; b++) {
        if (S[a].kind == 2 || S[b].kind == 2) continue;
        float xa, ya, xb, yb; to_km(S[a].lat, S[a].lon, &xa, &ya); to_km(S[b].lat, S[b].lon, &xb, &yb);
        float d = hypotf(xa - xb, ya - yb); if (d > 45.f || d < 0.05f) continue;
        float ha = S[a].g + (S[a].kind ? 15 : 3), hb = S[b].g + (S[b].kind ? 15 : 3);
        int m = (int)(d * 4); bool clear = true;
        for (int q = 1; q < m && clear; q++) {
            float t = q / (float)m, h = ha + (hb - ha) * t, bulge = (d * t) * (d * (1 - t)) / (2 * 8495.f) * 1000.f;   // 4/3 Earth (radio horizon), metres
            if (h_at(S[a].lat + (S[b].lat - S[a].lat) * t, S[a].lon + (S[b].lon - S[a].lon) * t) + bulge > h) clear = false;
        }
        if (clear) { s_st.lk[ln][0] = (uint8_t)a; s_st.lk[ln][1] = (uint8_t)b; ln++; }
    }
    s_st.nn = k; s_st.ln = ln; s_st.off = off; s_st.nopos = nopos; s_st.fresh = true;
}

static void render_into(int fb) {
    cam_t c = s_view; bool fast = s_fast;
    s_dirty = false;
    uint32_t cv = hx_contacts_version();
    if (s_rebuild || cv != s_cver) { s_rebuild = false; s_cver = cv; nodes_build(); }
    render(s_fb[fb], &c, fast ? 5 : 2);
    s_next = c;                                              // read by the LVGL side only after s_ready is set
    s_ready = fb;
}
static void task_fn(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (s_dirty && s_ready < 0) render_into(s_front == 0 ? 1 : 0);
    }
}
static void want(bool fast) {
    s_fast = fast; s_dirty = true;
    if (s_inline) { if (s_ready < 0) render_into(s_front == 0 ? 1 : 0); }
    else if (s_task) xTaskNotifyGive(s_task);
}

// ---------------- overlay (LVGL lock held) ----------------
static void vis(lv_obj_t *o, bool on) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }
static void overlay(void) {
    float sx[N_NODE], sy[N_NODE], tx[N_NODE], ty[N_NODE], dp[N_NODE]; bool ok[N_NODE];
    for (int i = 0; i < s_nn; i++) {
        float x, y; to_km(s_nd[i].lat, s_nd[i].lon, &x, &y);
        ok[i] = proj(&s_shown, x, y, s_nd[i].g, &sx[i], &sy[i], &dp[i]) && sx[i] > -40 && sx[i] < SW + 40 && sy[i] > -40 && sy[i] < SH + 40;
        if (!ok[i]) continue;
        float k = 315.f * SC / dp[i], hp = (s_nd[i].kind == 1 ? 46 : s_nd[i].kind == 0 ? 54 : 22) * k;
        tx[i] = sx[i]; ty[i] = sy[i] - hp;
    }
    for (int l = 0; l < N_LINK; l++) {
        bool on = l < s_ln && ok[s_lk[l][0]] && ok[s_lk[l][1]] && (s_links || s_heat[l] > .05f);
        vis(s_lline[l], on); if (!on) continue;
        int a = s_lk[l][0], b = s_lk[l][1];
        float d = hypotf(tx[a] - tx[b], ty[a] - ty[b]);
        s_lp[l][0] = {(lv_value_precise_t)tx[a], (lv_value_precise_t)ty[a]};
        s_lp[l][1] = {(lv_value_precise_t)((tx[a] + tx[b]) / 2), (lv_value_precise_t)(fminf(ty[a], ty[b]) - 8 - d * .12f)};
        s_lp[l][2] = {(lv_value_precise_t)tx[b], (lv_value_precise_t)ty[b]};
        lv_line_set_points(s_lline[l], s_lp[l], 3);
        lv_obj_set_style_line_opa(s_lline[l], (lv_opa_t)(70 + (int)(s_heat[l] * 185)), 0);
        lv_obj_set_style_line_width(s_lline[l], 1 + (int)(s_heat[l] * 3), 0);
    }
    struct { float x, y; } placed[N_NODE]; int np = 0;
    for (int i = 0; i < N_NODE; i++) {
        bool on = i < s_nn && ok[i];
        vis(s_pil[i], on); vis(s_dot[i], on);
        if (!on) { vis(s_lab[i], false); continue; }
        s_pilp[i][0] = {(lv_value_precise_t)sx[i], (lv_value_precise_t)sy[i]}; s_pilp[i][1] = {(lv_value_precise_t)tx[i], (lv_value_precise_t)ty[i]};
        lv_line_set_points(s_pil[i], s_pilp[i], 2);
        lv_color_t col = s_nd[i].kind == 0 ? lv_color_white() : s_nd[i].kind == 1 ? C_ACC : lv_color_hex(0xB98CFF);
        lv_obj_set_style_line_color(s_pil[i], col, 0);
        int r = s_nd[i].kind == 2 ? 3 : 5;
        lv_obj_set_size(s_dot[i], 2 * r, 2 * r); lv_obj_set_pos(s_dot[i], (int)tx[i] - r, (int)ty[i] - r);
        lv_obj_set_style_shadow_color(s_dot[i], col, 0);
        bool lab = s_nd[i].kind != 2;                         // label repeaters and you, skip crowded ones
        for (int p = 0; p < np && lab; p++) if (fabsf(placed[p].x - tx[i]) < 96 && fabsf(placed[p].y - ty[i]) < 20) lab = false;
        vis(s_lab[i], lab);
        if (lab) {
            placed[np++] = {tx[i], ty[i]};
            if (strcmp(lv_label_get_text(s_lab[i]), s_nd[i].name)) lv_label_set_text(s_lab[i], s_nd[i].name);
            lv_obj_set_pos(s_lab[i], (int)tx[i] + 8, (int)ty[i] - 10);
        }
    }
    char b[140];
    snprintf(b, sizeof b, "%d on the map · %d line-of-sight paths%s%s", s_nn, s_ln,
             s_off_area ? (s_area[0] ? " · some outside this map" : " · some outside Chico-Galt") : "", s_no_pos ? " · repeaters without a position aren't shown" : "");
    if (strcmp(lv_label_get_text(s_status), b)) lv_label_set_text(s_status, b);
}
static int nd_by_hash(const uint8_t *h, int hs) {             // a unique located node whose key starts with h
    int hit = -1;
    for (int i = 0; i < s_nn; i++) if (s_nd[i].kind == 1 && !memcmp(s_nd[i].pub, h, hs)) { if (hit >= 0) return -1; hit = i; }
    return hit;
}
static bool trace(const uint8_t *path, int path_len, int hs, bool replay) {   // start one packet along its path to you
    if (!hs || hs > 3 || path_len < hs) return false;
    int slot = -1; for (int k = 0; k < N_PK; k++) if (!s_pk[k].on) { slot = k; break; }
    if (slot < 0) return false;
    int m = 0;
    for (int o = 0; o + hs <= path_len && m < PK_PTS - 1; o += hs) {
        int ix = nd_by_hash(path + o, hs);
        if (ix >= 0 && !(m && s_pk[slot].lat[m - 1] == s_nd[ix].lat && s_pk[slot].lon[m - 1] == s_nd[ix].lon)) { s_pk[slot].lat[m] = s_nd[ix].lat; s_pk[slot].lon[m] = s_nd[ix].lon; m++; }
    }
    if (s_nn && s_nd[0].kind == 0 && m) { s_pk[slot].lat[m] = s_nd[0].lat; s_pk[slot].lon[m] = s_nd[0].lon; m++; }
    if (m < 2) return false;
    s_pk[slot].n = m; s_pk[slot].t0 = esp_timer_get_time(); s_pk[slot].on = true;
    lv_color_t c = replay ? lv_color_hex(0xFFC46B) : C_ACC;                  // replayed packets glow amber
    lv_obj_set_style_shadow_color(s_pkd[slot], c, 0);
    lv_obj_set_style_bg_color(s_pkd[slot], replay ? lv_color_hex(0xFFF4DC) : lv_color_hex(0xE8FFFF), 0);
    return true;
}
static void packets_poll(void) {                               // trace new received flood packets along their path
    static hx_pkt_t pk[12];
    int n = hx_get_packets(pk, 12); uint32_t newest = s_pk_last;
    for (int i = n - 1; i >= 0; i--) {
        const hx_pkt_t *p = &pk[i];
        if (p->t_ms <= s_pk_last) continue;
        if (p->t_ms > newest) newest = p->t_ms;
        if (!p->tx) trace(p->path, p->path_len, p->hash_size, false);
    }
    s_pk_last = newest;
}
static void t_tick(void); static bool t_replay;
static void heat_link(float la0, float lo0, float la1, float lo1) {
    for (int l = 0; l < s_ln; l++) {
        const nd_t *a = &s_nd[s_lk[l][0]], *b = &s_nd[s_lk[l][1]];
        if ((a->lat == la0 && a->lon == lo0 && b->lat == la1 && b->lon == lo1) || (a->lat == la1 && a->lon == lo1 && b->lat == la0 && b->lon == lo0)) s_heat[l] = 1.f;
    }
}
static void tick_cb(lv_timer_t *) {
    if (s_ready >= 0) {                                       // a finished frame: show it, then place the overlay for its camera
        s_front = s_ready; s_dsc.data = (const uint8_t *)s_fb[s_front]; s_shown = s_next;
        if (s_st.fresh) {
            memcpy(s_nd, s_st.nd, sizeof s_nd); memcpy(s_lk, s_st.lk, sizeof s_lk);
            s_nn = s_st.nn; s_ln = s_st.ln; s_off_area = s_st.off; s_no_pos = s_st.nopos; s_st.fresh = false;
            memset(s_heat, 0, sizeof s_heat);
        }
        lv_image_set_src(s_img, &s_dsc); lv_obj_invalidate(s_img);
        s_ready = -1;
        overlay();
        if (s_dirty) want(s_fast);
    }
    {                                                         // glide the drawn camera toward the target
        float dy = s_cam.yaw - s_view.yaw, dp = s_cam.pitch - s_view.pitch, dd = s_cam.dist - s_view.dist;
        float dx = s_cam.cx - s_view.cx, dz = s_cam.cy - s_view.cy;
        bool far = fabsf(dy) > .002f || fabsf(dp) > .002f || fabsf(dd) > .3f || fabsf(dx) > .05f || fabsf(dz) > .05f;
        s_view.exag = s_cam.exag;
        if (far) {
            const float k = .35f;
            s_view.yaw += dy * k; s_view.pitch += dp * k; s_view.dist += dd * k; s_view.cx += dx * k; s_view.cy += dz * k;
            s_gliding = true; want(true);
        } else if (s_gliding) { s_view = s_cam; s_gliding = false; if (!s_touching) want(false); }   // settled: full detail
    }
    static int n; bool moved = false;
    t_tick();
    if (++n % 10 == 0) { if (!t_replay) packets_poll(); if (hx_contacts_version() != s_cver) want(false); }
    int64_t now = esp_timer_get_time();
    for (int k = 0; k < N_PK; k++) {
        if (!s_pk[k].on) { vis(s_pkd[k], false); continue; }
        float u = (float)((now - s_pk[k].t0) / 1000) / 450.f;          // 0.45 s a hop
        if (u >= s_pk[k].n - 1) { s_pk[k].on = false; vis(s_pkd[k], false); continue; }
        int a = (int)u; heat_link(s_pk[k].lat[a], s_pk[k].lon[a], s_pk[k].lat[a + 1], s_pk[k].lon[a + 1]);
        float x, y, z, px, py, d; pk_world(k, u, &x, &y, &z);
        bool on = s_front >= 0 && proj(&s_shown, x, y, z, &px, &py, &d);
        vis(s_pkd[k], on); if (on) lv_obj_set_pos(s_pkd[k], (int)px - 5, (int)py - 5);
        moved = true;
    }
    static int64_t last_cool;
    if (now - last_cool > 200000) {                           // paths fade back after a packet passes
        last_cool = now; bool any = false;
        for (int l = 0; l < s_ln; l++) if (s_heat[l] > 0.f) { s_heat[l] *= .7f; if (s_heat[l] < .04f) s_heat[l] = 0; any = true; }
        if (any || moved) overlay();
    }
}

// ---------------- input ----------------
// One finger slides the map; two fingers pinch to zoom and twist to turn. Input moves the target camera; the
// drawn one glides after it (tick_cb), so frames step smoothly instead of jumping.
static float s_pinch0, s_ang0; static bool s_pinching;
static void clamp_cam(void) {
    s_cam.pitch = fminf(fmaxf(s_cam.pitch, .2f), 1.35f);
    s_cam.dist = fminf(fmaxf(s_cam.dist, 60.f * SC), 420.f * SC);
    s_cam.cx = fminf(fmaxf(s_cam.cx, -KX / 2), KX / 2); s_cam.cy = fminf(fmaxf(s_cam.cy, -KY / 2), KY / 2);
}
static void drag_cb(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) { s_touching = true; return; }
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) { s_touching = false; s_pinching = false; if (!s_gliding) want(false); return; }
    int x0, y0, x1, y1;
    if (hw_touch_two(&x0, &y0, &x1, &y1)) {
        float d = hypotf((float)(x1 - x0), (float)(y1 - y0)), ang = atan2f((float)(y1 - y0), (float)(x1 - x0));
        if (s_pinching && d > 20 && s_pinch0 > 20) {
            s_cam.dist *= s_pinch0 / d;
            float da = ang - s_ang0; if (da > (float)M_PI) da -= 2 * (float)M_PI; if (da < -(float)M_PI) da += 2 * (float)M_PI;
            s_cam.yaw += da;
            clamp_cam();
        }
        s_pinch0 = d; s_ang0 = ang; s_pinching = true; return;
    }
    if (s_pinching) return;                                  // the finger left after a pinch: ignore until lift
    lv_point_t v; lv_indev_get_vect(lv_indev_active(), &v);
    if (!v.x && !v.y) return;
    // slide: the ground under the finger follows it (scale at the look-at point)
    float f = 900.f / s_cam.dist, sp = fmaxf(sinf(s_cam.pitch), .3f);
    float X = -v.x / f, Y = v.y / (f * sp);
    float c = cosf(s_cam.yaw), sn = sinf(s_cam.yaw);
    s_cam.cx += X * c + Y * sn; s_cam.cy += -X * sn + Y * c;
    clamp_cam();
}
static void turn_cb(lv_event_t *e) {
    intptr_t k = (intptr_t)lv_event_get_user_data(e);
    if (k == 1) s_cam.yaw += .35f; else if (k == 2) s_cam.yaw -= .35f;
    else if (k == 3) s_cam.pitch += .15f; else s_cam.pitch -= .15f;
    clamp_cam();
}
static void close_cb(lv_event_t *) { vis(s_ov, false); if (s_tm) lv_timer_pause(s_tm); }
static void reset_cb(lv_event_t *) { float ex = s_cam.exag; s_cam = CAM0; s_cam.exag = ex; }
static void zoom_cb(lv_event_t *e) {
    s_cam.dist *= (intptr_t)lv_event_get_user_data(e) > 0 ? 0.75f : 1.33f;
    clamp_cam();
}
static void exag_cb(lv_event_t *) {
    s_cam.exag = s_cam.exag == 8 ? 14 : s_cam.exag == 14 ? 1 : s_cam.exag == 1 ? 4 : 8; s_view.exag = s_cam.exag;
    char b[24]; snprintf(b, sizeof b, "Height %dx", (int)s_cam.exag); lv_label_set_text(lv_obj_get_child(s_hbtn, 0), b);
    want(false);
}
static void links_cb(lv_event_t *) {
    s_links = !s_links;
    lv_obj_set_style_border_color(s_lbtn, s_links ? C_ACC : C_LINE, 0);
    overlay();
}

// ---------------- Mesh Time Machine: replay recorded packets on the terrain ----------------
// The bar under the view scrubs the last 24 hours or 7 days (tm.c keeps them). In replay the cursor runs at 60x,
// 300x or 1800x and each recorded flood packet is traced along its path in amber; LIVE goes back to new packets.
#define TB 144                                                 // activity bars in the strip
#define STRIP_W 560
static lv_obj_t *t_bar, *t_time, *t_stat, *t_play, *t_speed, *t_range, *t_live, *t_strip, *t_cur, *t_l0, *s_help, *s_tmbtn;
static bool t_on, t_play_on = true, t_week, t_loading;
static int t_spd = 1; static const int SPD[] = {60, 300, 1800};
static double t_ct; static uint32_t t_prev, t_hend; static uint16_t t_hist[TB], t_hmax = 1; static int64_t t_us;
static uint32_t now_unix(void) { hx_status_t st; hx_get_status(&st); return st.clock_set ? st.clock : 0; }
static uint32_t t_span(void) { return t_week ? 7u * 86400u : 86400u; }
static void blabel(lv_obj_t *b, const char *t) { lv_obj_t *l = lv_obj_get_child(b, 0); if (l && strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }
static void t_hist_load(void) {
    uint32_t now = now_unix(); if (!now) return;
    t_hend = now; tm_hist(now, TB, t_span() / TB, t_hist);
    t_hmax = 1; for (int i = 0; i < TB; i++) if (t_hist[i] > t_hmax) t_hmax = t_hist[i];
    lv_obj_invalidate(t_strip);
}
static void strip_draw(lv_event_t *e) {
    lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
    lv_area_t a; lv_obj_get_coords(o, &a);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_draw_rect_dsc_t on, base; lv_draw_rect_dsc_init(&on); lv_draw_rect_dsc_init(&base);
    on.bg_color = C_ACC; on.bg_opa = LV_OPA_70; on.radius = 1;
    base.bg_color = C_LINE; base.bg_opa = LV_OPA_COVER;
    int w = lv_area_get_width(&a), h = lv_area_get_height(&a) - 4;
    lv_area_t bl = {a.x1, a.y2 - 1, a.x2, a.y2}; lv_draw_rect(layer, &base, &bl);
    for (int i = 0; i < TB; i++) {
        if (!t_hist[i]) continue;
        int x0 = a.x1 + i * w / TB, x1 = a.x1 + (i + 1) * w / TB - 2, bh = 2 + (h - 2) * t_hist[i] / t_hmax;
        if (x1 < x0) x1 = x0;
        lv_area_t b = {x0, a.y2 - bh, x1, a.y2}; lv_draw_rect(layer, &on, &b);
    }
    if (t_hend) {                                               // a faint line at each local midnight
        uint32_t t0 = t_hend - t_span();
        time_t tt = t0; struct tm lt; localtime_r(&tt, &lt); lt.tm_hour = lt.tm_min = lt.tm_sec = 0; lt.tm_isdst = -1; lt.tm_mday++;
        for (int i = 0; i < 8; i++, lt.tm_mday++, lt.tm_isdst = -1) {
            time_t m = mktime(&lt); if (m <= (time_t)t0 || m >= (time_t)t_hend) continue;
            int x = a.x1 + (int)((double)(m - t0) / t_span() * w);
            lv_area_t d = {x, a.y1, x, a.y2}; lv_draw_rect_dsc_t dl; lv_draw_rect_dsc_init(&dl); dl.bg_color = lv_color_hex(0x8FB4FF); dl.bg_opa = LV_OPA_50;
            lv_draw_rect(layer, &dl, &d);
        }
    }
}
static void t_go_live(void) {
    t_replay = false;
    static hx_pkt_t p1; if (hx_get_packets(&p1, 1) == 1) s_pk_last = p1.t_ms;   // don't trace what arrived meanwhile
}
static void t_seek(double t) {                                 // jump the cursor (replay from there)
    uint32_t now = now_unix(); if (!now) return;
    double lo = (double)(now - t_span());
    if (t < lo) t = lo;
    if (t >= now) { t_go_live(); return; }
    t_ct = t; t_prev = (uint32_t)t; t_replay = true;
}
static void t_fill(void) {
    if (!t_bar) return;
    uint32_t now = now_unix();
    tm_status_t st; tm_get_status(&st);
    char b[160], tb[40];
    uint32_t show = t_replay ? (uint32_t)t_ct : now;
    if (show) { time_t tt = show; struct tm lt; localtime_r(&tt, &lt); strftime(tb, sizeof tb, t_replay ? "%a %d %b  %H:%M:%S" : "LIVE  %H:%M:%S", &lt); }
    else snprintf(tb, sizeof tb, "LIVE");
    if (strcmp(lv_label_get_text(t_time), tb)) lv_label_set_text(t_time, tb);
    lv_obj_set_style_text_color(t_time, t_replay ? lv_color_hex(0xFFC46B) : C_ACC, 0);
    if (!now) snprintf(b, sizeof b, "Waiting for the clock (GPS or Wi-Fi): packets are recorded once it is set.");
    else if (!st.total) snprintf(b, sizeof b, "Nothing recorded yet. Every packet heard from now on is kept for 7 days.");
    else if (t_loading) snprintf(b, sizeof b, "Reading that day from the SD card...");
    else snprintf(b, sizeof b, "%s · %lu packets kept%s", t_replay ? "Replay: amber = recorded packets" : "Live: new packets in blue",
                  (unsigned long)st.total, st.sd ? " · on SD for 7 days" : " · no SD card: memory only, cleared on restart");
    if (strcmp(lv_label_get_text(t_stat), b)) lv_label_set_text(t_stat, b);
    blabel(t_play, t_replay && t_play_on ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    snprintf(b, sizeof b, "%dx", SPD[t_spd]); blabel(t_speed, b);
    blabel(t_range, t_week ? "7 d" : "24 h");
    lv_label_set_text(t_l0, t_week ? "7 days ago" : "24 h ago");
    lv_obj_set_style_border_color(t_live, t_replay ? C_LINE : C_ACC, 0);
    double span = t_span(), x = t_hend ? ((t_replay ? t_ct : (double)now) - (double)(t_hend - t_span())) / span : 1.0;
    x = x < 0 ? 0 : x > 1 ? 1 : x;
    lv_obj_set_x(t_cur, lv_obj_get_x(t_strip) + (int)(x * (STRIP_W - 3)));
    lv_obj_set_style_bg_color(t_cur, t_replay ? lv_color_hex(0xFFC46B) : C_ACC, 0);
}
static void t_tick(void) {                                     // 40 ms, from tick_cb
    if (!t_on) return;
    int64_t us = esp_timer_get_time(); double dt = (us - t_us) / 1e6; t_us = us; if (dt > .2) dt = .2; if (dt < 0) dt = 0;
    static int n; n++;
    if (t_replay) {
        uint32_t now = now_unix();
        if (t_play_on && !t_loading) t_ct += dt * SPD[t_spd];
        if (!now || t_ct >= now) t_go_live();
        else if ((uint32_t)t_ct > t_prev) {
            static tm_rec_t r[12]; bool ld = false;
            int k = tm_get(t_prev, (uint32_t)t_ct, r, 12, &ld);
            t_loading = ld;
            if (!ld) {
                for (int i = 0; i < k; i++) if (!r[i].tx) trace(r[i].path, r[i].path_len, r[i].hash_size, true);
                t_prev = k == 12 ? r[11].t : (uint32_t)t_ct;              // a busy second: the rest next tick
            }
        }
    }
    if (n % 6 == 0) t_fill();
    if (n % 250 == 0) t_hist_load();                           // every 10 s
}
static void t_play_cb(lv_event_t *) {
    if (!t_replay) { t_play_on = true; t_seek((double)now_unix() - 3600); }  // from live: start an hour back
    else t_play_on = !t_play_on;
    t_fill();
}
static void t_jump_cb(lv_event_t *e) {
    double step = (intptr_t)lv_event_get_user_data(e) * (t_week ? 6 * 3600.0 : 3600.0);
    t_seek((t_replay ? t_ct : (double)now_unix()) + step); t_fill();
}
static void t_speed_cb(lv_event_t *) { t_spd = (t_spd + 1) % 3; t_fill(); }
static void t_range_cb(lv_event_t *) { t_week = !t_week; t_hist_load(); if (t_replay) t_seek(t_ct); t_fill(); }
static void t_live_cb(lv_event_t *) { t_go_live(); t_fill(); }
static void t_strip_cb(lv_event_t *) {
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a; lv_obj_get_coords(t_strip, &a);
    double f = (double)(p.x - a.x1) / lv_area_get_width(&a); if (f < 0) f = 0; if (f > 1) f = 1;
    if (!t_hend) return;
    t_seek((double)(t_hend - t_span()) + f * t_span()); t_fill();
}
static void t_toggle_cb(lv_event_t *) {
    t_on = !t_on; vis(t_bar, t_on); vis(s_help, !t_on);
    lv_obj_set_style_border_color(s_tmbtn, t_on ? C_ACC : C_LINE, 0);
    if (t_on) {
        t_us = esp_timer_get_time(); t_hist_load();
        tm_status_t st; tm_get_status(&st);
        uint32_t now = now_unix();
        if (now && st.total) { t_play_on = true; t_seek(fmax((double)now - 3600, (double)(st.oldest ? st.oldest : now) - 60)); }
        else t_go_live();
        t_fill();
    } else t_go_live();
}
static lv_obj_t *tbtn(lv_obj_t *p, int x, int w, const char *t, lv_event_cb_t cb, intptr_t ud) {
    lv_obj_t *b = button(p, x, 40, w, 46, t, cb, (void *)ud, false);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x14204A), 0); lv_obj_set_style_border_color(b, C_LINE, 0);
    return b;
}
static void t_build(void) {
    t_bar = lv_obj_create(s_ov);
    lv_obj_set_pos(t_bar, 16, 496); lv_obj_set_size(t_bar, SW - 32, 96);
    lv_obj_set_style_bg_color(t_bar, lv_color_hex(0x0A1230), 0); lv_obj_set_style_bg_opa(t_bar, LV_OPA_90, 0);
    lv_obj_set_style_border_color(t_bar, C_LINE, 0); lv_obj_set_style_border_width(t_bar, 1, 0); lv_obj_set_style_radius(t_bar, 12, 0);
    lv_obj_set_style_pad_all(t_bar, 0, 0); lv_obj_remove_flag(t_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_shadow_color(t_bar, C_ACC, 0); lv_obj_set_style_shadow_width(t_bar, 18, 0); lv_obj_set_style_shadow_opa(t_bar, LV_OPA_20, 0);
    lv_obj_t *k = text(t_bar, &hx_f14, lv_color_hex(0x8FB4FF), 14, 10, "TIME MACHINE"); lv_obj_set_style_text_letter_space(k, 2, 0);
    t_time = text(t_bar, &hx_ox18, C_ACC, 176, 7, "LIVE");
    t_stat = text(t_bar, &hx_f14, lv_color_hex(0xA9BDE6), 400, 10, ""); lv_obj_set_width(t_stat, 570); lv_label_set_long_mode(t_stat, LV_LABEL_LONG_MODE_DOTS);
    tbtn(t_bar, 12, 56, LV_SYMBOL_PREV, t_jump_cb, -1);
    t_play = tbtn(t_bar, 74, 64, LV_SYMBOL_PLAY, t_play_cb, 0);
    t_speed = tbtn(t_bar, 144, 72, "300x", t_speed_cb, 0);
    tbtn(t_bar, 222, 56, LV_SYMBOL_NEXT, t_jump_cb, 1);
    t_strip = lv_obj_create(t_bar);
    lv_obj_set_pos(t_strip, 292, 46); lv_obj_set_size(t_strip, STRIP_W, 34);
    lv_obj_set_style_bg_opa(t_strip, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(t_strip, 0, 0); lv_obj_set_style_pad_all(t_strip, 0, 0);
    lv_obj_remove_flag(t_strip, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_ext_click_area(t_strip, 10);
    lv_obj_add_event_cb(t_strip, strip_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(t_strip, t_strip_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(t_strip, t_strip_cb, LV_EVENT_PRESSING, NULL);
    t_l0 = text(t_bar, &hx_f14, lv_color_hex(0x7D8DB0), 292, 28, "");
    text(t_bar, &hx_f14, lv_color_hex(0x7D8DB0), 292 + STRIP_W - 26, 28, "now");
    t_cur = lv_obj_create(t_bar);
    lv_obj_set_size(t_cur, 3, 40); lv_obj_set_y(t_cur, 42); lv_obj_set_style_radius(t_cur, 1, 0); lv_obj_set_style_border_width(t_cur, 0, 0);
    lv_obj_set_style_shadow_width(t_cur, 10, 0); lv_obj_set_style_shadow_color(t_cur, lv_color_hex(0xFFC46B), 0);
    lv_obj_remove_flag(t_cur, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    t_range = tbtn(t_bar, 864, 56, "24 h", t_range_cb, 0);
    t_live = tbtn(t_bar, 926, 54, "LIVE", t_live_cb, 0);
    vis(t_bar, false);
}

// ---------------- build / open ----------------
static lv_obj_t *hbtn(lv_obj_t *p, int x, int y, int w, const char *t, lv_event_cb_t cb, intptr_t ud) {
    lv_obj_t *b = button(p, x, y, w, 48, t, cb, (void *)ud, false);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x0E1838), 0); lv_obj_set_style_bg_opa(b, LV_OPA_80, 0);
    lv_obj_set_style_border_color(b, C_LINE, 0);
    return b;
}
static bool build(void) {
    if (!dem_init()) { ESP_LOGE(TAG, "terrain data missing or damaged"); return false; }
    CAM0.dist = 270.f; CAM0.exag = 8.f;                     // the built-in map's view
    if (s_area[0]) {                                        // a card map: start framed on it, height to suit its relief
        // Start the height at the step that makes hills look as steep as SMF's do at 8x (2431 m over 182 km).
        float want_x = 8.f * (2431.f / 182.4f) * fmaxf(KX, KY) / fmaxf(RELIEF, 50.f);
        static const float STEPS[] = {1.f, 4.f, 8.f, 14.f};
        CAM0.dist = 270.f * SC; CAM0.exag = 1.f;
        for (float st : STEPS) if (fabsf(logf(st / want_x)) < fabsf(logf(CAM0.exag / want_x))) CAM0.exag = st;
    }
    s_cam = s_view = CAM0;
    size_t fb = (size_t)SW * SH * 2;
    s_fb[0] = (uint16_t *)heap_caps_malloc(fb, MALLOC_CAP_SPIRAM); s_fb[1] = (uint16_t *)heap_caps_malloc(fb, MALLOC_CAP_SPIRAM);
    s_vcap = ((GW - 1) / 2 + 1) * ((GH - 1) / 2 + 1);       // step 2 (the finest render() uses) needs the most
    s_v = (vtx_t *)heap_caps_malloc(sizeof(vtx_t) * s_vcap, MALLOC_CAP_SPIRAM);
    s_q = (hq_t *)heap_caps_malloc(sizeof(hq_t) * s_vcap, MALLOC_CAP_SPIRAM);
    if (!s_fb[0] || !s_fb[1] || !s_v || !s_q) {
        heap_caps_free(s_fb[0]); heap_caps_free(s_fb[1]); heap_caps_free(s_v); heap_caps_free(s_q);
        s_fb[0] = s_fb[1] = NULL; s_v = NULL; s_q = NULL; s_vcap = 0;
        if (s_dem_sd) {                                      // the card map didn't fit: try again with the built-in one
            dem_builtin_again();
            snprintf(s_dem_note, sizeof s_dem_note, "Not enough memory for terrain.hxd. Showing the built-in map. Restart the console to try again.");
            snprintf(s_dem_why, sizeof s_dem_why, "terrain.hxd on the SD card wasn't used: not enough memory. Restart the console to try again.");
            return build();
        }
        return false;
    }
    memset(&s_dsc, 0, sizeof s_dsc);
    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC; s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.w = SW; s_dsc.header.h = SH; s_dsc.header.stride = SW * 2; s_dsc.data_size = (uint32_t)fb;
    memset(s_fb[0], 0, fb); s_dsc.data = (const uint8_t *)s_fb[0];

    s_ov = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(s_ov, 0, 0); lv_obj_set_size(s_ov, SW, SH);
    lv_obj_set_style_bg_color(s_ov, lv_color_hex(0x03060D), 0); lv_obj_set_style_bg_opa(s_ov, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_ov, 0, 0); lv_obj_set_style_pad_all(s_ov, 0, 0); lv_obj_set_style_radius(s_ov, 0, 0);
    lv_obj_remove_flag(s_ov, LV_OBJ_FLAG_SCROLLABLE);
    s_img = lv_image_create(s_ov); lv_obj_set_pos(s_img, 0, 0); lv_image_set_src(s_img, &s_dsc);
    lv_obj_add_flag(s_img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_img, drag_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_img, drag_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_img, drag_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_img, drag_cb, LV_EVENT_PRESS_LOST, NULL);
    for (int l = 0; l < N_LINK; l++) {
        s_lline[l] = lv_line_create(s_ov); lv_obj_set_style_line_color(s_lline[l], C_ACC, 0); lv_obj_set_style_line_rounded(s_lline[l], true, 0);
        lv_obj_remove_flag(s_lline[l], LV_OBJ_FLAG_CLICKABLE); vis(s_lline[l], false);
    }
    for (int i = 0; i < N_NODE; i++) {
        s_pil[i] = lv_line_create(s_ov); lv_obj_set_style_line_width(s_pil[i], 3, 0); lv_obj_set_style_line_opa(s_pil[i], LV_OPA_70, 0);
        lv_obj_remove_flag(s_pil[i], LV_OBJ_FLAG_CLICKABLE); vis(s_pil[i], false);
        s_dot[i] = lv_obj_create(s_ov); lv_obj_set_style_radius(s_dot[i], LV_RADIUS_CIRCLE, 0); lv_obj_set_style_bg_color(s_dot[i], lv_color_white(), 0);
        lv_obj_set_style_border_width(s_dot[i], 0, 0); lv_obj_set_style_shadow_width(s_dot[i], 12, 0); lv_obj_set_style_shadow_spread(s_dot[i], 2, 0);
        lv_obj_remove_flag(s_dot[i], (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE)); vis(s_dot[i], false);
        s_lab[i] = text(s_ov, &hx_f14, lv_color_hex(0xEAF6FF), 0, 0, "");
        lv_obj_set_style_bg_color(s_lab[i], lv_color_hex(0x03060D), 0); lv_obj_set_style_bg_opa(s_lab[i], LV_OPA_50, 0); lv_obj_set_style_pad_hor(s_lab[i], 3, 0);
        vis(s_lab[i], false);
    }
    for (int k = 0; k < N_PK; k++) {
        s_pkd[k] = lv_obj_create(s_ov); lv_obj_set_size(s_pkd[k], 10, 10); lv_obj_set_style_radius(s_pkd[k], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(s_pkd[k], lv_color_hex(0xE8FFFF), 0); lv_obj_set_style_border_width(s_pkd[k], 0, 0);
        lv_obj_set_style_shadow_color(s_pkd[k], C_ACC, 0); lv_obj_set_style_shadow_width(s_pkd[k], 16, 0); lv_obj_set_style_shadow_spread(s_pkd[k], 3, 0);
        lv_obj_remove_flag(s_pkd[k], (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE)); vis(s_pkd[k], false);
    }
    char ttl[80] = "HOPTICS · HOLO TERRAIN · CHICO TO GALT";
    if (s_area[0]) {
        int k = snprintf(ttl, sizeof ttl, "HOPTICS · HOLO TERRAIN · ");
        for (const char *p = s_area; *p && k < (int)sizeof ttl - 1; p++) ttl[k++] = (char)toupper((unsigned char)*p);
        ttl[k] = 0;
    }
    lv_obj_t *t = text(s_ov, &hx_f14, lv_color_hex(0x8FB4FF), 20, 14, ttl);
    lv_obj_set_style_text_letter_space(t, 2, 0);
    s_status = text(s_ov, &hx_f14, lv_color_hex(0xA9BDE6), 20, 36, "");
    s_help = s_dem_why[0] ? text(s_ov, &hx_f14, lv_color_hex(0xFFC46B), 20, 574, s_dem_why)
                          : text(s_ov, &hx_f14, lv_color_hex(0x7D8DB0), 20, 574, "Real elevation, true distances (Height 1x = true scale). Paths: line of sight within 45 km. Drag to move, pinch to zoom, twist to turn.");
    int x = SW - 144;
    hbtn(s_ov, x, 12, 128, LV_SYMBOL_CLOSE "  Close", close_cb, 0);
    hbtn(s_ov, x, 70, 60, LV_SYMBOL_PLUS, zoom_cb, 1);
    hbtn(s_ov, x + 68, 70, 60, LV_SYMBOL_MINUS, zoom_cb, -1);
    char hb[24]; snprintf(hb, sizeof hb, "Height %dx", (int)CAM0.exag);
    s_hbtn = hbtn(s_ov, x, 128, 128, hb, exag_cb, 0);
    s_lbtn = hbtn(s_ov, x, 186, 128, "Paths", links_cb, 0); lv_obj_set_style_border_color(s_lbtn, C_ACC, 0);
    hbtn(s_ov, x, 244, 60, LV_SYMBOL_LEFT, turn_cb, 1);           // turn
    hbtn(s_ov, x + 68, 244, 60, LV_SYMBOL_RIGHT, turn_cb, 2);
    hbtn(s_ov, x, 302, 60, LV_SYMBOL_UP, turn_cb, 3);             // tilt: look down more / toward the horizon
    hbtn(s_ov, x + 68, 302, 60, LV_SYMBOL_DOWN, turn_cb, 4);
    hbtn(s_ov, x, 360, 128, LV_SYMBOL_REFRESH "  Reset view", reset_cb, 0);
    s_tmbtn = hbtn(s_ov, x, 418, 128, "Time Machine", t_toggle_cb, 0);
    t_build();
    vis(s_ov, false);
    s_tm = lv_timer_create(tick_cb, 40, NULL); lv_timer_pause(s_tm);
    if (xTaskCreatePinnedToCore(task_fn, "holo", 6144, NULL, 2, &s_task, 1) != pdPASS) s_task = NULL;
    s_inline = !s_task;                                     // the simulator has no background tasks: render inline
    return true;
}
extern "C" void holo_open(void) {
    if (!s_ov && !build()) { toast("Not enough memory for the 3D view right now"); return; }
    if (s_dem_note[0]) { toast(s_dem_note); s_dem_note[0] = 0; }   // a card map was refused: say why, once
    else {                                                  // a new or removed card map: it loads at the next restart
        struct stat st; bool now = hw_sd_ok() && stat(DEM_SD, &st) == 0;
        bool had = s_dem_st.st_mtime || s_dem_st.st_size;
        if (now != had || (now && (st.st_mtime != s_dem_st.st_mtime || st.st_size != s_dem_st.st_size))) {
            static bool told; if (!told) { told = true; toast("The terrain file on the SD card changed. Restart the console to load it."); }
        }
    }
    vis(s_ov, true); lv_obj_move_foreground(s_ov);
    lv_timer_resume(s_tm);
    static hx_pkt_t p1; if (hx_get_packets(&p1, 1) == 1) s_pk_last = p1.t_ms;   // trace only packets from now on
    s_rebuild = true; want(false);
}
