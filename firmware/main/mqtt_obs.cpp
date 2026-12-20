// MQTT observer uploads. Security:
//  - TLS only (mqtts:// or wss://), servers checked against ESP-IDF's public CA bundle.
//  - LetsMesh login is a short-lived token signed by the node key (the private key never leaves the board).
//  - The custom server's password is kept in NVS and never sent back to the browser.
//  - The mesh task only copies packets into a bounded queue; if uploads stall, packets are dropped, never the radio.
#include <string.h>
#include <stdio.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "mqtt_client.h"
#include "nvs.h"
#include "node.h"
#include "net.h"
#include "mqtt_obs.h"
#include "mqtt_fmt.h"

static const char *TAG = "MQTT";
static const char *LM_URL = "wss://mqtt-us-v1.letsmesh.net:443/mqtt";
static const char *LM_AUD = "mqtt-us-v1.letsmesh.net";
#define TOKEN_LIFE (24 * 3600)
#define RENEW_AFTER_S (22 * 3600)
#define STATUS_EVERY_S 300
#define REBUILD_AFTER_S 180        // a server down this long gets a fresh client (new DNS, TLS and token)
#define WIFI_KICK_AFTER_S 600      // every server down this long while Wi-Fi says "connected": rejoin Wi-Fi

typedef struct {
    esp_mqtt_client_handle_t c;
    volatile bool connected;
    uint32_t sent;
    int64_t started_us;
    int64_t down_since_us;          // when it last stopped being connected (0 = connected or off)
    uint32_t drops;
    char note[64];
    char err[48];                   // last error reason, shown with "retrying" so it isn't lost
    char *token;                    // JWT password (heap, wiped on stop)
    bool mem_wait;                  // waiting for internal RAM to start (a Wi-Fi rejoin would not help)
} slot_t;

static SemaphoreHandle_t s_lock;
static QueueHandle_t s_q;
static mqtt_cfg_t s_cfg;
static char s_cpass[96];
static volatile bool s_reconf = true, s_running_any;
static volatile uint32_t s_dropped;
static slot_t s_slot[MQTT_SLOTS];
static char s_pubhex[65], s_topic_pk[96], s_topic_st[96];

// ---------------- settings ----------------
static void load(void) {
    memset(&s_cfg, 0, sizeof s_cfg);
    s_cfg.lm_on = true; strlcpy(s_cfg.iata, "SMF", sizeof s_cfg.iata); s_cfg.c_auth = MQTT_AUTH_USERPASS;
    nvs_handle_t h;
    if (nvs_open("hxmqtt", NVS_READONLY, &h) != ESP_OK) return;
    uint8_t v;
    if (nvs_get_u8(h, "on", &v) == ESP_OK) s_cfg.on = v;
    if (nvs_get_u8(h, "lm", &v) == ESP_OK) s_cfg.lm_on = v;
    if (nvs_get_u8(h, "con", &v) == ESP_OK) s_cfg.c_on = v;
    if (nvs_get_u8(h, "cau", &v) == ESP_OK && v <= MQTT_AUTH_USERPASS) s_cfg.c_auth = v;
    size_t n = sizeof s_cfg.iata; char t[8];
    if (nvs_get_str(h, "iata", t, &n) == ESP_OK && mqttfmt::iata_ok(t)) strlcpy(s_cfg.iata, t, sizeof s_cfg.iata);
    n = sizeof s_cfg.c_url; char host[96];
    if (nvs_get_str(h, "curl", s_cfg.c_url, &n) != ESP_OK || !mqttfmt::url_ok(s_cfg.c_url, host, sizeof host)) s_cfg.c_url[0] = 0;
    n = sizeof s_cfg.c_user; if (nvs_get_str(h, "cusr", s_cfg.c_user, &n) != ESP_OK) s_cfg.c_user[0] = 0;
    n = sizeof s_cpass; if (nvs_get_str(h, "cpw", s_cpass, &n) != ESP_OK) s_cpass[0] = 0;
    s_cfg.c_pass_set = s_cpass[0] != 0;
    nvs_close(h);
}
static void save(void) {
    nvs_handle_t h;
    if (nvs_open("hxmqtt", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "on", s_cfg.on); nvs_set_u8(h, "lm", s_cfg.lm_on); nvs_set_u8(h, "con", s_cfg.c_on); nvs_set_u8(h, "cau", s_cfg.c_auth);
    nvs_set_str(h, "iata", s_cfg.iata); nvs_set_str(h, "curl", s_cfg.c_url); nvs_set_str(h, "cusr", s_cfg.c_user);
    if (s_cpass[0]) nvs_set_str(h, "cpw", s_cpass); else nvs_erase_key(h, "cpw");
    nvs_commit(h); nvs_close(h);
}

// ---------------- helpers ----------------
static void note(int i, const char *n) { xSemaphoreTake(s_lock, portMAX_DELAY); strlcpy(s_slot[i].note, n, sizeof s_slot[i].note); xSemaphoreGive(s_lock); }
static void set_down_if_unset(int i, int64_t t) { xSemaphoreTake(s_lock, portMAX_DELAY); if (!s_slot[i].down_since_us) s_slot[i].down_since_us = t; xSemaphoreGive(s_lock); }
static void clear_down(int i) { xSemaphoreTake(s_lock, portMAX_DELAY); s_slot[i].down_since_us = 0; xSemaphoreGive(s_lock); }
static void sign_cb(const uint8_t *m, size_t l, uint8_t sig[64]) { hx_node_sign(m, (int)l, sig); }
static const char *client_ver(void) { static char v[64]; snprintf(v, sizeof v, "meshcore/hoptics-p4 %.32s", esp_app_get_description()->version); return v; }

static void publish_status(int i, const char *state) {
    if (!s_slot[i].c) return;
    hx_status_t st; hx_get_status(&st);
    char radio[48]; snprintf(radio, sizeof radio, "%.6f,%.1f,%d,%d", st.freq, st.bw, st.sf, st.cr);
    char fw[48]; snprintf(fw, sizeof fw, "hoptics-p4 %.32s", esp_app_get_description()->version);
    char *buf = (char *)heap_caps_malloc(1024, MALLOC_CAP_SPIRAM); if (!buf) return;
    size_t n = mqttfmt::status_json(buf, 1024, state, st.name, s_pubhex, time(NULL), "Elecrow CrowPanel Advanced 10.1",
                                    fw, radio, client_ver(), (long)st.uptime_s, (long)st.tx, (long)st.rx, st.noise_floor);
    if (n) esp_mqtt_client_enqueue(s_slot[i].c, s_topic_st, buf, (int)n, 0, i == 0 ? 1 : 0, true);
    free(buf);
}

static void on_event(void *arg, esp_event_base_t, int32_t id, void *data) {
    int i = (int)(intptr_t)arg;
    slot_t *s = &s_slot[i];
    esp_mqtt_event_handle_t ev = (esp_mqtt_event_handle_t)data;
    char b[64];
    switch (id) {
    case MQTT_EVENT_CONNECTED:
        xSemaphoreTake(s_lock, portMAX_DELAY); s->connected = true; s->down_since_us = 0; s->err[0] = 0; xSemaphoreGive(s_lock);
        note(i, "Connected"); publish_status(i, "online"); ESP_LOGI(TAG, "slot %d connected", i);
        break;
    case MQTT_EVENT_DISCONNECTED:
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s->connected) { s->drops++; s->down_since_us = esp_timer_get_time(); }
        s->connected = false;
        xSemaphoreGive(s_lock);
        snprintf(b, sizeof b, "%s, retrying", s->err[0] ? s->err : "Disconnected");
        note(i, b); ESP_LOGW(TAG, "slot %d disconnected: %s", i, s->err[0] ? s->err : "-");
        break;
    case MQTT_EVENT_ERROR:
        if (ev && ev->error_handle) {
            if (ev->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED)
                snprintf(s->err, sizeof s->err, "Server refused the login (code %d)", ev->error_handle->connect_return_code);
            else if (ev->error_handle->esp_tls_last_esp_err)
                snprintf(s->err, sizeof s->err, "Connection failed: %s", esp_err_to_name(ev->error_handle->esp_tls_last_esp_err));
            else if (ev->error_handle->esp_transport_sock_errno)
                snprintf(s->err, sizeof s->err, "Network error (errno %d)", ev->error_handle->esp_transport_sock_errno);
            else snprintf(s->err, sizeof s->err, "Connection error");
            note(i, s->err); ESP_LOGW(TAG, "slot %d error: %s", i, s->err);
        }
        break;
    default: break;
    }
}

static void stop_slot(int i) {
    slot_t *s = &s_slot[i];
    if (s->c) { esp_mqtt_client_stop(s->c); esp_mqtt_client_destroy(s->c); s->c = NULL; }
    if (s->token) { memset(s->token, 0, strlen(s->token)); free(s->token); s->token = NULL; }
    s->connected = false;
}

static mqtt_cfg_t s_run;              // settings copy the task works from
static char s_run_pass[96];
static bool start_slot(int i, const hx_status_t &st) {
    slot_t *s = &s_slot[i];
    const char *url; char host[96]; uint8_t auth;
    if (i == 0) { url = LM_URL; strlcpy(host, LM_AUD, sizeof host); auth = MQTT_AUTH_JWT; }
    else {
        url = s_run.c_url; auth = s_run.c_auth;
        if (!mqttfmt::url_ok(url, host, sizeof host)) { note(i, "Server address is not set"); return false; }
    }
    // Each client needs its task stack (6 KB) and two 2 KB buffers in internal RAM (TLS itself lives in PSRAM).
    // Wait for room rather than squeezing Wi-Fi, the dashboard and the Region fetch: the loop retries every second.
    // Counts as down (so the screen raises "uplink down" with this note after 2 minutes) and recovers by itself.
    size_t big = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (big < 24 * 1024) {
        if (!s->mem_wait) ESP_LOGW(TAG, "slot %d waits for memory: largest internal block %u B", i, (unsigned)big);
        s->mem_wait = true; set_down_if_unset(i, esp_timer_get_time());
        char m[48]; snprintf(m, sizeof m, "Low on memory (%u KB block), retrying", (unsigned)(big / 1024)); note(i, m);
        return false;
    }
    s->mem_wait = false;
    char user[80] = "", lwt[512];
    char cid[40]; snprintf(cid, sizeof cid, "hoptics_%.16s", s_pubhex);
    const char *pass = NULL;
    if (auth == MQTT_AUTH_JWT) {
        s->token = (char *)calloc(1, 640);
        if (!s->token || !mqttfmt::make_token(s_pubhex, host, (uint32_t)time(NULL), TOKEN_LIFE, client_ver(), sign_cb, s->token, 640)) {
            note(i, "Could not make the login token"); stop_slot(i); return false;
        }
        snprintf(user, sizeof user, "v1_%s", s_pubhex); pass = s->token;
    } else if (auth == MQTT_AUTH_USERPASS) {
        if (!s_run.c_user[0] || !s_run_pass[0]) { note(i, "Username or password missing"); return false; }
        strlcpy(user, s_run.c_user, sizeof user); pass = s_run_pass;
    }
    char radio[48]; snprintf(radio, sizeof radio, "%.6f,%.1f,%d,%d", st.freq, st.bw, st.sf, st.cr);
    size_t ln = mqttfmt::status_json(lwt, sizeof lwt, "offline", st.name, s_pubhex, time(NULL), "Elecrow CrowPanel Advanced 10.1",
                                     "hoptics-p4", radio, client_ver(), -1, 0, 0, 0);
    esp_mqtt_client_config_t c = {};
    c.broker.address.uri = url;
    c.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
    c.credentials.client_id = cid;
    if (user[0]) c.credentials.username = user;
    if (pass) c.credentials.authentication.password = pass;
    c.session.keepalive = 45;
    c.session.last_will.topic = s_topic_st; c.session.last_will.msg = lwt; c.session.last_will.msg_len = (int)ln;
    c.session.last_will.qos = 0; c.session.last_will.retain = (i == 0);
    c.network.reconnect_timeout_ms = 15000;
    c.network.timeout_ms = 15000;
    c.buffer.size = 2048; c.buffer.out_size = 2048;
    c.task.stack_size = 6144;
    c.outbox.limit = 64 * 1024;                     // bounded backlog while a server is down
    s->c = esp_mqtt_client_init(&c);                // copies the strings it keeps
    if (!s->c) { note(i, "Out of memory"); stop_slot(i); return false; }
    esp_mqtt_client_register_event(s->c, MQTT_EVENT_ANY, on_event, (void *)(intptr_t)i);
    if (esp_mqtt_client_start(s->c) != ESP_OK) { note(i, "Could not start"); stop_slot(i); return false; }
    s->started_us = esp_timer_get_time();
    set_down_if_unset(i, s->started_us);                          // counts as down until the first CONNECTED
    note(i, "Connecting...");
    return true;
}

// ---------------- task ----------------
static void mqtt_task(void *) {
    char *json = (char *)heap_caps_malloc(2048, MALLOC_CAP_SPIRAM);
    mqtt_pkt_t *p = (mqtt_pkt_t *)heap_caps_malloc(sizeof(mqtt_pkt_t), MALLOC_CAP_SPIRAM);
    if (!json || !p) { ESP_LOGE(TAG, "no memory, observer off"); free(json); free(p); s_running_any = false; vTaskDelete(NULL); return; }
    int64_t last_status = 0;
    for (;;) {
        bool got = xQueueReceive(s_q, p, pdMS_TO_TICKS(1000)) == pdTRUE;
        hx_status_t st; hx_get_status(&st);
        net_status_t ns; net_get_status(&ns);
        bool clock_ok = time(NULL) > 1700000000;
        if (s_reconf) {
            s_reconf = false;
            for (int i = 0; i < MQTT_SLOTS; i++) stop_slot(i);
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_run = s_cfg; memcpy(s_run_pass, s_cpass, sizeof s_run_pass);
            snprintf(s_topic_pk, sizeof s_topic_pk, "meshcore/%s/%s/packets", s_run.iata, s_pubhex);
            snprintf(s_topic_st, sizeof s_topic_st, "meshcore/%s/%s/status", s_run.iata, s_pubhex);
            xSemaphoreGive(s_lock);
        }
        bool want[MQTT_SLOTS] = { s_run.on && s_run.lm_on, s_run.on && s_run.c_on };
        bool can = ns.connected && clock_ok && st.named && st.radio_ok;

        int64_t now_us = esp_timer_get_time();
        int up = 0, on = 0;
        for (int i = 0; i < MQTT_SLOTS; i++) {
            slot_t *s = &s_slot[i];
            if (!want[i]) { if (s->c) stop_slot(i); clear_down(i); s->mem_wait = false; note(i, "Off"); continue; }
            on++;
            if (!can) {
                if (s->c) stop_slot(i);
                s->mem_wait = false; set_down_if_unset(i, now_us);
                note(i, !ns.connected ? "Waiting for Wi-Fi" : !clock_ok ? "Waiting for the clock (GPS or internet time)" : !st.named ? "Name this node first" : "Radio not found");
                continue;
            }
            if (s->c && s->token && now_us - s->started_us > (int64_t)RENEW_AFTER_S * 1000000) stop_slot(i);   // fresh token
            // Self-heal: a client stuck retrying for minutes gets rebuilt from scratch (new DNS lookup, TLS session
            // and login token). esp-mqtt's own retry reuses the old client, which can stay wedged after a network blip.
            xSemaphoreTake(s_lock, portMAX_DELAY); int64_t ds = s->down_since_us; xSemaphoreGive(s_lock);
            if (s->c && !s->connected && ds && now_us - ds > (int64_t)REBUILD_AFTER_S * 1000000 &&
                now_us - s->started_us > (int64_t)REBUILD_AFTER_S * 1000000) {
                ESP_LOGW(TAG, "slot %d down %lld s, rebuilding the client", i, (long long)((now_us - ds) / 1000000));
                stop_slot(i);
            }
            if (!s->c) start_slot(i, st);
            if (s->connected) up++;
        }
        // Every server down for 10 minutes while Wi-Fi still reports an address usually means the C6 link went
        // stale. Rejoin Wi-Fi once per 10 minutes at most; the slots then reconnect on their own.
        {
            static int64_t kicked_us;
            int64_t oldest = 0;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            bool mem = false;                                    // short of RAM: a Wi-Fi rejoin would not help
            for (int i = 0; i < MQTT_SLOTS; i++) {
                if (want[i] && s_slot[i].mem_wait) mem = true;
                if (want[i] && s_slot[i].down_since_us && (!oldest || s_slot[i].down_since_us < oldest)) oldest = s_slot[i].down_since_us;
            }
            xSemaphoreGive(s_lock);
            bool all_down = on > 0 && up == 0 && oldest && !mem;
            if (can && all_down && now_us - oldest > (int64_t)WIFI_KICK_AFTER_S * 1000000 && (!kicked_us || now_us - kicked_us > (int64_t)WIFI_KICK_AFTER_S * 1000000)) {
                kicked_us = now_us;
                ESP_LOGW(TAG, "all uplinks down %lld s with Wi-Fi up, rejoining Wi-Fi", (long long)((now_us - oldest) / 1000000));
                net_rejoin();
            }
        }
        s_running_any = (s_slot[0].c || s_slot[1].c);

        if (got && s_running_any) {
            struct timeval tv; gettimeofday(&tv, NULL);
            size_t n = mqttfmt::packet_json(json, 2048, st.name, s_pubhex, tv.tv_sec, tv.tv_usec, p->raw, p->len, p->ptype, p->direct,
                                            p->payload_len, p->tx, p->snr, p->rssi, p->score, p->hash, p->path, p->hops, p->hash_size);
            for (int i = 0; i < MQTT_SLOTS && n; i++)
                if (s_slot[i].c && s_slot[i].connected && esp_mqtt_client_enqueue(s_slot[i].c, s_topic_pk, json, (int)n, 0, 0, true) >= 0) {
                    xSemaphoreTake(s_lock, portMAX_DELAY); s_slot[i].sent++; xSemaphoreGive(s_lock);
                }
        }
        int64_t now = esp_timer_get_time();
        if (now - last_status > (int64_t)STATUS_EVERY_S * 1000000) {
            last_status = now;
            for (int i = 0; i < MQTT_SLOTS; i++) if (s_slot[i].connected) publish_status(i, "online");
        }
    }
}

// ---------------- API ----------------
extern "C" void mqtt_obs_start(void) {
    if (s_q) return;
    s_lock = xSemaphoreCreateMutex();
    load();
    uint8_t pub[32]; hx_node_pubkey(pub); mqttfmt::hex_upper(s_pubhex, pub, 32);
    static StaticQueue_t qs; static uint8_t *qbuf;
    qbuf = (uint8_t *)heap_caps_malloc(24 * sizeof(mqtt_pkt_t), MALLOC_CAP_SPIRAM);
    if (!qbuf) { ESP_LOGE(TAG, "no memory"); return; }
    s_q = xQueueCreateStatic(24, sizeof(mqtt_pkt_t), qbuf, &qs);
    xTaskCreatePinnedToCore(mqtt_task, "mqttobs", 8192, NULL, 3, NULL, 0);
}
extern "C" bool mqtt_obs_wanted(void) { return s_q && s_running_any; }
extern "C" void mqtt_obs_packet(const mqtt_pkt_t *p) {
    if (!s_q || !s_running_any) return;
    if (xQueueSend(s_q, p, 0) != pdTRUE) s_dropped = s_dropped + 1;
}
extern "C" void mqtt_obs_get_cfg(mqtt_cfg_t *out) {
    if (!s_lock) { memset(out, 0, sizeof *out); return; }
    xSemaphoreTake(s_lock, portMAX_DELAY); *out = s_cfg; xSemaphoreGive(s_lock);
}
extern "C" bool mqtt_obs_set_cfg(const mqtt_cfg_t *in, const char *new_pass, char *err, size_t en) {
    char host[96];
    if (!mqttfmt::iata_ok(in->iata)) { snprintf(err, en, "Region code must be 3-4 capital letters (e.g. SMF)"); return false; }
    if (in->c_url[0] && !mqttfmt::url_ok(in->c_url, host, sizeof host)) { snprintf(err, en, "Server must be mqtts://host:port or wss://host:port/path"); return false; }
    if (in->c_on && !in->c_url[0]) { snprintf(err, en, "Enter the server address first"); return false; }
    if (in->c_auth > MQTT_AUTH_USERPASS) { snprintf(err, en, "Bad sign-in type"); return false; }
    if (strnlen(in->c_user, sizeof in->c_user) >= sizeof in->c_user) { snprintf(err, en, "Username too long"); return false; }
    for (const char *c = in->c_user; *c; c++) if ((unsigned char)*c < 0x21 || (unsigned char)*c > 0x7E) { snprintf(err, en, "Username has spaces or odd characters"); return false; }
    if (new_pass && strlen(new_pass) >= sizeof s_cpass) { snprintf(err, en, "Password too long"); return false; }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    // The saved password must never follow a change of server or username: otherwise a signed-in browser could
    // point the custom server at its own machine and receive the real password.
    bool moved = strcmp(in->c_url, s_cfg.c_url) || strcmp(in->c_user, s_cfg.c_user);
    if (moved && !new_pass && s_cpass[0] && in->c_auth == MQTT_AUTH_USERPASS) {
        xSemaphoreGive(s_lock);
        snprintf(err, en, "Re-enter the password when you change the server or username"); return false;
    }
    if (moved && !new_pass) memset(s_cpass, 0, sizeof s_cpass);   // other sign-in types: drop the old password
    s_cfg.on = in->on; s_cfg.lm_on = in->lm_on; s_cfg.c_on = in->c_on; s_cfg.c_auth = in->c_auth;
    strlcpy(s_cfg.iata, in->iata, sizeof s_cfg.iata); strlcpy(s_cfg.c_url, in->c_url, sizeof s_cfg.c_url); strlcpy(s_cfg.c_user, in->c_user, sizeof s_cfg.c_user);
    if (new_pass) { memset(s_cpass, 0, sizeof s_cpass); strlcpy(s_cpass, new_pass, sizeof s_cpass); }
    s_cfg.c_pass_set = s_cpass[0] != 0;
    save();
    xSemaphoreGive(s_lock);
    s_reconf = true;
    return true;
}
extern "C" void mqtt_obs_get_state(mqtt_slot_state_t out[MQTT_SLOTS], uint32_t *dropped) {
    if (!s_lock) { memset(out, 0, sizeof(mqtt_slot_state_t) * MQTT_SLOTS); if (dropped) *dropped = 0; return; }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < MQTT_SLOTS; i++) {
        out[i].enabled = s_cfg.on && (i == 0 ? s_cfg.lm_on : s_cfg.c_on);
        out[i].connected = s_slot[i].connected; out[i].sent = s_slot[i].sent; out[i].drops = s_slot[i].drops;
        int64_t ds = s_slot[i].down_since_us;
        out[i].down_s = (out[i].enabled && !out[i].connected && ds) ? (uint32_t)((esp_timer_get_time() - ds) / 1000000) : 0;
        strlcpy(out[i].note, s_slot[i].note, sizeof out[i].note);
    }
    xSemaphoreGive(s_lock);
    if (dropped) *dropped = s_dropped;
}
