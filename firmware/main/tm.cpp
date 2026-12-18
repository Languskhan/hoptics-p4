// Mesh Time Machine store (see tm.h).
//
// Memory: a time-ordered ring of up to RING_N records in PSRAM (newest kept), a pending queue of packed records
// waiting for the SD card, and 10-minute packet counts for 8 days. One older day can be read back from SD into
// a day cache (PSRAM, made on first use) for scrubbing past what memory holds.
// Tasks: tm_add runs on the mesh task and only copies under a lock it never waits long for. Everything that
// touches the SD card runs on the low-priority "tm" task: reading history once the clock is set, appending the
// queue once a minute, dropping day files older than 7 days, and reading an older day on request.
// SD files are named only from numbers we compute (tm_day_file), never from outside data.
#include <string.h>
#include <stdio.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "hw.h"
#include "tm.h"

#define TAG "TM"
#define DIR0 "/sd/hoptics"
#define DIR1 "/sd/hoptics/tm"
#define RING_N 49152                 // ~24 h on a busy mesh (40 B each, ~1.9 MB)
#define DAY_N 65536                  // one older day read back (~2.6 MB, made on first use)
#define PEND_N 4096                  // packed records waiting for SD (~1 h at a busy rate)
#define EARLY_N 1024                 // heard before history was read in
#define HB 1152                      // 10-minute bins: 8 days
#define FILE_MAX (8u << 20)          // a day file stops growing at 8 MB (200k packets)
#define FREE_MIN (16ull << 20)       // leave 16 MB free on the card

static SemaphoreHandle_t s_mx;
static TaskHandle_t s_task;
static tm_rec_t *s_ring; static uint32_t s_ring_n, s_head, s_count;
static uint8_t *s_pend; static uint32_t s_pend_n;
static tm_rec_t *s_early; static uint32_t s_early_n;
static uint32_t s_hid[HB]; static uint16_t s_hcnt[HB];
static uint32_t s_last_t;
static bool s_loaded, s_sd;
static tm_rec_t *s_day; static uint32_t s_day_cnt; static long s_day_no = -1, s_want_day = -1;
static uint32_t s_oldest_sd;          // oldest packet seen in the day files

static inline const tm_rec_t *ring_at(uint32_t i) { return &s_ring[(s_head + s_ring_n - s_count + i) % s_ring_n]; }
static void ring_push(const tm_rec_t *r) {
    s_ring[s_head] = *r; s_head = (s_head + 1) % s_ring_n; if (s_count < s_ring_n) s_count++;
}
static void hist_add(uint32_t t) {
    uint32_t b = t / 600, k = b % HB;
    if (s_hid[k] != b) { s_hid[k] = b; s_hcnt[k] = 0; }        // a bin 8 days older (or from a wrong clock) is reused
    if (s_hcnt[k] < 65535) s_hcnt[k]++;
}
static void *ps_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

extern "C" void tm_add(const hx_pkt_t *p, uint32_t unix_time) {
    if (!s_mx || unix_time < 1600000000u) return;
    tm_rec_t r = {};
    r.rssi = tm_clamp8(p->rssi); r.snr4 = tm_clamp8(p->snr * 4.f); r.ptype = p->ptype; r.route = p->route & 3;
    r.hops = p->hops > 64 ? 64 : p->hops; r.hash_size = p->hash_size <= 3 ? p->hash_size : 0; r.tx = p->tx;
    r.len = p->len > 256 ? 256 : p->len;
    r.path_len = p->path_len > TM_PATH ? TM_PATH : p->path_len; memcpy(r.path, p->path, r.path_len);
    if (xSemaphoreTake(s_mx, pdMS_TO_TICKS(5)) != pdTRUE) return;     // never hold up the radio
    // keep the ring in time order through small steps back; a big jump back means the clock was wrong before
    r.t = unix_time < s_last_t && s_last_t - unix_time < 300 ? s_last_t : unix_time;
    s_last_t = r.t;
    if (s_loaded) ring_push(&r);
    else if (s_early_n < EARLY_N) s_early[s_early_n++] = r;
    hist_add(r.t);
    if (s_pend_n < PEND_N) { tm_pack(&r, s_pend + s_pend_n * TM_REC); s_pend_n++; }   // emptied every minute; full = SD copy skips some
    xSemaphoreGive(s_mx);
}

static uint32_t lower(const tm_rec_t *(*at)(uint32_t), uint32_t n, uint32_t t0) {   // first index with t > t0
    uint32_t lo = 0, hi = n;
    while (lo < hi) { uint32_t m = (lo + hi) / 2; if (at(m)->t <= t0) lo = m + 1; else hi = m; }
    return lo;
}
static const tm_rec_t *day_at(uint32_t i) { return &s_day[i]; }

extern "C" int tm_get(uint32_t t0, uint32_t t1, tm_rec_t *out, int max, bool *loading) {
    if (loading) *loading = false;
    if (!s_mx || t1 <= t0 || max <= 0) return 0;
    int n = 0;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_count && t1 >= ring_at(0)->t) {                                     // memory covers (part of) it
        for (uint32_t i = lower(ring_at, s_count, t0); i < s_count && n < max && ring_at(i)->t <= t1; i++) out[n++] = *ring_at(i);
    } else if (s_loaded) {
        long d = (long)((t0 + 1) / 86400u);
        if (d == s_day_no && s_day) {
            for (uint32_t i = lower(day_at, s_day_cnt, t0); i < s_day_cnt && n < max && s_day[i].t <= t1; i++) out[n++] = s_day[i];
        } else if (s_oldest_sd && t1 >= s_oldest_sd) {
            s_want_day = d; if (loading) *loading = true;
        }
    }
    xSemaphoreGive(s_mx);
    if (loading && *loading && s_task) xTaskNotifyGive(s_task);
    return n;
}
extern "C" void tm_hist(uint32_t t_end, int nbins, uint32_t bin_s, uint16_t *out) {
    memset(out, 0, sizeof(uint16_t) * (nbins > 0 ? nbins : 0));
    if (!s_mx || nbins <= 0 || bin_s < 600 || bin_s % 600) return;
    uint32_t per = bin_s / 600, last = t_end / 600;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < nbins; i++) {
        uint32_t sum = 0;
        for (uint32_t k = 0; k < per; k++) {
            long b = (long)last - (long)((nbins - 1 - i) * per + (per - 1 - k));
            if (b < 0) continue;
            uint32_t s = (uint32_t)b % HB; if (s_hid[s] == (uint32_t)b) sum += s_hcnt[s];
        }
        out[i] = sum > 65535 ? 65535 : (uint16_t)sum;
    }
    xSemaphoreGive(s_mx);
}
extern "C" void tm_get_status(tm_status_t *o) {
    memset(o, 0, sizeof *o);
    if (!s_mx) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    o->sd = s_sd; o->loaded = s_loaded;
    o->ram_oldest = s_count ? ring_at(0)->t : 0;
    o->newest = s_count ? ring_at(s_count - 1)->t : 0;
    o->oldest = s_oldest_sd && (!o->ram_oldest || s_oldest_sd < o->ram_oldest) ? s_oldest_sd : o->ram_oldest;
    uint32_t now_b = s_last_t / 600;
    for (int k = 0; k < HB; k++) if (s_hid[k] && s_hid[k] + TM_DAYS * 144 > now_b) o->total += s_hcnt[k];
    xSemaphoreGive(s_mx);
}

// ---------------- SD side (tm task only) ----------------
EXT_RAM_BSS_ATTR static uint8_t s_io[TM_REC * 128];

static bool sd_ready(void) {
    if (!hw_sd_ok() && !hw_sd_mount()) return false;
    mkdir(DIR0, 0755); mkdir(DIR1, 0755);
    struct stat st; return stat(DIR1, &st) == 0 && S_ISDIR(st.st_mode);
}
static void day_path(long day, char *out, size_t n) {
    char f[16]; tm_day_file((uint32_t)day * 86400u, f, sizeof f); snprintf(out, n, DIR1 "/%s", f);
}
// read one day file; cb gets each good record. Stops at max bytes read.
template <typename F> static void read_day(long day, F cb) {
    char path[48]; day_path(day, path, sizeof path);
    FILE *f = fopen(path, "rb"); if (!f) return;
    size_t got, total = 0;
    while (total < FILE_MAX && (got = fread(s_io, 1, sizeof s_io, f)) > 0) {
        total += got;
        for (size_t o = 0; o + TM_REC <= got; o += TM_REC) {
            tm_rec_t r; if (tm_unpack(s_io + o, &r) && r.t / 86400u == (uint32_t)day) cb(r);
        }
        if (got % TM_REC) break;                                              // torn end
        vTaskDelay(1);
    }
    fclose(f);
}
static void load_history(uint32_t now) {
    long today = (long)(now / 86400u);
    // counts for 8 days and the oldest packet, then the last ~24 h into the ring (oldest first), then the early ones
    tm_rec_t *buf = s_ring;                                                   // not live yet: fill it directly
    uint32_t oldest = 0, cnt = 0, head = 0;
    for (long d = today - TM_DAYS; d <= today; d++) {
        read_day(d, [&](const tm_rec_t &r) {
            if (!oldest || r.t < oldest) oldest = r.t;
            xSemaphoreTake(s_mx, portMAX_DELAY); hist_add(r.t); xSemaphoreGive(s_mx);
            if (d >= today - 1 && r.t + 86400u > now) { buf[head] = r; head = (head + 1) % s_ring_n; if (cnt < s_ring_n) cnt++; }
        });
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_head = head; s_count = cnt;
    if (s_count && ring_at(s_count - 1)->t > s_last_t) s_last_t = ring_at(s_count - 1)->t;
    for (uint32_t i = 0; i < s_early_n; i++) { tm_rec_t r = s_early[i]; if (r.t < s_last_t) r.t = s_last_t; s_last_t = r.t; ring_push(&r); }
    s_early_n = 0; s_oldest_sd = oldest; s_loaded = true;
    xSemaphoreGive(s_mx);
    ESP_LOGI(TAG, "history: %u in memory, oldest %u", (unsigned)cnt, (unsigned)oldest);
}
static void flush_pending(void) {
    EXT_RAM_BSS_ATTR static uint8_t out[PEND_N * TM_REC];
    xSemaphoreTake(s_mx, portMAX_DELAY);
    uint32_t n = s_pend_n; memcpy(out, s_pend, n * TM_REC); s_pend_n = 0;
    xSemaphoreGive(s_mx);
    if (!n) return;
    uint64_t tot = 0, fr = 0;
    bool ok = sd_ready() && esp_vfs_fat_info("/sd", &tot, &fr) == ESP_OK && fr >= FREE_MIN;
    uint32_t i = 0;
    while (ok && i < n) {                                                     // one run per UTC day
        uint32_t t0 = (uint32_t)out[i * TM_REC + 1] | out[i * TM_REC + 2] << 8 | out[i * TM_REC + 3] << 16 | (uint32_t)out[i * TM_REC + 4] << 24;
        long day = (long)(t0 / 86400u); uint32_t j = i + 1;
        while (j < n) {
            const uint8_t *b = out + j * TM_REC;
            uint32_t t = (uint32_t)b[1] | b[2] << 8 | b[3] << 16 | (uint32_t)b[4] << 24;
            if ((long)(t / 86400u) != day) break;
            j++;
        }
        char path[48]; day_path(day, path, sizeof path);
        struct stat st; size_t size = stat(path, &st) == 0 ? (size_t)st.st_size : 0, have = size - size % TM_REC;
        if (have < FILE_MAX) {                                                // after a torn write, overwrite its tail
            FILE *f = fopen(path, have == size ? "ab" : "r+b");
            if (f) {
                size_t w = (j - i) * TM_REC; if (have + w > FILE_MAX) w = (FILE_MAX - have) / TM_REC * TM_REC;
                if (have != size && fseek(f, (long)have, SEEK_SET) != 0) ok = false;
                else if (fwrite(out + i * TM_REC, 1, w, f) != w) ok = false;
                if (fclose(f) != 0) ok = false;
            } else ok = false;
            if (ok && !s_oldest_sd) { xSemaphoreTake(s_mx, portMAX_DELAY); s_oldest_sd = t0; xSemaphoreGive(s_mx); }
        }
        i = j;
    }
    s_sd = ok;
    if (!ok) ESP_LOGW(TAG, "SD not written (no card, full or error); %u packets kept in memory only", (unsigned)n);
}
static void prune(uint32_t now) {
    long keep = (long)(now / 86400u) - TM_DAYS;
    DIR *d = opendir(DIR1); if (!d) return;
    struct dirent *e; char path[48]; long del[16]; int nd = 0;
    while ((e = readdir(d)) && nd < 16) { long day = tm_day_of_file(e->d_name); if (day >= 0 && day < keep) del[nd++] = day; }
    closedir(d);
    for (int i = 0; i < nd; i++) { day_path(del[i], path, sizeof path); remove(path); }
    if (nd) { xSemaphoreTake(s_mx, portMAX_DELAY); if (s_oldest_sd && (long)(s_oldest_sd / 86400u) < keep) s_oldest_sd = (uint32_t)keep * 86400u; xSemaphoreGive(s_mx); }
}
static void load_day(long day) {
    if (!s_day && !(s_day = (tm_rec_t *)ps_alloc(sizeof(tm_rec_t) * DAY_N))) return;
    uint32_t n = 0;
    xSemaphoreTake(s_mx, portMAX_DELAY); s_day_no = -1; s_day_cnt = 0; xSemaphoreGive(s_mx);   // not valid while filling
    uint32_t last = 0;
    read_day(day, [&](const tm_rec_t &r) { if (n < DAY_N) { s_day[n] = r; if (s_day[n].t < last) s_day[n].t = last; last = s_day[n].t; n++; } });
    xSemaphoreTake(s_mx, portMAX_DELAY); s_day_cnt = n; s_day_no = day; xSemaphoreGive(s_mx);
}
static void task_fn(void *) {
    uint32_t last_flush = 0, last_prune = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
        hx_status_t st; hx_get_status(&st);
        if (!st.clock_set || st.clock < 1600000000u) continue;
        uint32_t now = st.clock;
        if (!s_loaded) { if (sd_ready()) s_sd = true; load_history(now); prune(now); last_prune = now; }
        long want; xSemaphoreTake(s_mx, portMAX_DELAY); want = s_want_day; s_want_day = -1; xSemaphoreGive(s_mx);
        if (want >= 0 && want != s_day_no) load_day(want);
        if (now - last_flush >= 60 || now < last_flush) { flush_pending(); last_flush = now; }
        if (now - last_prune >= 3600 || now < last_prune) { prune(now); last_prune = now; }
    }
}

extern "C" void tm_start(void) {
    if (s_mx) return;
    s_ring_n = RING_N;
    s_ring = (tm_rec_t *)ps_alloc(sizeof(tm_rec_t) * s_ring_n);
    if (!s_ring) { s_ring_n = RING_N / 4; s_ring = (tm_rec_t *)ps_alloc(sizeof(tm_rec_t) * s_ring_n); }
    s_pend = (uint8_t *)ps_alloc(PEND_N * TM_REC); s_early = (tm_rec_t *)ps_alloc(sizeof(tm_rec_t) * EARLY_N);
    if (!s_ring || !s_pend || !s_early) { ESP_LOGE(TAG, "no PSRAM: Time Machine off"); heap_caps_free(s_ring); heap_caps_free(s_pend); heap_caps_free(s_early); return; }
    s_mx = xSemaphoreCreateMutex();
    if (!s_mx) return;
    if (xTaskCreatePinnedToCore(task_fn, "tm", 4096, NULL, 1, &s_task, 0) != pdPASS) ESP_LOGE(TAG, "task not started");
}
