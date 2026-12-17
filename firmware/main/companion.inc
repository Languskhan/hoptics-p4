// ==== [CMP] MeshCore companion protocol on the UART 5V IN port (J10: GPIO34 TX, GPIO33 RX, 115200 8N1) ====
// Included by node.cpp (same translation unit: it uses the mesh, its lock and the chat limiter). Everything here
// runs on the mesh task, except the reader task that only collects bytes into whole frames.
// Lets a MeshCore client (meshcore-cli, the Flipper MeshCore Pager, a Cardputer) use the Console as its radio.
// A subset of the reference (examples/companion_radio, MIT, Scott Powell / rippleradios.com):
//   app start, device query, contacts (with 'since'), send DM / channel text, message sync with the waiting push,
//   time, advert, advert name, channels (get/set), battery+storage, radio params, TX power.
// Off by default. The same RF rules as the screen: chat sends go through the chat limiter, adverts through the
// advert limiter, radio settings through hx_radio_set (band-checked). Private keys are never exported or imported.
#include "driver/uart.h"
#include "cmp_frame.h"

#define CMP_UART UART_NUM_3
#define CMP_PIN_TX 34
#define CMP_PIN_RX 33
#define CMP_VER 3                       // protocol level reported to apps (V3 message frames)
#define CMP_QUEUE 24                    // messages waiting for the app

enum { CMP_APP_START = 1, CMP_SEND_TXT = 2, CMP_SEND_CHAN = 3, CMP_GET_CONTACTS = 4, CMP_GET_TIME = 5, CMP_SET_TIME = 6,
       CMP_SELF_ADVERT = 7, CMP_SET_NAME = 8, CMP_SYNC_NEXT = 10, CMP_SET_RADIO = 11, CMP_SET_TX = 12,
       CMP_BATT = 20, CMP_DEVICE_QUERY = 22, CMP_GET_CHANNEL = 31, CMP_SET_CHANNEL = 32 };
enum { R_OK = 0, R_ERR = 1, R_CONTACTS_START = 2, R_CONTACT = 3, R_END_CONTACTS = 4, R_SELF_INFO = 5, R_SENT = 6,
       R_CONTACT_MSG = 7, R_CHANNEL_MSG = 8, R_TIME = 9, R_NO_MORE = 10, R_BATT = 12, R_DEVICE_INFO = 13,
       R_CONTACT_MSG_V3 = 16, R_CHANNEL_MSG_V3 = 17, R_CHANNEL_INFO = 18 };
enum { P_ADVERT = 0x80, P_PATH_UPDATED = 0x81, P_SEND_CONFIRMED = 0x82, P_MSG_WAITING = 0x83, P_NEW_ADVERT = 0x8A };
enum { E_UNSUPPORTED = 1, E_NOT_FOUND = 2, E_TABLE_FULL = 3, E_BAD_STATE = 4, E_ILLEGAL_ARG = 6 };

static volatile bool s_cmp_on;                  // port open (owner's switch)
static bool s_cmp_app;                          // an app has said hello since the port opened (pushes only then)
static uint8_t s_cmp_ver = 1;                   // the app's protocol level (DEVICE_QUERY)
static QueueHandle_t s_cmp_in;                  // whole frames from the reader task
typedef struct { uint16_t len; uint8_t b[CMP_FRAME_MAX]; } cmp_f_t;
EXT_RAM_BSS_ATTR static cmp_f_t s_cmp_q[CMP_QUEUE]; static int s_cmp_qh, s_cmp_qn;   // waiting messages (mesh task)
static int s_cmp_iter = -1; static uint32_t s_cmp_since;   // contacts being streamed (-1: none)
static struct { uint32_t ack, sent_ms; } s_cmp_acks[8]; static int s_cmp_ack_i;
static uint32_t s_cmp_rx_frames, s_cmp_tx_frames;     // counters (atomic adds)

static void cmp_write(const uint8_t *p, size_t n) {
    if (!s_cmp_on) return;
    uint8_t f[CMP_FRAME_MAX + 3]; size_t k = cmp_tx_frame(p, n, f, sizeof f);
    if (k && uart_write_bytes(CMP_UART, f, k) == (int)k) __atomic_add_fetch(&s_cmp_tx_frames, 1, __ATOMIC_RELAXED);
}
static void cmp_ok(void) { uint8_t b = R_OK; cmp_write(&b, 1); }
static void cmp_err(uint8_t e) { uint8_t b[2] = { R_ERR, e }; cmp_write(b, 2); }

static void cmp_reader(void *) {
    static cmp_rx_t r; uint8_t b[64];
    for (;;) {
        if (!s_cmp_on) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }
        int n = uart_read_bytes(CMP_UART, b, sizeof b, pdMS_TO_TICKS(50));
        for (int i = 0; i < n; i++) {
            int k = cmp_rx_byte(&r, b[i]);
            if (k > 0) {
                static cmp_f_t f; f.len = (uint16_t)k; memcpy(f.b, r.buf, (size_t)k);
                if (xQueueSend(s_cmp_in, &f, 0) == pdTRUE) __atomic_add_fetch(&s_cmp_rx_frames, 1, __ATOMIC_RELAXED);   // full: the app retries (no reply)
            }
        }
    }
}
static void cmp_open(bool on) {
    if (on == s_cmp_on) return;
    if (on) {
        if (!uart_is_driver_installed(CMP_UART)) {
            uart_config_t c = {}; c.baud_rate = 115200; c.data_bits = UART_DATA_8_BITS; c.parity = UART_PARITY_DISABLE;
            c.stop_bits = UART_STOP_BITS_1; c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE; c.source_clk = UART_SCLK_DEFAULT;
            if (uart_driver_install(CMP_UART, 1024, 4096, 0, NULL, 0) != ESP_OK || uart_param_config(CMP_UART, &c) != ESP_OK ||
                uart_set_pin(CMP_UART, CMP_PIN_TX, CMP_PIN_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
                ESP_LOGE(TAG, "companion port: UART setup failed"); return;
            }
        }
        uart_flush_input(CMP_UART);
        s_cmp_app = false; s_cmp_iter = -1; s_cmp_qn = 0;
        s_cmp_on = true;
        ESP_LOGI(TAG, "companion port open (J10, 115200)");
    } else {
        s_cmp_on = false; s_cmp_app = false; s_cmp_iter = -1;
        ESP_LOGI(TAG, "companion port closed");
    }
}
static void cmp_queue(const uint8_t *f, int n) {
    if (n <= 0 || n > CMP_FRAME_MAX) return;
    if (s_cmp_qn == CMP_QUEUE) { s_cmp_qh = (s_cmp_qh + 1) % CMP_QUEUE; s_cmp_qn--; }   // full: drop the oldest
    cmp_f_t *q = &s_cmp_q[(s_cmp_qh + s_cmp_qn) % CMP_QUEUE]; q->len = (uint16_t)n; memcpy(q->b, f, (size_t)n); s_cmp_qn++;
    uint8_t p = P_MSG_WAITING; cmp_write(&p, 1);
}

// ---- hooks from HxMesh (mesh task) ----
static void cmp_on_dm(const ContactInfo &from, mesh::Packet *pkt, uint32_t ts, const char *text) {
    if (!s_cmp_on || !s_cmp_app) return;
    uint8_t f[CMP_FRAME_MAX]; int i = 0;
    if (s_cmp_ver >= 3) { f[i++] = R_CONTACT_MSG_V3; f[i++] = (uint8_t)(int8_t)(pkt->getSNR() * 4); f[i++] = 0; f[i++] = 0; }
    else f[i++] = R_CONTACT_MSG;
    memcpy(f + i, from.id.pub_key, 6); i += 6;
    f[i++] = pkt->isRouteFlood() ? pkt->path_len : 0xFF;
    f[i++] = TXT_TYPE_PLAIN;
    memcpy(f + i, &ts, 4); i += 4;
    int t = (int)strnlen(text, CMP_FRAME_MAX); if (i + t > CMP_FRAME_MAX) t = CMP_FRAME_MAX - i;
    memcpy(f + i, text, (size_t)t); i += t;
    cmp_queue(f, i);
}
static void cmp_on_chan(int idx, mesh::Packet *pkt, uint32_t ts, const char *text) {
    if (!s_cmp_on || !s_cmp_app || idx < 0) return;
    uint8_t f[CMP_FRAME_MAX]; int i = 0;
    if (s_cmp_ver >= 3) { f[i++] = R_CHANNEL_MSG_V3; f[i++] = (uint8_t)(int8_t)(pkt->getSNR() * 4); f[i++] = 0; f[i++] = 0; }
    else f[i++] = R_CHANNEL_MSG;
    f[i++] = (uint8_t)idx;
    f[i++] = pkt->isRouteFlood() ? pkt->path_len : 0xFF;
    f[i++] = TXT_TYPE_PLAIN;
    memcpy(f + i, &ts, 4); i += 4;
    int t = (int)strnlen(text, CMP_FRAME_MAX); if (i + t > CMP_FRAME_MAX) t = CMP_FRAME_MAX - i;
    memcpy(f + i, text, (size_t)t); i += t;
    cmp_queue(f, i);
}
static void cmp_on_ack(const uint8_t *data) {
    if (!s_cmp_on || !s_cmp_app) return;
    uint32_t a; memcpy(&a, data, 4);
    for (auto &e : s_cmp_acks) if (e.ack && e.ack == a) {
        uint8_t f[9]; f[0] = P_SEND_CONFIRMED; memcpy(f + 1, &a, 4);
        uint32_t trip = ms_now() - e.sent_ms; memcpy(f + 5, &trip, 4);
        cmp_write(f, 9); e.ack = 0; return;
    }
}
static void cmp_contact_frame(uint8_t code, const ContactInfo &c) {
    uint8_t f[CMP_FRAME_MAX]; int i = 0;
    f[i++] = code;
    memcpy(f + i, c.id.pub_key, PUB_KEY_SIZE); i += PUB_KEY_SIZE;
    f[i++] = c.type; f[i++] = c.flags; f[i++] = c.out_path_len;
    memcpy(f + i, c.out_path, MAX_PATH_SIZE); i += MAX_PATH_SIZE;
    memset(f + i, 0, 32); memcpy(f + i, c.name, strnlen(c.name, 31)); i += 32;
    memcpy(f + i, &c.last_advert_timestamp, 4); i += 4;
    memcpy(f + i, &c.gps_lat, 4); i += 4; memcpy(f + i, &c.gps_lon, 4); i += 4;
    memcpy(f + i, &c.lastmod, 4); i += 4;
    static_assert(1 + PUB_KEY_SIZE + 3 + MAX_PATH_SIZE + 32 + 16 <= CMP_FRAME_MAX, "contact frame fits");
    cmp_write(f, (size_t)i);
}
static void cmp_on_advert(const ContactInfo &c, bool is_new) {
    if (!s_cmp_on || !s_cmp_app) return;
    if (is_new) { cmp_contact_frame(P_NEW_ADVERT, c); return; }
    uint8_t f[1 + PUB_KEY_SIZE]; f[0] = P_ADVERT; memcpy(f + 1, c.id.pub_key, PUB_KEY_SIZE); cmp_write(f, sizeof f);
}
static void cmp_on_path(const ContactInfo &c) {
    if (!s_cmp_on || !s_cmp_app) return;
    uint8_t f[1 + PUB_KEY_SIZE]; f[0] = P_PATH_UPDATED; memcpy(f + 1, c.id.pub_key, PUB_KEY_SIZE); cmp_write(f, sizeof f);
}

// ---- commands ----
static void cmp_handle(uint8_t *c, int len) {
    char text[CMP_FRAME_MAX + 1];
    switch (c[0]) {
    case CMP_DEVICE_QUERY: {
        if (len < 2) { cmp_err(E_ILLEGAL_ARG); return; }
        s_cmp_ver = c[1];
        uint8_t f[96]; int i = 0;
        f[i++] = R_DEVICE_INFO; f[i++] = CMP_VER;
        f[i++] = (uint8_t)(MAX_CONTACTS / 2 > 255 ? 255 : MAX_CONTACTS / 2); f[i++] = MAX_GROUP_CHANNELS;
        uint32_t pin = 0; memcpy(f + i, &pin, 4); i += 4;                       // no BLE PIN on a wire
        memset(f + i, 0, 12); strlcpy((char *)f + i, esp_app_get_description()->date, 12); i += 12;
        memset(f + i, 0, 40); strlcpy((char *)f + i, s_board.getManufacturerName(), 40); i += 40;
        memset(f + i, 0, 20); strlcpy((char *)f + i, esp_app_get_description()->version, 20); i += 20;
        f[i++] = 0;                                                             // does not repeat
        f[i++] = (uint8_t)(s_path_hash - 1);                                    // path hash mode (0 = 1 byte)
        cmp_write(f, (size_t)i);
        return; }
    case CMP_APP_START: {
        if (len < 8) { cmp_err(E_ILLEGAL_ARG); return; }
        s_cmp_app = true; s_cmp_iter = -1;
        uint8_t f[CMP_FRAME_MAX]; int i = 0;
        hx_radio_cfg_t rc; hx_radio_get(&rc);
        f[i++] = R_SELF_INFO; f[i++] = ADV_TYPE_CHAT; f[i++] = (uint8_t)rc.tx; f[i++] = HX_TX_MAX;
        memcpy(f + i, s_mesh->self_id.pub_key, PUB_KEY_SIZE); i += PUB_KEY_SIZE;
        xSemaphoreTake(s_lock, portMAX_DELAY); bool hp = s_have_pos && hx_get_share_pos(); double la = s_lat, lo = s_lon; xSemaphoreGive(s_lock);
        int32_t lat = hp ? (int32_t)(la * 1e6) : 0, lon = hp ? (int32_t)(lo * 1e6) : 0;   // position only if the owner shares it
        memcpy(f + i, &lat, 4); i += 4; memcpy(f + i, &lon, 4); i += 4;
        f[i++] = 0; f[i++] = hp ? 1 : 0; f[i++] = 0; f[i++] = 0;              // multi-acks, advert location, telemetry, manual add
        uint32_t fq = (uint32_t)(rc.freq * 1000 + 0.5f), bw = (uint32_t)(rc.bw * 1000 + 0.5f);
        memcpy(f + i, &fq, 4); i += 4; memcpy(f + i, &bw, 4); i += 4;
        f[i++] = rc.sf; f[i++] = rc.cr;
        int t = (int)strnlen(s_mesh->node_name, 31); memcpy(f + i, s_mesh->node_name, (size_t)t); i += t;
        cmp_write(f, (size_t)i);
        return; }
    case CMP_GET_CONTACTS: {
        if (s_cmp_iter >= 0) { cmp_err(E_BAD_STATE); return; }
        s_cmp_since = 0; if (len >= 5) memcpy(&s_cmp_since, c + 1, 4);
        uint8_t f[5]; f[0] = R_CONTACTS_START; uint32_t n = (uint32_t)s_mesh->getNumContacts(); memcpy(f + 1, &n, 4);
        cmp_write(f, 5);
        s_cmp_iter = MAX_ANON_CONTACTS;                                         // streamed a few per loop (cmp_poll)
        return; }
    case CMP_SEND_TXT: {
        if (len < 14) { cmp_err(E_ILLEGAL_ARG); return; }
        uint8_t type = c[1];
        if (type != TXT_TYPE_PLAIN) { cmp_err(E_UNSUPPORTED); return; }
        // [1] type, [2] attempt, [3..6] app timestamp (not used: the node's clock stamps it), [7..12] key prefix, text
        int t = len - 13; if (t > HX_TEXT_MAX - 1) t = HX_TEXT_MAX - 1;
        memcpy(text, c + 13, (size_t)t); text[t] = 0;
        char clean[HX_TEXT_MAX]; clean_text(clean, sizeof clean, text);
        if (!s_mesh->lookupContactByPubKey(c + 7, 6)) { cmp_err(E_NOT_FOUND); return; }
        if (!clean[0] || !chat_take()) { cmp_err(E_TABLE_FULL); return; }   // limiter: 1 s apart, 10 a minute
        send_dm_msg(c + 7, clean, c[2] > 3 ? 3 : c[2], 0);                     // shows on the screen too
        if (s_dm_last_r == MSG_SEND_FAILED) { cmp_err(E_TABLE_FULL); return; }
        s_cmp_acks[s_cmp_ack_i].ack = s_dm_last_ack; s_cmp_acks[s_cmp_ack_i].sent_ms = ms_now(); s_cmp_ack_i = (s_cmp_ack_i + 1) % 8;
        uint8_t f[10]; f[0] = R_SENT; f[1] = s_dm_last_r == MSG_SEND_SENT_FLOOD ? 1 : 0;
        memcpy(f + 2, &s_dm_last_ack, 4); memcpy(f + 6, &s_dm_last_est, 4);
        cmp_write(f, 10);
        return; }
    case CMP_SEND_CHAN: {
        if (len < 7) { cmp_err(E_ILLEGAL_ARG); return; }
        if (c[1] != TXT_TYPE_PLAIN) { cmp_err(E_UNSUPPORTED); return; }
        int t = len - 7; if (t > HX_TEXT_MAX - 1) t = HX_TEXT_MAX - 1;
        memcpy(text, c + 7, (size_t)t); text[t] = 0;
        char clean[HX_TEXT_MAX]; clean_text(clean, sizeof clean, text);
        ChannelDetails d;
        if (!s_mesh->getChannel(c[2], d) || !d.name[0]) { cmp_err(E_NOT_FOUND); return; }
        if (!clean[0] || !chat_take()) { cmp_err(E_TABLE_FULL); return; }
        send_chan_msg(c[2], clean, 0, 0);
        cmp_ok();
        return; }
    case CMP_SYNC_NEXT: {
        if (s_cmp_qn) { cmp_f_t *q = &s_cmp_q[s_cmp_qh]; cmp_write(q->b, q->len); s_cmp_qh = (s_cmp_qh + 1) % CMP_QUEUE; s_cmp_qn--; }
        else { uint8_t b = R_NO_MORE; cmp_write(&b, 1); }
        return; }
    case CMP_GET_TIME: {
        uint8_t f[5]; f[0] = R_TIME; uint32_t now = s_rtc.getCurrentTime(); memcpy(f + 1, &now, 4); cmp_write(f, 5);
        return; }
    case CMP_SET_TIME: {
        if (len < 5) { cmp_err(E_ILLEGAL_ARG); return; }
        uint32_t t; memcpy(&t, c + 1, 4);
        if (!time_plausible(t)) { cmp_err(E_ILLEGAL_ARG); return; }
        hx_node_set_time_ntp(t);                                                // same checks as internet time (GPS wins)
        cmp_ok();
        return; }
    case CMP_SELF_ADVERT: {
        bool flood = len >= 2 && c[1] == 1;
        if (!s_mesh->node_name[0] || advert_wait(flood)) { cmp_err(E_BAD_STATE); return; }   // unnamed, or too soon
        cmd_t a = {}; a.op = C_ADVERT; a.flag = flood; handle(a);
        cmp_ok();
        return; }
    case CMP_SET_NAME: {
        if (len < 3) { cmp_err(E_ILLEGAL_ARG); return; }
        int t = len - 1; if (t > HX_NAME_MAX - 1) t = HX_NAME_MAX - 1;
        memcpy(text, c + 1, (size_t)t); text[t] = 0;
        char clean[HX_NAME_MAX]; clean_text(clean, sizeof clean, text);
        if (strlen(clean) < 2) { cmp_err(E_ILLEGAL_ARG); return; }
        s_mesh->setName(clean);
        cmp_ok();
        return; }
    case CMP_GET_CHANNEL: {
        if (len < 2) { cmp_err(E_ILLEGAL_ARG); return; }
        ChannelDetails d;
        if (!s_mesh->getChannel(c[1], d)) { cmp_err(E_NOT_FOUND); return; }
        uint8_t f[2 + 32 + 16]; f[0] = R_CHANNEL_INFO; f[1] = c[1];
        memset(f + 2, 0, 32); memcpy(f + 2, d.name, strnlen(d.name, 31));
        memcpy(f + 34, d.channel.secret, 16);
        cmp_write(f, sizeof f);
        return; }
    case CMP_SET_CHANNEL: {
        if (len < 2 + 32 + 16 || len >= 2 + 32 + 32) { cmp_err(len >= 2 + 32 + 32 ? E_UNSUPPORTED : E_ILLEGAL_ARG); return; }
        ChannelDetails d; memset(&d, 0, sizeof d);
        memcpy(d.name, c + 2, 31); d.name[31] = 0;
        char clean[32]; clean_text(clean, sizeof clean, d.name); strlcpy(d.name, clean, sizeof d.name);
        memcpy(d.channel.secret, c + 34, 16);
        if (!s_mesh->setChannel(c[1], d)) { cmp_err(E_NOT_FOUND); return; }
        s_mesh->channels_dirty = true; bump_contacts();
        cmp_ok();
        return; }
    case CMP_BATT: {
        uint8_t f[11]; f[0] = R_BATT; uint16_t mv = 0; uint32_t used = 0, total = 0;
        memcpy(f + 1, &mv, 2); memcpy(f + 3, &used, 4); memcpy(f + 7, &total, 4);
        cmp_write(f, 11);
        return; }
    case CMP_SET_RADIO: {
        if (len < 11) { cmp_err(E_ILLEGAL_ARG); return; }
        uint32_t fq, bw; memcpy(&fq, c + 1, 4); memcpy(&bw, c + 5, 4);
        if (len > 11 && c[11]) { cmp_err(E_ILLEGAL_ARG); return; }              // repeat mode: the Console doesn't repeat
        hx_radio_cfg_t rc; hx_radio_get(&rc);
        rc.freq = fq / 1000.0f; rc.bw = bw / 1000.0f; rc.sf = c[9]; rc.cr = c[10];
        int m = hx_radio_match(rc.freq, rc.bw, rc.sf);
        rc.preset = m >= 0 ? (uint8_t)m : HX_PRESET_CUSTOM;
        if (m >= 0) rc.band = HX_PRESETS[m].band;                               // a custom value keeps the band in use
        char err[96];
        if (!hx_radio_set(&rc, err, sizeof err)) { ESP_LOGW(TAG, "companion radio change refused: %s", err); cmp_err(E_ILLEGAL_ARG); return; }
        cmp_ok();
        return; }
    case CMP_SET_TX: {
        if (len < 2) { cmp_err(E_ILLEGAL_ARG); return; }
        hx_radio_cfg_t rc; hx_radio_get(&rc); rc.tx = (int8_t)c[1];
        char err[96];
        if (!hx_radio_set(&rc, err, sizeof err)) { cmp_err(E_ILLEGAL_ARG); return; }
        cmp_ok();
        return; }
    default:
        cmp_err(E_UNSUPPORTED);                                                 // keys, contacts edits, logins: not over this port
    }
}
// mesh task, every loop: a few commands, then a few contacts of a running GET_CONTACTS (the UART TX buffer paces it)
static void cmp_poll(void) {
    if (!s_cmp_in) return;
    cmp_f_t f;
    for (int k = 0; k < 4 && xQueueReceive(s_cmp_in, &f, 0) == pdTRUE; k++) {
        if (!s_cmp_on || !f.len) continue;
        cmp_handle(f.b, f.len);
    }
    if (s_cmp_iter < 0 || !s_cmp_on) return;
    for (int k = 0; k < 4; k++) {
        size_t freeb = 0; uart_get_tx_buffer_free_size(CMP_UART, &freeb);
        if (freeb < CMP_FRAME_MAX + 3) return;                                  // next loop
        ContactInfo ci; bool sent = false;
        while (!sent && s_cmp_iter < s_mesh->getTotalContactSlots()) {
            if (s_mesh->getContactByIdx((uint32_t)s_cmp_iter++, ci) && ci.lastmod > s_cmp_since) { cmp_contact_frame(R_CONTACT, ci); sent = true; }
        }
        if (!sent) {
            uint8_t e[5]; e[0] = R_END_CONTACTS; uint32_t most = s_rtc.getCurrentTime(); memcpy(e + 1, &most, 4); cmp_write(e, 5);
            s_cmp_iter = -1; return;
        }
    }
}
static void cmp_start(void) {
    s_cmp_in = xQueueCreate(4, sizeof(cmp_f_t));
    nvs_handle_t h; uint8_t v = 0;
    if (nvs_open("hxnode", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, "cmp", &v); nvs_close(h); }
    xTaskCreate(cmp_reader, "cmp_rx", 3072, NULL, 4, NULL);
    if (v == 1) cmp_open(true);
}
// ---- UI side (any task): the switch posts to the mesh task ----
#define C_CMP 0x45
extern "C" void hx_companion_enable(bool on) {
    nvs_handle_t h;
    if (nvs_open("hxnode", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, "cmp", on ? 1 : 0); nvs_commit(h); nvs_close(h); }
    cmd_t c = {}; c.op = C_CMP; c.flag = on; post(c);
}
extern "C" void hx_companion_status(hx_cmp_status_t *o) {
    o->on = s_cmp_on; o->app = s_cmp_app; o->rx = s_cmp_rx_frames; o->tx = s_cmp_tx_frames;
}
// ==== [/CMP] ====
