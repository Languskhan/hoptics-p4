// Field test session (see fieldtest.h). The session runs on the mesh task (ft_mesh_poll, every loop of it); it
// sends through the same queue and rate limits as the manual Trace / "who hears me" tools, and adds its own
// interval floor and airtime cap on top. CSV writing happens on a small low-priority task of its own, in
// batches, so SD card latency never holds up the radio.
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "esp_vfs_fat.h"
#include "esp_random.h"
#include <errno.h>
#include "node.h"
#include "hw.h"
#include "fieldtest.h"
#include "fieldtest_calc.h"

static const char *TAG = "FT";
#define FT_FILE_MAX (2u * 1024 * 1024)          // one session's CSV never grows past this
#define FT_FREE_MIN (1024ull * 1024)            // don't start a CSV with less than 1 MB free on the card
#define FT_BATCH 32                             // rows formatted per write (every new sample is written at once)
#define FT_PAYLOAD_TRACE 9                      // MeshCore PAYLOAD_TYPE_TRACE

static SemaphoreHandle_t lk(void) { static SemaphoreHandle_t m = xSemaphoreCreateMutex(); return m; }
static uint32_t ms_now(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

// ---- shared with the UI / logger (under lk) ----
static ft_status_t s_fs;
static ft_sample_t *s_ring; static int s_head, s_count;    // PSRAM ring of the newest FT_MAX_SAMPLES
static uint32_t s_gen;                                      // session number: the logger never mixes two sessions
enum { CMD_NONE = 0, CMD_START, CMD_PAUSE, CMD_RESUME, CMD_STOP };
static uint8_t s_cmd; static ft_cfg_t s_cmd_cfg;
static volatile bool s_cmd_pending;
static volatile float s_alt = NAN;
static TaskHandle_t s_log_task;

// ---- mesh task only ----
enum { PH_IDLE = 0, PH_TRACE, PH_DISC_SEND, PH_DISC };
static uint8_t s_ph;
static uint32_t s_t0, s_next, s_post, s_dpost, s_tr_seq, s_last_pub;
static uint32_t s_my_tr_ms, s_my_dc_ms;                     // send time of the last trace / discover this session used
static bool s_want_disc;
static ft_sample_t s_cur;
static ft_air_t s_air, s_air_dc;                            // all our sends / the "who hears me" ones (kept across sessions)
static uint32_t s_resv;                                     // trace airtime reserved for a window (ft_trace_reserve)
static hx_contact_t *s_ct;                                  // contacts copy (PSRAM, for the target's route)
static hx_pkt_t *s_pk;                                      // recent packets (RSSI of the trace reply)

extern "C" void ft_set_alt(float m) { s_alt = (m > -500.0f && m < 20000.0f) ? m : NAN; }

static void log_kick(void) { if (s_log_task) xTaskNotifyGive(s_log_task); }

// ---------------- UI requests ----------------
static void post(uint8_t op, const ft_cfg_t *c) {
    xSemaphoreTake(lk(), portMAX_DELAY);
    s_cmd = op; if (c) s_cmd_cfg = *c;
    s_cmd_cfg.name[FT_NAME_MAX - 1] = 0;
    s_cmd_pending = true;
    xSemaphoreGive(lk());
}
extern "C" void ft_start(const ft_cfg_t *c) { if (c) post(CMD_START, c); }
extern "C" void ft_pause(bool p) { post(p ? CMD_PAUSE : CMD_RESUME, NULL); }
extern "C" void ft_stop(void) { post(CMD_STOP, NULL); }
extern "C" void ft_get_status(ft_status_t *o) { xSemaphoreTake(lk(), portMAX_DELAY); *o = s_fs; xSemaphoreGive(lk()); }
extern "C" bool ft_active(void) { uint8_t st = __atomic_load_n(&s_fs.state, __ATOMIC_RELAXED); return st == FT_RUN || st == FT_PAUSED; }
static int copy_locked(ft_sample_t *out, int max, uint32_t since) {
    if (!s_ring || max <= 0) return 0;
    uint32_t oldest = s_fs.n - (uint32_t)s_count + 1, from = since + 1 > oldest ? since + 1 : oldest;
    int k = 0;
    for (uint32_t i = from; i <= s_fs.n && k < max; i++) {
        int pos = (s_head - (int)(s_fs.n - i) - 1 + 2 * FT_MAX_SAMPLES) % FT_MAX_SAMPLES;
        out[k++] = s_ring[pos];
    }
    return k;
}
extern "C" int ft_get_samples(ft_sample_t *out, int max, uint32_t since) {
    xSemaphoreTake(lk(), portMAX_DELAY); int k = copy_locked(out, max, since); xSemaphoreGive(lk());
    return k;
}

// ---------------- CSV logger task ----------------
static void path_of(char *out, size_t n, const char *name) { snprintf(out, n, FT_DIR "/%s", name); }
static void sd_set(uint32_t gen, uint8_t sd, uint32_t written) {
    xSemaphoreTake(lk(), portMAX_DELAY);
    if (gen == s_gen) { s_fs.sd = sd; s_fs.written = written; if (sd != FT_SD_OK && sd != FT_SD_OFF) s_fs.file[0] = 0; s_fs.seq++; }
    xSemaphoreGive(lk());
}
static void log_task(void *) {
    EXT_RAM_BSS_ATTR static ft_sample_t batch[FT_BATCH];
    char *buf = (char *)heap_caps_malloc(FT_BATCH * 512, MALLOC_CAP_SPIRAM);
    uint32_t gen_open = 0, bytes = 0;
    char path[64] = "";
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
        if (!buf) {                                              // no PSRAM for the rows: say so instead of "preparing"
            xSemaphoreTake(lk(), portMAX_DELAY); uint32_t g = s_gen; bool off = s_fs.sd == FT_SD_OFF && s_fs.file[0]; xSemaphoreGive(lk());
            if (off) sd_set(g, FT_SD_ERR, 0);
            continue;
        }
        xSemaphoreTake(lk(), portMAX_DELAY);
        uint32_t gen = s_gen, n = s_fs.n, written = s_fs.written; uint8_t sd = s_fs.sd;
        char file[40]; memcpy(file, s_fs.file, sizeof file); file[sizeof file - 1] = 0;
        ft_cfg_t cfg = s_fs.cfg; bool have0 = s_fs.have_start; int32_t la0 = s_fs.lat0, lo0 = s_fs.lon0;
        xSemaphoreGive(lk());
        if (!file[0] || !ft_name_ok(file)) continue;
        if (gen != gen_open) {                                   // new session: make its file
            gen_open = gen; bytes = 0;
            if (!hw_sd_ok() && !hw_sd_mount()) { sd_set(gen, FT_SD_NOCARD, 0); continue; }
            uint64_t tot = 0, fr = 0;
            if (esp_vfs_fat_info("/sd", &tot, &fr) == ESP_OK && fr < FT_FREE_MIN) { sd_set(gen, FT_SD_FULL, 0); continue; }
            mkdir(FT_DIR, 0755);
            path_of(path, sizeof path, file);
            // never append to an old session: if the name is taken (same second, or a clock-less name seen before),
            // take a fresh clock-less name instead
            struct stat stt; bool renamed = false;
            for (int i = 0; i < 8 && stat(path, &stt) == 0; i++) {
                ft_file_name(file, sizeof file, 0, false, esp_random()); path_of(path, sizeof path, file); renamed = true;
            }
            if (stat(path, &stt) == 0) { sd_set(gen, FT_SD_ERR, 0); continue; }
            if (renamed) { xSemaphoreTake(lk(), portMAX_DELAY); if (gen == s_gen) strlcpy(s_fs.file, file, sizeof s_fs.file); xSemaphoreGive(lk()); }
            FILE *f = fopen(path, "w");
            bool ok = f && fputs(FT_CSV_HEADER, f) >= 0;
            if (f && fclose(f) != 0) ok = false;
            if (!ok) { sd_set(gen, FT_SD_ERR, 0); continue; }
            bytes = sizeof FT_CSV_HEADER - 1;
            sd_set(gen, FT_SD_OK, 0); sd = FT_SD_OK;
            ESP_LOGI(TAG, "logging to %s", path);
        }
        if (sd != FT_SD_OK) continue;
        while (written < n) {
            xSemaphoreTake(lk(), portMAX_DELAY);
            int k = gen == s_gen ? copy_locked(batch, FT_BATCH, written) : 0;
            xSemaphoreGive(lk());
            if (k <= 0) break;
            size_t o = 0; bool fit = true;
            for (int i = 0; i < k; i++) {
                int r = ft_csv_row(buf + o, FT_BATCH * 512 - o, &batch[i], cfg.pub, cfg.name, have0, la0, lo0);
                if (r < 0) { fit = false; break; }
                o += (size_t)r;
            }
            if (!fit) { sd_set(gen, FT_SD_ERR, written); break; }
            if (bytes + o > FT_FILE_MAX) { sd_set(gen, FT_SD_FULL, written); break; }
            // open, append, close for every batch: the file's size on the card only covers whole rows that were
            // closed, so a power cut or a pulled card loses at most the row being written
            errno = 0;
            FILE *f = fopen(path, "a");
            bool ok = f && fwrite(buf, 1, o, f) == o;
            if (f && fclose(f) != 0) ok = false;
            if (!ok) { sd_set(gen, errno == ENOSPC ? FT_SD_FULL : FT_SD_ERR, written); ESP_LOGW(TAG, "write to %s failed (%d)", path, errno); break; }
            bytes += (uint32_t)o;
            written = batch[k - 1].idx;
            sd_set(gen, FT_SD_OK, written);
        }
    }
}

// ---------------- session (mesh task) ----------------
static void publish(uint32_t now) {                          // lk held by caller
    if (s_fs.state == FT_RUN || s_fs.state == FT_PAUSED) {
        s_fs.el_s = (now - s_t0) / 1000;
        s_fs.next_s = (s_fs.state == FT_RUN && s_ph == PH_IDLE && (int32_t)(s_next - now) > 0) ? (s_next - now + 999) / 1000 : 0;
    }
    s_fs.air_ms = ft_air_used(&s_air, now);
    s_fs.seq++;
}
static void set_wait(uint8_t w) {
    if (s_fs.wait == w) return;
    xSemaphoreTake(lk(), portMAX_DELAY); s_fs.wait = w; s_fs.seq++; xSemaphoreGive(lk());
}
static void end_session(uint8_t why, uint32_t now) {
    xSemaphoreTake(lk(), portMAX_DELAY);
    if (s_fs.state == FT_RUN || s_fs.state == FT_PAUSED) {
        publish(now);
        s_fs.state = FT_DONE; s_fs.end = why; s_fs.wait = FT_W_NONE; s_fs.next_s = 0; s_fs.seq++;
    }
    xSemaphoreGive(lk());
    s_ph = PH_IDLE;
    log_kick();
    ESP_LOGI(TAG, "session ended (%u)", why);
}
static const hx_contact_t *find_target(const uint8_t pub[6], int *n_out) {
    int n = hx_get_contacts(s_ct, HX_CONTACTS_MAX);
    if (n_out) *n_out = n;
    for (int i = 0; i < n; i++) if (!memcmp(s_ct[i].pub, pub, 6)) return &s_ct[i];
    return NULL;
}
static void start_session(const ft_cfg_t &c, uint32_t now) {
    hx_status_t st; hx_get_status(&st);
    bool ok = ft_cfg_valid(&c) && st.radio_ok;
    if (ok && !s_ring) s_ring = (ft_sample_t *)heap_caps_calloc(FT_MAX_SAMPLES, sizeof(ft_sample_t), MALLOC_CAP_SPIRAM);
    if (ok && !s_ct) s_ct = (hx_contact_t *)heap_caps_malloc(sizeof(hx_contact_t) * HX_CONTACTS_MAX, MALLOC_CAP_SPIRAM);
    if (ok && !s_pk) s_pk = (hx_pkt_t *)heap_caps_malloc(sizeof(hx_pkt_t) * 16, MALLOC_CAP_SPIRAM);
    if (!s_ring || !s_ct || !s_pk) ok = false;
    if (ok && (c.tests & FT_T_TRACE)) {                        // the target must be a repeater we know
        const hx_contact_t *t = find_target(c.pub, NULL);
        if (!t || t->type != 2) ok = false;
    }
    if (!ok) { ESP_LOGW(TAG, "start refused"); return; }
    if (!s_log_task && xTaskCreatePinnedToCore(log_task, "ftlog", 5120, NULL, 2, &s_log_task, 0) != pdPASS) s_log_task = NULL;
    xSemaphoreTake(lk(), portMAX_DELAY);
    memset(&s_fs, 0, sizeof s_fs);
    s_fs.cfg = c; s_fs.state = FT_RUN; s_head = 0; s_count = 0; s_gen++; s_fs.gen = s_gen;
    ft_file_name(s_fs.file, sizeof s_fs.file, st.clock, st.clock_set, esp_random());   // clock unset: random tag
    s_fs.sd = s_log_task ? FT_SD_OFF : FT_SD_ERR;               // no logger task (no memory): not saving, and the UI says so
    if (!s_log_task) s_fs.file[0] = 0;
    s_fs.seq = s_gen * 1000u;
    xSemaphoreGive(lk());
    s_t0 = now; s_next = now; s_ph = PH_IDLE; s_last_pub = 0; s_my_tr_ms = s_my_dc_ms = 0;
    memset(&s_cur, 0, sizeof s_cur);
    log_kick();
    ESP_LOGI(TAG, "session started: tests %u, every %u s, up to %lu s", c.tests, c.interval_s, (unsigned long)c.max_s);
}
static void finalize(uint32_t now) {
    ft_sample_t &s = s_cur;
    s.ok = s.trace == FT_TR_OK || (s.heard_total != 0xFF && s.heard_total > 0);
    xSemaphoreTake(lk(), portMAX_DELAY);
    if (s_fs.state == FT_RUN || s_fs.state == FT_PAUSED) {
        s.idx = s_fs.n + 1;
        s_ring[s_head] = s; s_head = (s_head + 1) % FT_MAX_SAMPLES; if (s_count < FT_MAX_SAMPLES) s_count++;
        s_fs.n = s.idx; if (s.ok) s_fs.ok++;
        if (s.fix) {
            if (!s_fs.have_start) { s_fs.have_start = true; s_fs.lat0 = s.lat; s_fs.lon0 = s.lon; }
            s_fs.dist_mi = (float)ft_dist_mi(s_fs.lat0, s_fs.lon0, s.lat, s.lon);
            if (s.ok && s_fs.dist_mi > s_fs.max_mi_ok) s_fs.max_mi_ok = s_fs.dist_mi;
        }
        s_fs.last = s;
        publish(now);
    }
    xSemaphoreGive(lk());
    s_ph = PH_IDLE;
    log_kick();
}
// RSSI of our trace's reply: the TRACE we received closest to when the reply was matched (start + rtt), at most
// 1.5 s before it (radio time stamp vs. handling time). Unknown if none is that close.
static int16_t reply_rssi(uint32_t at) {
    int n = hx_get_packets(s_pk, 16), best = -1; uint32_t bd = 1501;
    for (int i = 0; i < n; i++) {
        const hx_pkt_t &p = s_pk[i];
        if (p.tx || p.ptype != FT_PAYLOAD_TRACE || !isfinite(p.rssi)) continue;
        int32_t d = (int32_t)(at - p.t_ms);
        if (d < -200 || d > 1500) continue;
        uint32_t ad = (uint32_t)(d < 0 ? -d : d);
        if (ad < bd) { bd = ad; best = i; }
    }
    return best >= 0 ? (int16_t)lroundf(s_pk[best].rssi) : INT16_MIN;
}
// Time for a ping: check everything, then post the trace (or go straight to the discover step).
static void ping(uint32_t now, const ft_cfg_t &c) {
    hx_status_t st; hx_get_status(&st);
    if (!st.radio_ok) { end_session(FT_END_RADIO, now); return; }
    if (c.gps_pause && !st.gps_fix) { set_wait(FT_W_GPS); return; }
    bool want_tr = c.tests & FT_T_TRACE, want_dc = c.tests & FT_T_HEARD;
    if (want_tr) {                                             // same rule as the mesh task's own trace limit
        hx_trace_t t; hx_get_trace(&t);
        bool busy = (t.state == HX_TR_WAIT && now - t.t_start_ms <= t.timeout_ms) || (t.t_start_ms && now - t.t_start_ms < HX_TRACE_GAP_MS);
        if (busy) { set_wait(t.t_start_ms == s_my_tr_ms ? FT_W_RATE : FT_W_MANUAL); return; }   // a hand trace: wait for it
    }
    if (want_dc) {
        hx_disc_res_t d; hx_get_discover(&d);
        if (d.t_sent_ms && now - d.t_sent_ms < HX_DISC_GAP_MS) {
            if (!want_tr) { set_wait(d.t_sent_ms == s_my_dc_ms ? FT_W_RATE : FT_W_MANUAL); return; }
            // once a minute at most: trace only this time, unless it is due within a few seconds (it goes out after
            // the trace comes back, so a 60 s session doesn't lose it to a few seconds of jitter)
            if (HX_DISC_GAP_MS - (now - d.t_sent_ms) > FT_DISC_SLACK_MS) want_dc = false;
        }
    }
    // route to the target: stored route (+ the target), there and back; unknown route = a direct neighbour
    int codes = 0, hs = 2, hops = 1; bool direct = true, noroute = false;
    if (want_tr) {
        const hx_contact_t *t = find_target(c.pub, NULL);
        if (t && t->path_len != 0xFF && (t->path_len & 63)) {
            hs = (t->path_len >> 6) + 1; hops = (t->path_len & 63) + 1; direct = false;
        }
        codes = 2 * hops - 1;
        if (hs > 2 || codes > HX_TRACE_MAX) { want_tr = false; noroute = true; }   // TRACE can't carry this route
    }
    uint32_t a_tr = want_tr ? ft_trace_air_ms(codes, hs, st.sf, st.bw, st.cr) : 0, a_dc = want_dc ? ft_disc_air_ms(st.sf, st.bw, st.cr) : 0;
    s_resv = ft_trace_reserve(a_tr, c.interval_s);
    bool dc_cut = want_dc && !ft_disc_fits(&s_air, &s_air_dc, now, a_tr, a_dc, s_resv);
    if (dc_cut) { want_dc = false; a_dc = 0; }                 // the trace comes first
    if ((want_tr && !ft_air_fits(&s_air, now, a_tr)) || (dc_cut && !want_tr && !noroute)) {   // over the 1 % cap: skip it
        xSemaphoreTake(lk(), portMAX_DELAY); s_fs.skipped_air++; s_fs.wait = FT_W_AIR; s_fs.seq++; xSemaphoreGive(lk());
        s_next = now + c.interval_s * 1000u;
        return;
    }
    set_wait(FT_W_NONE);
    // the sample: time and position at the moment we send
    memset(&s_cur, 0, sizeof s_cur);
    if (noroute) s_cur.trace = FT_TR_NOROUTE;
    s_cur.t = st.clock_set ? st.clock : 0; s_cur.el_s = (now - s_t0) / 1000;
    s_cur.fix = st.gps_fix ? 1 : 0; s_cur.sats = st.sats; s_cur.alt_m = INT16_MIN; s_cur.hdop10 = 255; s_cur.rssi = INT16_MIN;
    if (st.gps_fix) {
        s_cur.lat = (int32_t)lround(st.lat * 1e6); s_cur.lon = (int32_t)lround(st.lon * 1e6);
        float h = st.hdop * 10; s_cur.hdop10 = (uint8_t)(!(h >= 0) || st.hdop >= 99 ? 255 : h > 254 ? 254 : h);   // NaN / 99 (the GPS code's "none"): unknown
        float al = s_alt; if (!isnan(al)) s_cur.alt_m = (int16_t)lroundf(al);
    }
    s_cur.heard_total = 0xFF;
    s_want_disc = want_dc;
    s_next = now + c.interval_s * 1000u;
    if (want_tr) {
        hx_trace_t t; hx_get_trace(&t); s_tr_seq = t.seq;
        if (direct) hx_cmd_trace(c.pub, 1, 2);                 // first 2 bytes of its key = its path code
        else hx_cmd_trace_contact(c.pub);
        ft_air_add(&s_air, now, a_tr);
        s_cur.tests |= FT_T_TRACE; s_cur.hops = (uint8_t)hops; s_cur.trace = FT_TR_NOTSENT;
        s_post = now; s_ph = PH_TRACE;
    } else s_ph = want_dc ? PH_DISC_SEND : PH_IDLE;
    if (s_ph == PH_IDLE) finalize(now);                        // nothing could be sent (no route): still a sample
}
static void step(uint32_t now) {
    const ft_cfg_t c = s_fs.cfg;                               // only this task writes cfg
    if (s_ph == PH_IDLE) {
        if (now - s_t0 >= c.max_s * 1000u) { end_session(FT_END_TIME, now); return; }
        if (s_fs.n >= 0xFFFFFF00u) { end_session(FT_END_FULL, now); return; }
        if (s_fs.state == FT_RUN && (int32_t)(now - s_next) >= 0) ping(now, c);
        if (s_fs.state != FT_RUN || s_ph == PH_IDLE) return;
    }
    if (s_ph == PH_TRACE) {
        hx_trace_t t; hx_get_trace(&t);
        bool started = t.t_start_ms && (int32_t)(t.t_start_ms - s_post) >= 0;
        // One trace slot is shared with the manual Trace pop-up. A trace that started after we posted is ours only if
        // it goes to our target and back (odd length, target code in the middle): a hand trace to somewhere else
        // took the slot and ours was dropped, so this ping waits for it and goes again.
        bool mine = started && ft_trace_to(t.path, t.n, t.hs, HX_TRACE_MAX, c.pub);
        if (started && !mine) { s_ph = PH_IDLE; s_next = now; set_wait(FT_W_MANUAL); return; }
        if (!started) {
            if (t.seq != s_tr_seq && (t.state == HX_TR_NOROUTE || t.state == HX_TR_FAILED)) s_cur.trace = FT_TR_NOROUTE;
            else if (now - s_post < 3000) return;              // still in the queue
        } else if (t.state == HX_TR_WAIT) return;
        else if (t.state == HX_TR_DONE && t.snr_n >= 2) {
            s_cur.trace = FT_TR_OK; s_cur.up4 = t.snr4[0]; s_cur.down4 = t.snr4[t.snr_n - 1];
            s_cur.rtt_ms = (uint16_t)(t.rtt_ms > 65535 ? 65535 : t.rtt_ms);
            s_cur.rssi = reply_rssi(t.t_start_ms + t.rtt_ms);
        } else s_cur.trace = FT_TR_NOREPLY;
        if (mine) { s_my_tr_ms = t.t_start_ms; s_cur.hops = (uint8_t)(t.n / 2 + 1); }
        s_ph = s_want_disc ? PH_DISC_SEND : PH_IDLE;
        if (s_ph == PH_IDLE) { finalize(now); return; }
    }
    if (s_ph == PH_DISC_SEND) {
        if (s_fs.state != FT_RUN) { finalize(now); return; }   // paused while the trace was out: send nothing more
        hx_status_t st; hx_get_status(&st);
        uint32_t a = ft_disc_air_ms(st.sf, st.bw, st.cr);
        hx_disc_res_t d; hx_get_discover(&d);
        uint32_t since = now - d.t_sent_ms;
        if (d.t_sent_ms && since < HX_DISC_GAP_MS && HX_DISC_GAP_MS - since <= FT_DISC_SLACK_MS) return;   // due in a moment
        if (!ft_disc_fits(&s_air, &s_air_dc, now, 0, a, s_resv) || (d.t_sent_ms && since < HX_DISC_GAP_MS)) { finalize(now); return; }
        hx_cmd_discover(); ft_air_add(&s_air, now, a); ft_air_add(&s_air_dc, now, a);
        s_cur.tests |= FT_T_HEARD; s_dpost = now; s_ph = PH_DISC;
        return;
    }
    if (s_ph == PH_DISC && now - s_dpost >= FT_DISC_COLLECT_MS) {
        hx_disc_res_t d; hx_get_discover(&d);
        // ours, or a Nearby request made by hand in the same moment (if it took the slot first): either way the
        // answers are "who hears me here, now", so they count for this sample
        if (d.sent && d.t_sent_ms && (int32_t)(d.t_sent_ms - s_dpost) >= 0) {
            s_my_dc_ms = d.t_sent_ms;
            s_cur.heard_total = d.n; s_cur.heard_n = 0;
            for (int i = 0; i < d.n && i < HX_DISC_MAX && s_cur.heard_n < FT_HEARD_MAX; i++) {
                int k = s_cur.heard_n++;
                memcpy(s_cur.heard[k], d.r[i].pre, 2); s_cur.heard_up4[k] = d.r[i].their4; s_cur.heard_dn4[k] = d.r[i].our4;
            }
        } else s_cur.tests &= (uint8_t)~FT_T_HEARD;            // the request never went out (rate limit)
        finalize(now);
    }
}
extern "C" void ft_mesh_poll(void) {
    static uint32_t last;
    if (!s_cmd_pending && s_fs.state != FT_RUN && s_fs.state != FT_PAUSED) return;   // idle: costs one compare
    uint32_t now = ms_now();
    if (now - last < 100) return;
    last = now;
    if (s_cmd_pending) {
        xSemaphoreTake(lk(), portMAX_DELAY);
        uint8_t op = s_cmd; ft_cfg_t c = s_cmd_cfg; s_cmd = CMD_NONE; s_cmd_pending = false;
        xSemaphoreGive(lk());
        bool live = s_fs.state == FT_RUN || s_fs.state == FT_PAUSED;
        if (op == CMD_START && !live) start_session(c, now);
        else if (op == CMD_STOP && live) end_session(FT_END_USER, now);
        else if (op == CMD_PAUSE && s_fs.state == FT_RUN) { xSemaphoreTake(lk(), portMAX_DELAY); s_fs.state = FT_PAUSED; s_fs.wait = FT_W_NONE; publish(now); xSemaphoreGive(lk()); }
        else if (op == CMD_RESUME && s_fs.state == FT_PAUSED) {
            if ((int32_t)(s_next - now) < 0) s_next = now;
            xSemaphoreTake(lk(), portMAX_DELAY); s_fs.state = FT_RUN; publish(now); xSemaphoreGive(lk());
        }
    }
    if (s_fs.state != FT_RUN && s_fs.state != FT_PAUSED) return;
    step(now);
    if (now - s_last_pub >= 1000) { s_last_pub = now; xSemaphoreTake(lk(), portMAX_DELAY); publish(now); xSemaphoreGive(lk()); }
}

// ---------------- saved sessions (web dashboard) ----------------
static int cmp_name_desc(const void *a, const void *b) { return -strcmp(((const ft_file_t *)a)->name, ((const ft_file_t *)b)->name); }
extern "C" int ft_list_files(ft_file_t *out, int max) {
    if (!out || max <= 0 || !hw_sd_ok()) return 0;
    DIR *d = opendir(FT_DIR);
    if (!d) return 0;
    int n = 0; struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!ft_name_ok(e->d_name)) continue;
        char p[64]; path_of(p, sizeof p, e->d_name);
        struct stat st; if (stat(p, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        ft_file_t f = {}; strlcpy(f.name, e->d_name, sizeof f.name); f.size = (uint32_t)st.st_size;
        if (n < max) out[n++] = f;
        else {                                                 // keep the newest names
            int lo = 0; for (int i = 1; i < n; i++) if (strcmp(out[i].name, out[lo].name) < 0) lo = i;
            if (strcmp(f.name, out[lo].name) > 0) out[lo] = f;
        }
    }
    closedir(d);
    qsort(out, (size_t)n, sizeof out[0], cmp_name_desc);
    return n;
}
