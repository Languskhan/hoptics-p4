// Settings backup and restore (see backup.h, bk_fmt.h, bk_crypt.h).
//
// The work (PBKDF2 takes a few seconds, SD reads and writes) runs on a short-lived task so the screen stays
// smooth; the UI polls bk_get_status. The passphrase, key and decrypted settings live only in this file's
// buffers and are wiped as soon as they are not needed. File names are checked like the dashboard's SD names.
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_app_desc.h"
#include "nvs.h"
#include "hw.h"
#include "node.h"
#include "backup.h"
#include "bk_crypt.h"

#define TAG "BACKUP"
#define DIR_ "/sd/files"
#define FILE_MAX (BK_HDR + BK_PLAIN_MAX + BK_TAG)

static SemaphoreHandle_t s_mx;
static bk_status_t s_st;
static char s_pass[BK_PASS_MAX + 1], s_name[52];
static uint8_t *s_plain; static size_t s_plain_n;               // an opened backup (BKS_READY), PSRAM
static bool s_job_save;

static void lock(void) { if (!s_mx) s_mx = xSemaphoreCreateMutex(); xSemaphoreTake(s_mx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mx); }
static void set(uint8_t st, const char *msg, const char *file) {
    lock(); s_st.state = st; strlcpy(s_st.msg, msg, sizeof s_st.msg); if (file) strlcpy(s_st.file, file, sizeof s_st.file); unlock();
}
static void wipe_plain(void) {
    if (s_plain) { mbedtls_platform_zeroize(s_plain, BK_PLAIN_MAX); heap_caps_free(s_plain); s_plain = NULL; }
    s_plain_n = 0;
}
static bool name_ok(const char *n) {
    size_t k = strlen(n);
    if (k < 5 || k > 48 || n[0] == '.' || strstr(n, "..") || strcmp(n + k - 4, ".hxb")) return false;
    for (const char *p = n; *p; p++) if (!(isalnum((unsigned char)*p) || *p == '.' || *p == '_' || *p == '-')) return false;
    return true;
}
static bool pass_ok(const char *p) {
    size_t n = strlen(p);
    if (n < BK_PASS_MIN || n > BK_PASS_MAX) return false;
    for (size_t i = 0; i < n; i++) if ((uint8_t)p[i] < 0x20) return false;
    return true;
}

// ---------------- collect every setting on the allow list ----------------
static bool collect(bk_w_t *w) {
    for (int i = 0; i < BK_NS_N; i++) {
        nvs_handle_t h;
        if (nvs_open(BK_NS[i], NVS_READONLY, &h) != ESP_OK) continue;          // never written: nothing to keep
        nvs_iterator_t it = NULL;
        esp_err_t e = nvs_entry_find(NVS_DEFAULT_PART_NAME, BK_NS[i], NVS_TYPE_ANY, &it);
        while (e == ESP_OK) {
            nvs_entry_info_t inf; nvs_entry_info(it, &inf);
            const char *k = inf.key; bool ok = true;
            if (!bk_key_skip(BK_NS[i], k)) {
                switch (inf.type) {
                case NVS_TYPE_U8:  { uint8_t v;  ok = nvs_get_u8(h, k, &v) == ESP_OK && bk_entry(w, BK_NS[i], k, BK_U8, &v, 1); break; }
                case NVS_TYPE_I8:  { int8_t v;   ok = nvs_get_i8(h, k, &v) == ESP_OK && bk_entry(w, BK_NS[i], k, BK_I8, &v, 1); break; }
                case NVS_TYPE_U16: { uint16_t v; ok = nvs_get_u16(h, k, &v) == ESP_OK && bk_entry(w, BK_NS[i], k, BK_U16, &v, 2); break; }
                case NVS_TYPE_I16: { int16_t v;  ok = nvs_get_i16(h, k, &v) == ESP_OK && bk_entry(w, BK_NS[i], k, BK_I16, &v, 2); break; }
                case NVS_TYPE_U32: { uint32_t v; ok = nvs_get_u32(h, k, &v) == ESP_OK && bk_entry(w, BK_NS[i], k, BK_U32, &v, 4); break; }
                case NVS_TYPE_I32: { int32_t v;  ok = nvs_get_i32(h, k, &v) == ESP_OK && bk_entry(w, BK_NS[i], k, BK_I32, &v, 4); break; }
                case NVS_TYPE_U64: { uint64_t v; ok = nvs_get_u64(h, k, &v) == ESP_OK && bk_entry(w, BK_NS[i], k, BK_U64, &v, 8); break; }
                case NVS_TYPE_I64: { int64_t v;  ok = nvs_get_i64(h, k, &v) == ESP_OK && bk_entry(w, BK_NS[i], k, BK_I64, &v, 8); break; }
                case NVS_TYPE_STR: case NVS_TYPE_BLOB: {
                    size_t n = 0; bool str = inf.type == NVS_TYPE_STR;
                    ok = (str ? nvs_get_str(h, k, NULL, &n) : nvs_get_blob(h, k, NULL, &n)) == ESP_OK && n <= BK_VAL_MAX;
                    uint8_t *v = ok ? (uint8_t *)heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM) : NULL;
                    ok = v && (str ? nvs_get_str(h, k, (char *)v, &n) : nvs_get_blob(h, k, v, &n)) == ESP_OK &&
                         bk_entry(w, BK_NS[i], k, str ? BK_STR : BK_BLOB, v, (uint32_t)n);
                    if (v) { mbedtls_platform_zeroize(v, n); heap_caps_free(v); }
                    break;
                }
                default: break;                                                // other types: none are used
                }
            }
            if (!ok) { ESP_LOGW(TAG, "%s/%s not saved", BK_NS[i], k); nvs_release_iterator(it); nvs_close(h); return false; }
            e = nvs_entry_next(&it);
        }
        nvs_release_iterator(it);
        nvs_close(h);
    }
    return bk_end(w);
}

// ---------------- save ----------------
static void do_save(void) {
    uint8_t *buf = (uint8_t *)heap_caps_calloc(1, FILE_MAX, MALLOC_CAP_SPIRAM);
    uint8_t *plain = (uint8_t *)heap_caps_calloc(1, FILE_MAX, MALLOC_CAP_SPIRAM);   // settings, then the read-back check
    uint8_t key[32];
    char path[64], tmp[72], name[52] = "";
    if (!buf || !plain) { set(BKS_FAIL, "Not enough memory for a backup right now.", NULL); goto out; }
    if (!hw_sd_ok() && !hw_sd_mount()) { set(BKS_FAIL, "No SD card. Put one in and try again.", NULL); goto out; }
    {
        hx_status_t st; hx_get_status(&st);
        time_t now = st.clock_set ? (time_t)st.clock : 0;
        bk_w_t w; bk_begin(&w, plain, BK_PLAIN_MAX, (uint32_t)now, esp_app_get_description()->version);
        if (!collect(&w)) { set(BKS_FAIL, "Could not read all settings (too many?). Nothing was saved.", NULL); mbedtls_platform_zeroize(plain, BK_PLAIN_MAX); goto out; }
        set(BKS_BUSY, "Locking with your passphrase (a few seconds)...", NULL);
        bk_hdr_t h = {}; h.iters = BK_ITERS; h.plain_len = (uint32_t)w.n;
        esp_fill_random(h.salt, sizeof h.salt); esp_fill_random(h.nonce, sizeof h.nonce);
        bk_hdr_pack(&h, buf);
        bool ok = bk_kdf(s_pass, h.salt, h.iters, key) && bk_seal(key, h.nonce, buf, BK_HDR, plain, w.n, buf + BK_HDR, buf + BK_HDR + w.n);
        mbedtls_platform_zeroize(key, sizeof key); mbedtls_platform_zeroize(plain, FILE_MAX);
        if (!ok) { set(BKS_FAIL, "Encryption failed. Nothing was saved.", NULL); goto out; }
        size_t fl = BK_HDR + w.n + BK_TAG;
        struct tm lt; if (now) localtime_r(&now, &lt);
        struct stat sb; if (stat(DIR_, &sb) != 0) mkdir(DIR_, 0775);
        for (int i = 0; i < 20; i++) {
            if (now) snprintf(name, sizeof name, i ? "hoptics-backup-%04d%02d%02d-%02d%02d-%d.hxb" : "hoptics-backup-%04d%02d%02d-%02d%02d.hxb",
                              lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min, i + 1);
            else snprintf(name, sizeof name, "hoptics-backup-%08lx.hxb", (unsigned long)esp_random());
            snprintf(path, sizeof path, DIR_ "/%s", name);
            if (stat(path, &sb) != 0) break;
            name[0] = 0;
        }
        if (!name[0]) { set(BKS_FAIL, "Too many backups with this time. Try again in a minute.", NULL); goto out; }
        snprintf(tmp, sizeof tmp, DIR_ "/.backup.part");
        FILE *f = fopen(tmp, "wb");
        ok = f && fwrite(buf, 1, fl, f) == fl;
        if (f && fclose(f) != 0) ok = false;
        if (ok) {                                                           // read it back before calling it done
            f = fopen(tmp, "rb");                                           // plain is wiped: reuse it for the check
            size_t got = f ? fread(plain, 1, FILE_MAX, f) : 0;
            if (f) fclose(f);
            ok = got == fl && !memcmp(plain, buf, fl);
        }
        if (ok) ok = rename(tmp, path) == 0;
        if (!ok) { remove(tmp); set(BKS_FAIL, "Writing to the SD card failed. Nothing was saved.", NULL); goto out; }
        char m[140]; snprintf(m, sizeof m, "Saved %s (%u settings). Download it from the web dashboard's SD card list.", name, (unsigned)w.count);
        set(BKS_SAVED, m, name);
        ESP_LOGI(TAG, "saved %s, %u settings", name, (unsigned)w.count);
    }
out:
    heap_caps_free(buf); heap_caps_free(plain);
}

// ---------------- open ----------------
static void do_open(void) {
    uint8_t *buf = (uint8_t *)heap_caps_malloc(FILE_MAX, MALLOC_CAP_SPIRAM);
    uint8_t key[32]; char path[64]; size_t fl = 0; bk_hdr_t h; bk_info_t info;
    lock(); wipe_plain(); unlock();
    uint8_t *plain = (uint8_t *)heap_caps_calloc(1, BK_PLAIN_MAX, MALLOC_CAP_SPIRAM);
    if (!buf || !plain) { set(BKS_FAIL, "Not enough memory right now.", NULL); goto out; }
    if (!hw_sd_ok() && !hw_sd_mount()) { set(BKS_FAIL, "No SD card.", NULL); goto out; }
    snprintf(path, sizeof path, DIR_ "/%s", s_name);
    {
        FILE *f = fopen(path, "rb");
        if (f) { fl = fread(buf, 1, FILE_MAX, f); if (fgetc(f) != EOF) fl = 0; fclose(f); }
    }
    if (!bk_hdr_parse(buf, fl, &h)) { set(BKS_FAIL, "That file isn't a Hoptics backup this version can open.", NULL); goto out; }
    set(BKS_BUSY, "Unlocking (a few seconds)...", NULL);
    if (!bk_kdf(s_pass, h.salt, h.iters, key) || !bk_open(key, h.nonce, buf, BK_HDR, buf + BK_HDR, h.plain_len, buf + BK_HDR + h.plain_len, plain)) {
        mbedtls_platform_zeroize(key, sizeof key);
        set(BKS_FAIL, "Wrong passphrase, or the file was changed or damaged. Nothing was restored.", NULL); goto out;
    }
    mbedtls_platform_zeroize(key, sizeof key);
    if (!bk_check(plain, h.plain_len, &info)) { mbedtls_platform_zeroize(plain, BK_PLAIN_MAX); set(BKS_FAIL, "The backup holds settings this version won't restore. Nothing was restored.", NULL); goto out; }
    lock(); s_plain = plain; s_plain_n = h.plain_len; plain = NULL; s_st.info = info; unlock();
    set(BKS_READY, "Backup unlocked and checked.", s_name);
out:
    heap_caps_free(buf);
    if (plain) heap_caps_free(plain);                                   // wiped above when it held anything
}

static void task_fn(void *) {
    if (s_job_save) do_save(); else do_open();
    mbedtls_platform_zeroize(s_pass, sizeof s_pass);
    vTaskDelete(NULL);
}
static bool start(bool save, const char *pass, const char *name) {
    lock();
    bool busy = s_st.state == BKS_BUSY; if (!busy) s_st.state = BKS_BUSY;
    unlock();
    if (busy) return false;
    if (!pass_ok(pass)) { set(BKS_FAIL, "Use a passphrase of 8 to 64 characters.", NULL); return false; }
    if (name && !name_ok(name)) { set(BKS_FAIL, "That file name isn't allowed.", NULL); return false; }
    strlcpy(s_pass, pass, sizeof s_pass); if (name) strlcpy(s_name, name, sizeof s_name);
    s_job_save = save;
    set(BKS_BUSY, save ? "Reading settings..." : "Reading the file...", NULL);
    if (xTaskCreatePinnedToCore(task_fn, "bk", 8192, NULL, 2, NULL, 0) != pdPASS) {
        mbedtls_platform_zeroize(s_pass, sizeof s_pass); set(BKS_FAIL, "Could not start (memory).", NULL); return false;
    }
    return true;
}
extern "C" bool bk_save(const char *pass) { return start(true, pass, NULL); }
extern "C" bool bk_open_file(const char *name, const char *pass) { return start(false, pass, name); }
extern "C" void bk_cancel(void) {
    lock(); if (s_st.state != BKS_BUSY) { wipe_plain(); s_st.state = BKS_IDLE; s_st.msg[0] = 0; } unlock();
}
extern "C" void bk_get_status(bk_status_t *o) { lock(); *o = s_st; unlock(); }

extern "C" bool bk_apply(void) {
    lock();
    bool ok = s_st.state == BKS_READY && s_plain && s_plain_n;
    if (ok) {
        nvs_handle_t h;
        ok = nvs_open("hxbk", NVS_READWRITE, &h) == ESP_OK;
        if (ok) { ok = nvs_set_blob(h, "stage", s_plain, s_plain_n) == ESP_OK && nvs_commit(h) == ESP_OK; nvs_close(h); }
        wipe_plain();
    }
    s_st.state = ok ? BKS_BUSY : BKS_FAIL;
    strlcpy(s_st.msg, ok ? "Restarting to restore..." : "Could not stage the restore (settings storage full?). Nothing changed.", sizeof s_st.msg);
    unlock();
    if (!ok) return false;
    ESP_LOGW(TAG, "restore staged, restarting");
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
    return true;
}

extern "C" int bk_list(char names[][52], int max) {
    int n = 0;
    if (!hw_sd_ok()) return 0;
    DIR *d = opendir(DIR_); if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!name_ok(e->d_name)) continue;
        if (n < max) { strlcpy(names[n++], e->d_name, 52); continue; }
        int lo = 0; for (int i = 1; i < n; i++) if (strcmp(names[i], names[lo]) < 0) lo = i;   // keep the newest names
        if (strcmp(e->d_name, names[lo]) > 0) strlcpy(names[lo], e->d_name, 52);
    }
    closedir(d);
    qsort(names, n, 52, [](const void *a, const void *b) { return -strcmp((const char *)a, (const char *)b); });
    return n;
}

// ---------------- at start: write a staged restore ----------------
static void ns_clear(const char *ns) {                                       // erase every key except kept ones
    char keys[64][16]; int nk;
    do {
        nk = 0; nvs_iterator_t it = NULL;
        esp_err_t e = nvs_entry_find(NVS_DEFAULT_PART_NAME, ns, NVS_TYPE_ANY, &it);
        while (e == ESP_OK && nk < 64) {
            nvs_entry_info_t inf; nvs_entry_info(it, &inf);
            if (!bk_key_skip(ns, inf.key)) strlcpy(keys[nk++], inf.key, 16);
            e = nvs_entry_next(&it);
        }
        nvs_release_iterator(it);
        nvs_handle_t h; if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) return;
        for (int i = 0; i < nk; i++) nvs_erase_key(h, keys[i]);
        nvs_commit(h); nvs_close(h);
    } while (nk == 64);
}
extern "C" void bk_boot_apply(void) {
    nvs_handle_t h; size_t n = 0;
    if (nvs_open("hxbk", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "stage", NULL, &n) != ESP_OK || !n) { nvs_close(h); return; }
    uint8_t *p = n <= BK_PLAIN_MAX ? (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM) : NULL;
    bk_info_t info;
    bool ok = p && nvs_get_blob(h, "stage", p, &n) == ESP_OK && bk_check(p, n, &info);
    if (ok) {
        for (int i = 0; i < BK_NS_N; i++) ns_clear(BK_NS[i]);
        size_t off = 44; bk_ent_t e; int bad = 0;
        nvs_handle_t w = 0; char cur[16] = "";
        for (unsigned i = 0; i < info.count && bk_next(p, n, &off, &e); i++) {
            if (strcmp(cur, e.ns)) {
                if (w) { nvs_commit(w); nvs_close(w); w = 0; }
                if (nvs_open(e.ns, NVS_READWRITE, &w) != ESP_OK) { w = 0; bad++; continue; }
                strlcpy(cur, e.ns, sizeof cur);
            }
            uint64_t v = 0; memcpy(&v, e.val, bk_int_size(e.type));          // little-endian, like the device
            esp_err_t r;
            switch (e.type) {
            case BK_U8: r = nvs_set_u8(w, e.key, (uint8_t)v); break;   case BK_I8: r = nvs_set_i8(w, e.key, (int8_t)v); break;
            case BK_U16: r = nvs_set_u16(w, e.key, (uint16_t)v); break; case BK_I16: r = nvs_set_i16(w, e.key, (int16_t)v); break;
            case BK_U32: r = nvs_set_u32(w, e.key, (uint32_t)v); break; case BK_I32: r = nvs_set_i32(w, e.key, (int32_t)v); break;
            case BK_U64: r = nvs_set_u64(w, e.key, v); break;           case BK_I64: r = nvs_set_i64(w, e.key, (int64_t)v); break;
            case BK_STR: r = nvs_set_str(w, e.key, (const char *)e.val); break;
            default: r = nvs_set_blob(w, e.key, e.val, e.len); break;
            }
            if (r != ESP_OK) bad++;
        }
        if (w) { nvs_commit(w); nvs_close(w); }
        ESP_LOGW(TAG, "restored %u settings from a backup made with %s (%d failed)", (unsigned)info.count, info.fw, bad);
    } else ESP_LOGE(TAG, "staged restore unreadable: dropped, settings unchanged");
    if (p) { mbedtls_platform_zeroize(p, n); heap_caps_free(p); }
    nvs_erase_key(h, "stage"); nvs_commit(h); nvs_close(h);
}
