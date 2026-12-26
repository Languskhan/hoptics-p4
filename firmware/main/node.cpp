// Hoptics P4 node engine. MeshCore BaseChatMesh on core 1; NVS persistence; command queue from the UI.
// Security: every byte from the air is parsed by MeshCore (signatures verified before a contact is trusted);
// everything this file copies out is length-bounded, and text is sanitised before the UI sees it.
//
// ---- Every transmit path, its limit, and where the limit is enforced ----
// All user sends reach the radio only through the command queue (post() -> handle() on the mesh task), so each
// limit below is checked on the mesh task whatever the UI did; the UI only mirrors them to say "wait N s".
//   Path                          Started by                       Limit (mesh task)                        Where
//   Flood advert                  Radio page "Advert", or the      none for 60 s after it                   handle() C_ADVERT
//                                 companion app (CMP_SELF_ADVERT)
//   Zero-hop advert               Radio page "Zero-hop", or app    none for 10 s after it                   handle() C_ADVERT
//                                 (the wait after either advert covers both kinds, as in Hoptics Scope)
//   Channel message               Chat send                        chat limiter: 1 s apart, 10 per minute   chat_take()
//   Direct message                Chat send                        chat limiter (shared with the above)     chat_take()
//   Resend (channel or DM)        Chat long-press menu             per message 1 per 10 s, not while a DM   do_resend()
//                                                                  awaits its ACK; plus the chat limiter
//   Path reset (resend option)    Chat long-press menu             sends nothing itself (next DM floods)    do_resend()
//   Trace (path or contact)       Reach/Fleet "Trace", field test  1 per 15 s, one in flight (5-90 s wait)  do_trace()
//   Discover ("who hears me")     Radio "Nearby", field test       1 per 60 s (zero hop)                    do_discover()
//   Repeater stats login+status   Fleet drawer "Repeater stats"    1 per 30 s, same repeater 1 per 60 s,    repstat.cpp start()
//                                                                  20 per hour; status only after a login
//   Field test session            Field test "Start test"          the trace/discover limits above, plus    fieldtest.cpp ping(),
//                                                                  1 % airtime per 10 min; repeats at its   then do_trace() /
//                                                                  interval only until Stop or its time     do_discover()
//                                                                  limit (5 min - 4 h)
// Automatic protocol replies (MeshCore, in answer to a packet addressed to us; no user action, none repeat):
//   ACK / path return for a DM we received (one per new packet: MeshCore's seen table drops repeats)
//   reciprocal path return for a flood PATH from a contact; return-path retry (direct, 3 s) when a contact we have a
//   direct route to still answers by flood. Each needs a packet MAC'd with a contact's key, so it costs the sender
//   at least the airtime it causes.
// Never sent: forwarding (allowPacketForward = false), CLI replies (reply left empty), request replies (0 bytes),
// keep-alives (startConnection is never called), automatic DM retries (BaseChatMesh has none; dm_timeouts() only
// marks a DM failed; any retry is a user resend through the chat limiter).
// Backstop for everything: MeshCore's Dispatcher airtime budget (getAirtimeBudgetFactor 1.0 = at most 50 % duty).
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_random.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include <time.h>

#include <RadioLib.h>
#include <Mesh.h>
#include <helpers/BaseChatMesh.h>
#include <helpers/ArduinoHelpers.h>
#include <helpers/StaticPoolPacketManager.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include <helpers/TxtDataHelpers.h>
#include <SHA256.h>

#include "board.h"
#include "node.h"
#include "tm.h"
#include "mqtt_obs.h"
#include "repstat.h"   // [R]
#include "fieldtest.h"   // [FT]
#include <sys/time.h>
#include "node_util.h"   // clean_text, chat send limiter (pure: host-tested)
#include "radio_presets.h"   // presets + checks (pure: host-tested)
#include "block_fmt.h"   // blocked senders (pure: host-tested)
#include "reach.h"       // [RX] sent log contract
#include "reach_calc.h"  // [RX] sent log ring, labels (pure: host-tested)

static const char *TAG = "NODE";

// Radio settings: a preset from radio_presets.h (default SMF, as before presets) or checked custom values, saved in
// NVS "hxnode"/"radio". The mesh task owns the radio; the UI asks for a change with hx_radio_set().
static hx_radio_cfg_t s_rcfg;                       // in use (mesh task writes; copies taken under s_lock)
static volatile uint8_t s_path_hash = 2;            // bytes per hop in our flood paths (read on the mesh task)
#define PUBLIC_GROUP_PSK "izOH6cXN6mrJ5e26oRXNcg=="

// MeshCore companion timing (examples/companion_radio)
#define SEND_TIMEOUT_BASE_MILLIS 500
#define FLOOD_SEND_TIMEOUT_FACTOR 16.0f
#define DIRECT_SEND_PERHOP_FACTOR 6.0f
#define DIRECT_SEND_PERHOP_EXTRA_MILLIS 250

// ---------------- RadioLib HAL on ESP-IDF (same as Hoptics Bench, verified on this board) ----------------
static void (*s_isr_cb)(void) = nullptr;
static void IRAM_ATTR isr_tramp(void *) { if (s_isr_cb) s_isr_cb(); }

class P4Hal : public RadioLibHal {
public:
    P4Hal() : RadioLibHal(GPIO_MODE_INPUT, GPIO_MODE_OUTPUT, 0, 1, GPIO_INTR_POSEDGE, GPIO_INTR_NEGEDGE) {}
    void init() override { spiBegin(); }
    void term() override { spiEnd(); }
    void pinMode(uint32_t pin, uint32_t mode) override {
        if (pin == RADIOLIB_NC) return;
        gpio_config_t c = {}; c.pin_bit_mask = 1ULL << pin; c.mode = (gpio_mode_t)mode; gpio_config(&c);
    }
    void digitalWrite(uint32_t pin, uint32_t v) override { if (pin != RADIOLIB_NC) gpio_set_level((gpio_num_t)pin, v); }
    uint32_t digitalRead(uint32_t pin) override { return pin == RADIOLIB_NC ? 0 : gpio_get_level((gpio_num_t)pin); }
    void attachInterrupt(uint32_t pin, void (*cb)(void), uint32_t mode) override {
        if (pin == RADIOLIB_NC) return;
        s_isr_cb = cb;
        esp_log_level_t lv = esp_log_level_get("gpio");
        esp_log_level_set("gpio", ESP_LOG_NONE);          // ESP-Hosted already installed it; that is fine
        esp_err_t e = gpio_install_isr_service(0);
        esp_log_level_set("gpio", lv);
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return;
        gpio_set_intr_type((gpio_num_t)pin, (gpio_int_type_t)(mode & 0x7));
        gpio_isr_handler_add((gpio_num_t)pin, isr_tramp, nullptr);
        gpio_intr_enable((gpio_num_t)pin);
    }
    void detachInterrupt(uint32_t pin) override {
        if (pin == RADIOLIB_NC) return;
        gpio_isr_handler_remove((gpio_num_t)pin);
        gpio_set_intr_type((gpio_num_t)pin, GPIO_INTR_DISABLE);
    }
    void delay(RadioLibTime_t ms) override { vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); }
    void delayMicroseconds(RadioLibTime_t us) override { esp_rom_delay_us(us); }
    RadioLibTime_t millis() override { return (RadioLibTime_t)(esp_timer_get_time() / 1000ULL); }
    RadioLibTime_t micros() override { return (RadioLibTime_t)esp_timer_get_time(); }
    long pulseIn(uint32_t pin, uint32_t state, RadioLibTime_t timeout) override {
        RadioLibTime_t t0 = micros();
        while (digitalRead(pin) == state) if (micros() - t0 > timeout) return 0;
        return micros() - t0;
    }
    void spiBegin() override {
        if (dev) return;
        spi_bus_config_t b = {};
        b.mosi_io_num = HX_PIN_LORA_MOSI; b.miso_io_num = HX_PIN_LORA_MISO; b.sclk_io_num = HX_PIN_LORA_SCK;
        b.quadwp_io_num = -1; b.quadhd_io_num = -1; b.max_transfer_sz = 512;
        ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &b, SPI_DMA_CH_AUTO));
        spi_device_interface_config_t d = {};
        d.clock_speed_hz = 8 * 1000 * 1000; d.mode = 0; d.spics_io_num = -1; d.queue_size = 1;
        ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &d, &dev));
    }
    void spiBeginTransaction() override {}
    void spiTransfer(uint8_t *out, size_t len, uint8_t *in) override {
        spi_transaction_t t = {};
        t.length = len * 8; t.tx_buffer = out; t.rx_buffer = in; t.rxlength = in ? len * 8 : 0;
        spi_device_polling_transmit(dev, &t);
    }
    void spiEndTransaction() override {}
    void spiEnd() override {
        if (!dev) return;
        spi_bus_remove_device(dev); dev = nullptr; spi_bus_free(SPI2_HOST);
    }
private:
    spi_device_handle_t dev = nullptr;
};

class HxBoard : public mesh::MainBoard {
public:
    uint16_t getBattMilliVolts() override { return 0; }              // battery via STC8: protocol unknown yet
    const char *getManufacturerName() const override { return "Elecrow CrowPanel 10.1 (Hoptics P4)"; }
    void reboot() override { esp_restart(); }
    uint8_t getStartupReason() const override { return 0; }
};

// ---------------- byte stream over a fixed buffer (identity load/save) ----------------
class MemStream : public Stream {
public:
    MemStream(uint8_t *b, size_t cap, size_t len) : buf(b), cap(cap), len(len) {}
    size_t write(uint8_t c) override { if (len >= cap) return 0; buf[len++] = c; return 1; }
    int available() override { return (int)(len - pos); }
    int read() override { return pos < len ? buf[pos++] : -1; }
    int peek() override { return pos < len ? buf[pos] : -1; }
    size_t used() const { return len; }
private:
    uint8_t *buf; size_t cap, len, pos = 0;
};

// ---------------- shared state for the UI ----------------
static SemaphoreHandle_t s_lock;
// Blocked senders (block_fmt.h), under s_lock. Their messages are dropped before they reach the history, so no line,
// chime, web page entry or notice. The Chasqui team channel is exempt (a teammate's NEED HELP must always arrive):
// the UI tells us its slot. The companion app still gets everything: it has its own block list.
static hx_block_list_t s_block;
static volatile int s_block_exempt = -1;
static hx_status_t s_st;
EXT_RAM_BSS_ATTR static hx_msg_t s_msgs[HX_MSG_HIST]; static uint32_t s_msg_next_id = 1; static int s_msg_head = 0, s_msg_count = 0;
EXT_RAM_BSS_ATTR static hx_pkt_t s_pkts[HX_PKT_HIST]; static int s_pkt_head = 0, s_pkt_count = 0;   // [B] PSRAM: entries carry paths now
static uint8_t s_watch[HX_WATCH_MAX][6]; static uint32_t s_watch_seen[HX_WATCH_MAX]; static int s_watch_n;   // under s_lock
static uint32_t s_changes = 0;                        // bumped atomically, read by the UI
static inline void bump(void) { __atomic_add_fetch(&s_changes, 1, __ATOMIC_RELAXED); }
// Narrower versions so the UI only rebuilds a list when that list changed (not on every packet heard)
static uint32_t s_ver_msgs = 0, s_ver_contacts = 0;
static inline void bump_msgs(void) { __atomic_add_fetch(&s_ver_msgs, 1, __ATOMIC_RELAXED); bump(); }
static inline void bump_contacts(void) { __atomic_add_fetch(&s_ver_contacts, 1, __ATOMIC_RELAXED); bump(); }

// ==== [C] heard history: which hours of the last 24 a contact was heard ====
// One entry per contact (up to HX_CONTACTS_MAX, PSRAM), sorted by key prefix so lookups are a binary search.
// Owned by the mesh task alone (written from logPkt / onDiscoveredContact, read by hx_contacts_refresh), so it needs
// no lock of its own; the UI only sees the copy in the contacts snapshot, which is taken under s_lock.
// Only recorded once the clock is set (an hour index from a wrong clock would be meaningless).
typedef struct { uint8_t pub[6]; uint8_t relays, pad; uint32_t hour, bits; } hh_t;
EXT_RAM_BSS_ATTR static hh_t s_hh[HX_CONTACTS_MAX]; static int s_hh_n;
static int hh_lower(const uint8_t *key, int klen) {               // first entry whose prefix is >= key
    int lo = 0, hi = s_hh_n;
    while (lo < hi) { int m = (lo + hi) / 2; if (memcmp(s_hh[m].pub, key, klen) < 0) lo = m + 1; else hi = m; }
    return lo;
}
static hh_t *hh_get(const uint8_t pub[6], bool create) {
    int i = hh_lower(pub, 6);
    if (i < s_hh_n && !memcmp(s_hh[i].pub, pub, 6)) return &s_hh[i];
    if (!create) return NULL;
    if (s_hh_n >= HX_CONTACTS_MAX) {                               // full: drop the entry heard longest ago
        int old = 0;
        for (int k = 1; k < s_hh_n; k++) if (s_hh[k].hour < s_hh[old].hour) old = k;
        memmove(&s_hh[old], &s_hh[old + 1], (size_t)(s_hh_n - old - 1) * sizeof(hh_t)); s_hh_n--;
        i = hh_lower(pub, 6);
    }
    memmove(&s_hh[i + 1], &s_hh[i], (size_t)(s_hh_n - i) * sizeof(hh_t)); s_hh_n++;
    memset(&s_hh[i], 0, sizeof(hh_t)); memcpy(s_hh[i].pub, pub, 6);
    return &s_hh[i];
}
static void hh_mark(hh_t *e, uint32_t now) {
    uint32_t h = now / 3600u;
    if (h >= e->hour) { e->bits = hx_heard_shift(e->bits, e->hour, h) | 1u; e->hour = h; }
    else if (e->hour - h < 24) e->bits |= 1u << (e->hour - h);
}
// A flood packet's path lists the repeaters that relayed it. Match each 2- or 3-byte hop hash against repeaters
// and rooms (1-byte hashes match too many nodes). Direct packets are skipped: their path is the route still ahead.
static void hh_mark_relays(const uint8_t *path, int hops, int hsz, uint32_t now) {
    if (hsz < 2 || hsz > 3 || hops <= 0 || hops * hsz > MAX_PATH_SIZE) return;
    for (int h = 0; h < hops; h++) {
        const uint8_t *hh = path + h * hsz;
        for (int i = hh_lower(hh, hsz); i < s_hh_n && !memcmp(s_hh[i].pub, hh, hsz); i++) if (s_hh[i].relays) hh_mark(&s_hh[i], now);
    }
}
// ==== [/C] ====

// base64 for 16/32-byte channel keys (MeshCore's addChannel takes base64). Output is NUL-terminated.
static void b64(const uint8_t *in, size_t n, char *out, size_t cap) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n && o + 5 <= cap; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = T[v >> 18 & 63]; out[o++] = T[v >> 12 & 63];
        out[o++] = i + 1 < n ? T[v >> 6 & 63] : '='; out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = 0;
}

static hx_msg_t *msg_push_locked(void) {
    hx_msg_t *m = &s_msgs[s_msg_head];
    memset(m, 0, sizeof *m);
    m->id = s_msg_next_id++;
    s_msg_head = (s_msg_head + 1) % HX_MSG_HIST;
    if (s_msg_count < HX_MSG_HIST) s_msg_count++;
    return m;
}
// ==== [B] message lookup ====
static uint32_t ms_now(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static hx_msg_t *msg_find_locked(uint32_t id) {
    for (int k = 0; id && k < s_msg_count; k++) {                   // newest first
        hx_msg_t *m = &s_msgs[(s_msg_head - 1 - k + HX_MSG_HIST) % HX_MSG_HIST];
        if (m->id == id) return m;
        if (m->id < id) break;                                       // ids only grow
    }
    return NULL;
}
static hx_trace_t s_tr;                  // under s_lock
static hx_disc_res_t s_dc;               // under s_lock
static uint32_t s_ver_heard = 0;         // heard-by changes only (bursty): the UI patches them in place
static inline void bump_heard(void) { __atomic_add_fetch(&s_ver_heard, 1, __ATOMIC_RELAXED); bump(); }
// [RX] Reach sent log: every packet this console transmits, newest kept (under s_lock; the mesh task writes)
EXT_RAM_BSS_ATTR static rx_sent_ring_t s_sent;
static uint32_t s_ver_sent = 0;
static inline void bump_sent(void) { __atomic_add_fetch(&s_ver_sent, 1, __ATOMIC_RELAXED); bump(); }
// ==== [/B] ====

// ---------------- the mesh ----------------
// [CMP] companion port hooks (companion.inc, included below)
static void cmp_on_dm(const ContactInfo &from, mesh::Packet *pkt, uint32_t ts, const char *text);
static void cmp_on_chan(int idx, mesh::Packet *pkt, uint32_t ts, const char *text);
static void cmp_on_ack(const uint8_t *data);
static void cmp_on_advert(const ContactInfo &c, bool is_new);
static void cmp_on_path(const ContactInfo &c);
class HxMesh : public BaseChatMesh {
public:
    HxMesh(mesh::Radio &radio, mesh::MillisecondClock &ms, mesh::RNG &rng, mesh::RTCClock &rtc,
           mesh::PacketManager &mgr, mesh::MeshTables &tables)
        : BaseChatMesh(radio, ms, rng, rtc, mgr, tables) {}

    char node_name[HX_NAME_MAX] = "";
    bool contacts_dirty = false, channels_dirty = false;

    void beginNode() {
        BaseChatMesh::begin();
        if (!loadIdentity()) {
            int tries = 0;
            do { self_id = mesh::LocalIdentity(getRNG()); }
            while (++tries < 10 && (self_id.pub_key[0] == 0x00 || self_id.pub_key[0] == 0xFF));   // reserved hashes
            saveIdentity();
        }
        loadName();
        loadContacts();
        if (!loadChannels()) { addChannel("Public", PUBLIC_GROUP_PSK); addHashtag("#test"); saveChannels(); }
    }

    // ---- NVS persistence (namespace "hx") ----
    bool loadIdentity() {
        nvs_handle_t h; if (nvs_open("hx", NVS_READONLY, &h) != ESP_OK) return false;
        uint8_t b[160]; size_t n = sizeof b;
        bool ok = nvs_get_blob(h, "id", b, &n) == ESP_OK && n <= sizeof b;
        nvs_close(h);
        if (!ok) return false;
        MemStream ms(b, sizeof b, n);
        return self_id.readFrom(ms);
    }
    void saveIdentity() { saveIdentity(self_id); }
    // A new key pair whose 2-byte path code no known contact uses (and, when one turns up in a few tries, no shared 1-byte
    // code either), saved for the next start. The running node keeps its old one; the screen restarts once this says saved.
    bool newIdentity() {
        mesh::LocalIdentity best; int bc = 1 << 20;
        for (int i = 0; i < 64 && bc && (i < 8 || bc >= 1000); i++) {
            mesh::LocalIdentity k(getRNG());
            if (k.pub_key[0] == 0x00 || k.pub_key[0] == 0xFF || !memcmp(k.pub_key, self_id.pub_key, 2)) continue;   // reserved, or the same code again
            int c = 0; ContactsIterator it = startContactsIterator(); ContactInfo ci;
            while (it.hasNext(this, ci)) if (ci.id.pub_key[0] == k.pub_key[0]) c += ci.id.pub_key[1] == k.pub_key[1] ? 1000 : 1;
            if (c < bc) { bc = c; best = k; }
            vTaskDelay(1);                                               // key maths is slow: let other tasks in
        }
        return bc < (1 << 20) && saveIdentity(best);
    }
    bool saveIdentity(mesh::LocalIdentity &id) {
        uint8_t b[160]; MemStream ms(b, sizeof b, 0);
        if (!id.writeTo(ms)) return false;
        nvs_handle_t h; bool ok = false;
        if (nvs_open("hx", NVS_READWRITE, &h) == ESP_OK) { ok = nvs_set_blob(h, "id", b, ms.used()) == ESP_OK && nvs_commit(h) == ESP_OK; nvs_close(h); }
        memset(b, 0, sizeof b);
        return ok;
    }
    void loadName() {
        nvs_handle_t h; size_t n = sizeof node_name;
        if (nvs_open("hx", NVS_READONLY, &h) == ESP_OK) {
            if (nvs_get_str(h, "name", node_name, &n) != ESP_OK) node_name[0] = 0;
            nvs_close(h);
        }
        node_name[sizeof node_name - 1] = 0;
        char tmp[HX_NAME_MAX]; clean_text(tmp, sizeof tmp, node_name); memcpy(node_name, tmp, sizeof tmp);   // valid UTF-8, no controls
    }
    void setName(const char *name) {
        char tmp[HX_NAME_MAX]; clean_text(tmp, sizeof tmp, name);
        if (!tmp[0]) return;
        memcpy(node_name, tmp, sizeof tmp);
        nvs_handle_t h; if (nvs_open("hx", NVS_READWRITE, &h) != ESP_OK) return;
        nvs_set_str(h, "name", node_name); nvs_commit(h); nvs_close(h);
    }

    // contacts: version byte + fixed records (no secrets stored: shared secrets are recomputed)
    struct __attribute__((packed)) CRec {
        uint8_t pub[PUB_KEY_SIZE]; char name[32]; uint8_t type, flags, out_path_len;
        uint8_t out_path[MAX_PATH_SIZE]; uint32_t last_adv, lastmod; int32_t lat, lon; uint32_t sync_since;
    };
    void saveContacts() {
        int n = getNumContacts(); if (n < 0) n = 0;
        size_t sz = 1 + (size_t)n * sizeof(CRec);
        uint8_t *b = (uint8_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
        if (!b) return;
        b[0] = 1; size_t o = 1; ContactInfo c;
        for (int i = MAX_ANON_CONTACTS; i < getTotalContactSlots() && o + sizeof(CRec) <= sz; i++) {
            if (!getContactByIdx(i, c)) continue;
            CRec r = {}; memcpy(r.pub, c.id.pub_key, PUB_KEY_SIZE); memcpy(r.name, c.name, 32); r.name[31] = 0;
            r.type = c.type; r.flags = c.flags; r.out_path_len = c.out_path_len; memcpy(r.out_path, c.out_path, MAX_PATH_SIZE);
            r.last_adv = c.last_advert_timestamp; r.lastmod = c.lastmod; r.lat = c.gps_lat; r.lon = c.gps_lon; r.sync_since = c.sync_since;
            memcpy(b + o, &r, sizeof r); o += sizeof r;
        }
        nvs_handle_t h;
        if (nvs_open("hx", NVS_READWRITE, &h) == ESP_OK) { nvs_set_blob(h, "contacts", b, o); nvs_commit(h); nvs_close(h); }
        heap_caps_free(b);
        contacts_dirty = false;
    }
    void loadContacts() {
        nvs_handle_t h; if (nvs_open("hx", NVS_READONLY, &h) != ESP_OK) return;
        size_t n = 0;
        if (nvs_get_blob(h, "contacts", NULL, &n) != ESP_OK || n < 1 || n > 1 + (size_t)MAX_CONTACTS * sizeof(CRec)) { nvs_close(h); return; }
        uint8_t *b = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
        if (b && nvs_get_blob(h, "contacts", b, &n) == ESP_OK && b[0] == 1) {
            for (size_t o = 1; o + sizeof(CRec) <= n; o += sizeof(CRec)) {
                CRec r; memcpy(&r, b + o, sizeof r);
                ContactInfo c{};
                c.id = mesh::Identity(r.pub); memcpy(c.name, r.name, 32); c.name[31] = 0;
                c.type = r.type; c.flags = r.flags;
                c.out_path_len = r.out_path_len; memcpy(c.out_path, r.out_path, MAX_PATH_SIZE);
                c.last_advert_timestamp = r.last_adv; c.lastmod = r.lastmod; c.gps_lat = r.lat; c.gps_lon = r.lon; c.sync_since = r.sync_since;
                c.shared_secret_valid = false;
                if (!addContact(c)) break;
            }
        }
        heap_caps_free(b); nvs_close(h);
    }
    struct __attribute__((packed)) ChRec { char name[32]; uint8_t secret[32]; };
    bool dropped(const char *nm) { for (int i = 0; i < 4; i++) if (drop[i][0] && !strcmp(drop[i], nm)) return true; return false; }
    void saveChannels() {
        ChRec recs[HX_UI_CHANNELS]; int n = 0; ChannelDetails d;
        for (int i = 0; i < MAX_GROUP_CHANNELS && n < HX_UI_CHANNELS; i++)
            if (getChannel(i, d) && d.name[0] && !dropped(d.name)) { memcpy(recs[n].name, d.name, 32); recs[n].name[31] = 0; memcpy(recs[n].secret, d.channel.secret, 32); n++; }
        nvs_handle_t h; if (nvs_open("hx", NVS_READWRITE, &h) != ESP_OK) return;
        nvs_set_blob(h, "chans", recs, n * sizeof(ChRec)); nvs_commit(h); nvs_close(h);
        memset(recs, 0, sizeof recs);
        channels_dirty = false;
    }
    bool loadChannels() {
        ChRec recs[HX_UI_CHANNELS]; size_t n = sizeof recs;
        nvs_handle_t h; if (nvs_open("hx", NVS_READONLY, &h) != ESP_OK) return false;
        bool ok = nvs_get_blob(h, "chans", recs, &n) == ESP_OK && n > 0 && n % sizeof(ChRec) == 0;
        nvs_close(h);
        if (!ok) return false;
        for (size_t i = 0; i < n / sizeof(ChRec); i++) {
            recs[i].name[31] = 0;
            bool k256 = false; for (int b = 16; b < 32; b++) if (recs[i].secret[b]) k256 = true;
            char k[48]; b64(recs[i].secret, k256 ? 32 : 16, k, sizeof k);
            addChannel(recs[i].name, k);
        }
        memset(recs, 0, sizeof recs);
        return true;
    }
    bool addHashtag(const char *tag) {
        char name[32]; clean_text(name, sizeof name, tag);
        if (name[0] != '#' || strlen(name) < 2) return false;
        for (char *p = name; *p; p++) if (*p >= 'A' && *p <= 'Z') *p = *p - 'A' + 'a';   // MeshCore apps use lower case
        ChannelDetails d;
        for (int i = 0; i < MAX_GROUP_CHANNELS; i++) if (getChannel(i, d) && !strcmp(d.name, name)) return true;
        uint8_t h[32]; SHA256 sha; sha.update(name, strlen(name)); sha.finalize(h, sizeof h);
        char k[32]; b64(h, 16, k, sizeof k);
        bool ok = addChannel(name, k) != NULL;
        memset(h, 0, sizeof h);
        channels_dirty |= ok;
        return ok;
    }

    // a private channel with its own random key (Chasqui team): replaces the key if the name exists
    bool addPrivate(const char *nm, const uint8_t key[16]) {
        char name[32]; clean_text(name, sizeof name, nm);
        if (!name[0] || name[0] == '#') return false;
        ChannelDetails d; char k[32]; b64(key, 16, k, sizeof k);
        for (int i = 0; i < 4; i++) if (!strcmp(drop[i], name)) drop[i][0] = 0;     // joined again before the restart
        int slot = -1;                                         // same name: replace its key in place
        for (int i = 0; i < MAX_GROUP_CHANNELS && slot < 0; i++) if (getChannel(i, d) && !strcmp(d.name, name)) slot = i;
        if (slot >= 0) {
            ChannelDetails n = {}; StrHelper::strncpy(n.name, name, sizeof n.name); memcpy(n.channel.secret, key, 16);
            mesh::Utils::sha256(n.channel.hash, sizeof n.channel.hash, n.channel.secret, 16);
            bool ok = setChannel(slot, n); memset(&n, 0, sizeof n); memset(k, 0, sizeof k); channels_dirty |= ok; return ok;
        }
        bool ok = addChannel(name, k) != NULL;
        memset(k, 0, sizeof k); channels_dirty |= ok; return ok;
    }
    // Removing a channel at run time would shift the slot numbers the UI and the message history use, so a removed
    // channel is left out of the saved list now and is gone after the next restart (until then it still works).
    char drop[4][32] = {};
    bool removeChannel(const char *nm) {
        ChannelDetails d; bool have = false;
        for (int i = 0; i < MAX_GROUP_CHANNELS; i++) if (getChannel(i, d) && d.name[0] && !strcmp(d.name, nm)) have = true;
        if (!have) return false;
        for (int i = 0; i < 4; i++) if (!drop[i][0] || !strcmp(drop[i], nm)) { StrHelper::strncpy(drop[i], nm, sizeof drop[i]); channels_dirty = true; return true; }
        return false;
    }

    // ---- sending ----
    void sendFloodScoped(const ContactInfo &, mesh::Packet *pkt, uint32_t delay_millis) override { capture(pkt); sendFlood(pkt, delay_millis, s_path_hash); }
    void sendFloodScoped(const mesh::GroupChannel &, mesh::Packet *pkt, uint32_t delay_millis) override { capture(pkt); sendFlood(pkt, delay_millis, s_path_hash); }

    bool advert(bool flood, bool have_pos, double lat, double lon) {
        if (!node_name[0]) return false;                    // never advertise before the owner names the node
        mesh::Packet *pkt = have_pos ? createSelfAdvert(node_name, lat, lon) : createSelfAdvert(node_name);
        if (!pkt) return false;
        if (flood) sendFlood(pkt, (uint32_t)1200, (uint8_t)s_path_hash); else sendZeroHop(pkt, (uint32_t)0);
        return true;
    }

    // ---- MeshCore callbacks ----
protected:
    float getAirtimeBudgetFactor() const override { return 1.0f; }
    uint32_t getRetransmitDelay(const mesh::Packet *p) override {
        uint32_t t = (uint32_t)(_radio->getEstAirtimeFor(p->getPathByteLen() + p->payload_len + 2) * 0.5f);
        return getRNG()->nextInt(0, 5 * t + 1);
    }
    uint32_t getDirectRetransmitDelay(const mesh::Packet *p) override {
        uint32_t t = (uint32_t)(_radio->getEstAirtimeFor(p->getPathByteLen() + p->payload_len + 2) * 0.2f);
        return getRNG()->nextInt(0, 5 * t + 1);
    }
    bool allowPacketForward(const mesh::Packet *) override { return false; }   // Console is a companion, not a repeater

    // One packet hash per packet seen or sent (SHA-256 of type + payload, cut to 8 bytes: the hash CoreScope shows),
    // shared by the packet log, the observer upload, heard-by and the sent log.
    void logRx(mesh::Packet *pkt, int len, float score) override {
        uint8_t h[MAX_HASH_SIZE]; pkt->calculatePacketHash(h);
        logPkt(pkt, len, false, h); noteRx(pkt); heardCheck(pkt, h); sentHeard(pkt, h);
    }
    void logTx(mesh::Packet *pkt, int len) override {
        uint8_t h[MAX_HASH_SIZE]; pkt->calculatePacketHash(h);
        logPkt(pkt, len, true, h); sentAdd(pkt, h);
    }

    void onDiscoveredContact(ContactInfo &ci, bool is_new, uint8_t, const uint8_t *) override {
        if (s_st.clock_set) { hh_t *e = hh_get(ci.id.pub_key, true); e->relays = ci.type == 2 || ci.type == 3; hh_mark(e, getRTCClock()->getCurrentTime()); }   // [C]
        contacts_dirty = true; bump_contacts();
        cmp_on_advert(ci, is_new);                                         // [CMP]
    }
    void onContactPathUpdated(const ContactInfo &c) override { contacts_dirty = true; bump_contacts(); cmp_on_path(c); }
    ContactInfo *processAck(const uint8_t *data) override {
        cmp_on_ack(data);
        uint32_t ack; memcpy(&ack, data, 4);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int i = 0; i < s_msg_count; i++) {
            hx_msg_t *m = &s_msgs[(s_msg_head + HX_MSG_HIST - 1 - i) % HX_MSG_HIST];
            // a late ACK still counts after the deadline marked the DM failed (ack_due_ms: it really went out)
            if (m->outgoing && m->kind == HX_MSG_DM && m->ack_due_ms && m->ack == ack && (m->state == HX_ST_SENT || m->state == HX_ST_FAILED)) {
                m->state = HX_ST_ACKED; bump_msgs(); break;
            }
        }
        xSemaphoreGive(s_lock);
        return checkConnectionsAck(data);
    }
    void onMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t ts, const char *text) override { storeDm(from, pkt, text); cmp_on_dm(from, pkt, ts, text); }
    void onSignedMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t ts, const uint8_t *, const char *text) override { storeDm(from, pkt, text); cmp_on_dm(from, pkt, ts, text); }
    void onCommandDataRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *) override {}
    void onCLICommandRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *, char *reply) override { reply[0] = 0; }
    void onChannelMessageRecv(const mesh::GroupChannel &ch, mesh::Packet *pkt, uint32_t ts, const char *text) override {
        int idx = findChannelIdx(ch);
        cmp_on_chan(idx, pkt, ts, text);
        // channel text is "sender: message"
        char from[HX_NAME_MAX] = {0};
        const char *sep = strstr(text, ": ");
        if (sep && sep - text < HX_NAME_MAX) { char who[HX_NAME_MAX] = {0}; memcpy(who, text, sep - text); clean_text(from, sizeof from, who); }
        else sep = NULL;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (idx != s_block_exempt && hx_block_chan(&s_block, from)) { xSemaphoreGive(s_lock); return; }   // blocked: dropped
        hx_msg_t *m = msg_push_locked();
        m->kind = HX_MSG_CHAN; m->chan = (int8_t)idx; m->t = getRTCClock()->getCurrentTime();
        m->hops = pkt->isRouteFlood() ? pkt->getPathHashCount() : 0; m->snr = pkt->getSNR();
        fillRx(m->pk, pkt);                                                       // [B]
        memcpy(m->from, from, sizeof m->from);
        clean_text(m->text, sizeof m->text, sep ? sep + 2 : text);
        bump_msgs();
        xSemaphoreGive(s_lock);
    }
    void onChannelDataRecv(const mesh::GroupChannel &, mesh::Packet *, uint16_t, const uint8_t *, size_t) override {}
    uint8_t onContactRequest(const ContactInfo &, uint32_t, const uint8_t *, uint8_t, uint8_t *) override { return 0; }
    void onContactResponse(const ContactInfo &c, const uint8_t *d, uint8_t len) override { repstat_on_response(c.id.pub_key, c.type, d, len); }   // [R]
    uint32_t calcFloodTimeoutMillisFor(uint32_t air) const override { return SEND_TIMEOUT_BASE_MILLIS + (uint32_t)(FLOOD_SEND_TIMEOUT_FACTOR * air); }
    uint32_t calcDirectTimeoutMillisFor(uint32_t air, uint8_t path_len) const override {
        uint8_t hops = path_len & 63;
        return SEND_TIMEOUT_BASE_MILLIS + (uint32_t)((air * DIRECT_SEND_PERHOP_FACTOR + DIRECT_SEND_PERHOP_EXTRA_MILLIS) * (hops + 1));
    }
    // MeshCore keeps ONE ACK timer (the newest DM's): a second DM sent while the first waits replaces it, and an ACK
    // we match doesn't stop it. Each DM carries its own deadline instead (ack_due_ms, checked in dm_timeouts()).
    void onSendTimeout() override {}
    // Contacts heard before the clock was set carry times from the RTC's built-in start date; move them
    // forward by the jump so they don't look years old (and don't get evicted first) once the clock is right.
public:
    void shiftEarlyTimes(uint32_t before, int64_t delta) {
        ContactInfo c;
        for (int i = MAX_ANON_CONTACTS; i < getTotalContactSlots(); i++) {
            if (!getContactByIdx(i, c) || !c.lastmod || c.lastmod >= before) continue;
            ContactInfo *p = lookupContactByPubKey(c.id.pub_key, PUB_KEY_SIZE);
            if (p) p->lastmod = (uint32_t)((int64_t)p->lastmod + delta);
        }
        contacts_dirty = true; bump_contacts();
    }

private:
    void storeDm(const ContactInfo &from, mesh::Packet *pkt, const char *text) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (hx_block_dm(&s_block, from.id.pub_key)) { xSemaphoreGive(s_lock); return; }   // blocked: dropped
        hx_msg_t *m = msg_push_locked();
        m->kind = HX_MSG_DM; memcpy(m->peer, from.id.pub_key, 6); m->t = getRTCClock()->getCurrentTime();
        m->hops = pkt->isRouteFlood() ? pkt->getPathHashCount() : 0; m->snr = pkt->getSNR();
        fillRx(m->pk, pkt);                                                       // [B]
        clean_text(m->from, sizeof m->from, from.name); clean_text(m->text, sizeof m->text, text);
        bump_msgs();
        xSemaphoreGive(s_lock);
    }
    void logPkt(mesh::Packet *pkt, int len, bool tx, const uint8_t hash[8]) {
        hx_pkt_t p = {};
        memcpy(p.hash, hash, 8);                                                  // [RX]
        p.t_ms = (uint32_t)(esp_timer_get_time() / 1000); p.len = (uint16_t)len; p.tx = tx;
        p.route = pkt->getRouteType(); p.ptype = pkt->getPayloadType();
        p.hash_size = pkt->getPathHashSize(); p.hops = pkt->getPathHashCount();
        if (!tx) { p.rssi = _radio->getLastRSSI(); p.snr = _radio->getLastSNR(); }
        if (p.hops > 0 && p.hash_size >= 1 && p.hash_size <= 3) {
            const uint8_t *last = pkt->path + (p.hops - 1) * p.hash_size;
            for (int k = 0; k < p.hash_size; k++) snprintf(p.via + 2 * k, 3, "%02X", last[k]);
        }
        pathCopy(p, pkt);                                                         // [B]
        if (mqtt_obs_wanted()) {                  // observer upload copy (static: only the mesh task runs this)
            static mqtt_pkt_t m;
            int n = pkt->writeTo(m.raw);
            if (n > 0 && n <= MQTT_RAW_MAX) {
                m.len = (uint16_t)n; m.tx = tx; m.ptype = p.ptype; m.direct = pkt->isRouteDirect();
                m.hash_size = p.hash_size; m.hops = p.hops; m.payload_len = pkt->payload_len;
                int pb = pkt->getPathByteLen(); if (pb > MQTT_PATH_MAX) pb = 0;
                memcpy(m.path, pkt->path, pb);
                m.rssi = tx ? NAN : p.rssi; m.snr = tx ? NAN : p.snr; m.score = NAN;
                memcpy(m.hash, hash, 8);
                mqtt_obs_packet(&m);
            }
        }
        if (!tx && s_st.clock_set && pkt->isRouteFlood())                                       // [C] heard history
            hh_mark_relays(pkt->path, p.hops, p.hash_size, getRTCClock()->getCurrentTime());
        xSemaphoreTake(s_lock, portMAX_DELAY);
        // flood paths list who already relayed; a direct packet's path lists hops still ahead, so it proves nothing
        if (!tx && s_watch_n && s_st.clock_set && pkt->isRouteFlood() && p.hash_size >= 2 && p.hash_size <= 3 && p.hops > 0 &&
            (int)p.hops * p.hash_size <= MAX_PATH_SIZE) {
            uint32_t now = getRTCClock()->getCurrentTime();
            for (int h = 0; h < p.hops; h++) {
                const uint8_t *hh = pkt->path + h * p.hash_size;
                for (int w = 0; w < s_watch_n; w++) if (!memcmp(s_watch[w], hh, p.hash_size)) s_watch_seen[w] = now;
            }
        }
        s_pkts[s_pkt_head] = p; s_pkt_head = (s_pkt_head + 1) % HX_PKT_HIST; if (s_pkt_count < HX_PKT_HIST) s_pkt_count++;
        bump();
        xSemaphoreGive(s_lock);
        if (s_st.clock_set) tm_add(&p, getRTCClock()->getCurrentTime());   // Time Machine (copies only, never waits)
    }

public:
    int sendDm(const uint8_t pub6[6], const char *text, uint32_t &ack, uint32_t &est, uint8_t attempt = 0) {
        ContactInfo *c = lookupContactByPubKey(pub6, 6);
        est = 0;
        if (!c) return MSG_SEND_FAILED;
        return sendMessage(*c, getRTCClock()->getCurrentTime(), attempt > 3 ? 3 : attempt, text, ack, est);
    }
    bool sendChan(int idx, const char *text) {
        ChannelDetails d;
        if (!getChannel(idx, d) || !d.name[0] || !node_name[0]) return false;
        return sendGroupMessage(getRTCClock()->getCurrentTime(), d.channel, node_name, text, (int)strlen(text));
    }

    // ==== [B] reach, heard-by, resend (mesh task only) ====
    // Path bytes come from the air: MeshCore's parser already rejects path_len*hash_size > MAX_PATH_SIZE, and we
    // check again here before copying whole hashes into the fixed 24-byte buffer.
    static void pathCopy(hx_pkt_t &p, const mesh::Packet *pkt) {
        p.path_len = 0;
        if (pkt->getPayloadType() == PAYLOAD_TYPE_TRACE) return;          // TRACE paths carry SNRs, not hashes
        int hs = pkt->getPathHashSize(), n = pkt->getPathHashCount() * hs;
        if (hs < 1 || hs > 3 || n <= 0 || n > MAX_PATH_SIZE) return;
        if (n > (int)sizeof p.path) n = (int)sizeof p.path / hs * hs;      // whole hashes only
        memcpy(p.path, pkt->path, n); p.path_len = (uint8_t)n;
    }
    // RSSI of each received packet, keyed by the Packet object: a flood packet can wait in MeshCore's delay
    // queue, so by the time it is decoded the radio's "last RSSI" may belong to a later packet. The pool has 32
    // packets, so the newest note for a pointer is the one for this packet.
    struct RxNote { const mesh::Packet *pkt; float rssi; uint32_t t_ms; };
    RxNote rx_note[32] = {}; uint8_t rx_note_head = 0;
    void noteRx(const mesh::Packet *pkt) {
        rx_note[rx_note_head] = { pkt, _radio->getLastRSSI(), ms_now() };
        rx_note_head = (uint8_t)((rx_note_head + 1) % 32);
    }
    void fillRx(hx_pkt_t &p, const mesh::Packet *pkt) {
        memset(&p, 0, sizeof p);
        p.t_ms = ms_now(); p.len = (uint16_t)pkt->getRawLength(); p.route = pkt->getRouteType(); p.ptype = pkt->getPayloadType();
        p.hash_size = pkt->getPathHashSize(); p.hops = pkt->getPathHashCount(); p.snr = pkt->getSNR(); p.rssi = NAN;
        for (int k = 1; k <= 32; k++) {
            const RxNote &n = rx_note[(rx_note_head + 32 - k) % 32];
            if (n.pkt == pkt) { p.rssi = n.rssi; p.t_ms = n.t_ms; break; }
        }
        if (p.hops > 0 && p.hash_size >= 1 && p.hash_size <= 3 && (int)p.hops * p.hash_size <= MAX_PATH_SIZE) {
            const uint8_t *last = pkt->path + (p.hops - 1) * p.hash_size;
            for (int k = 0; k < p.hash_size; k++) snprintf(p.via + 2 * k, 3, "%02X", last[k]);
        }
        pathCopy(p, pkt);
        uint8_t h[MAX_HASH_SIZE]; pkt->calculatePacketHash(h); memcpy(p.hash, h, 8);   // [RX] follow it in Reach
    }
    // Heard-by: when we flood a message, remember its packet hash for 30 s and count the repeats we hear.
    // Repeats are dropped by MeshCore's seen table, but logRx sees every parsed packet before that check.
    struct Track { uint32_t id, t_ms; uint8_t hash[8]; uint8_t heard, n_by; uint8_t by[HX_HEARD_TRACK][2]; };
    Track trk[HX_HEARD_TRACK] = {};
    bool cap_on = false, cap_got = false; uint8_t cap_hash[8] = {}; uint16_t cap_len = 0;
    void capture(mesh::Packet *pkt) {                                   // only while we send one of our messages
        if (!cap_on || !pkt) return;
        uint8_t h[MAX_HASH_SIZE]; pkt->calculatePacketHash(h); memcpy(cap_hash, h, sizeof cap_hash);
        cap_len = (uint16_t)(2 + pkt->payload_len);                     // header + path_len byte, no path yet
        cap_got = true;
    }
    void track(uint32_t id, const uint8_t hash[8]) {
        int k = -1;
        for (int i = 0; i < HX_HEARD_TRACK && k < 0; i++) if (!trk[i].id) k = i;                 // a free slot
        if (k < 0) { k = 0; for (int i = 1; i < HX_HEARD_TRACK; i++) if (trk[i].t_ms < trk[k].t_ms) k = i; }   // else the oldest
        memset(&trk[k], 0, sizeof trk[k]); trk[k].id = id; trk[k].t_ms = ms_now(); memcpy(trk[k].hash, hash, 8);
    }
    void heardCheck(const mesh::Packet *pkt, const uint8_t h[8]) {
        uint8_t t = pkt->getPayloadType();
        if (!pkt->isRouteFlood() || (t != PAYLOAD_TYPE_GRP_TXT && t != PAYLOAD_TYPE_TXT_MSG)) return;
        uint32_t now = ms_now(); bool any = false;
        for (int k = 0; k < HX_HEARD_TRACK; k++) if (trk[k].id && now - trk[k].t_ms < HX_HEARD_WINDOW_MS) any = true;
        if (!any) return;                                                // nothing to match
        for (int k = 0; k < HX_HEARD_TRACK; k++) {
            Track &r = trk[k];
            if (!r.id || now - r.t_ms >= HX_HEARD_WINDOW_MS || memcmp(r.hash, h, 8)) continue;
            int hs = pkt->getPathHashSize(), hops = pkt->getPathHashCount();
            if (hops < 1 || hs < 1 || hs > 3 || hops * hs > MAX_PATH_SIZE) return;    // not a relay
            if (r.heard < 255) r.heard++;
            if (hs >= 2) {
                const uint8_t *last = pkt->path + (hops - 1) * hs;           // the repeater we just heard
                bool known = false;
                for (int i = 0; i < r.n_by; i++) if (!memcmp(r.by[i], last, 2)) known = true;
                if (!known && r.n_by < HX_HEARD_TRACK) { memcpy(r.by[r.n_by], last, 2); r.n_by++; }
            }
            xSemaphoreTake(s_lock, portMAX_DELAY);
            hx_msg_t *m = msg_find_locked(r.id);
            if (m) {
                m->heard = r.heard; m->heard_n = r.n_by;
                memcpy(m->heard_by, r.by, sizeof m->heard_by);            // by[] holds 8 >= 4 entries
                bump_heard();
            }
            xSemaphoreGive(s_lock);
            return;
        }
    }
    // ---- [RX] Reach sent log (mesh task only; the ring itself is under s_lock) ----
    // Every packet we transmit gets an entry when it really goes out (logTx). Our own chat sends leave a label first
    // (rx_label_put) so the entry can say "#test" or "DM to Bluffs"; anything else is named by its type. Floods are
    // watched for HX_HEARD_WINDOW_MS: each repeat we hear names the repeater that picked it up from us (the first
    // path code; our SNR when we heard that one directly).
    rx_label_t lab[RX_LABELS] = {};
    struct SentTrk { uint32_t id, t_ms; uint8_t hash[8]; };
    SentTrk strk[HX_HEARD_TRACK] = {};
    int labelChan(int idx) {
        ChannelDetails d; char w[24] = "";
        if (getChannel(idx, d) && d.name[0]) clean_text(w, sizeof w, d.name);
        return rx_label_put(lab, PAYLOAD_TYPE_GRP_TXT, ms_now(), w[0] ? w : "Channel message");
    }
    int labelDm(const uint8_t pub6[6]) {
        char nm[HX_NAME_MAX] = "", t[48], w[24];
        ContactInfo *c = lookupContactByPubKey(pub6, 6);
        if (c) clean_text(nm, sizeof nm, c->name);
        snprintf(t, sizeof t, "DM to %s", nm[0] ? nm : "?");
        clean_text(w, sizeof w, t);                                       // cut on a whole character
        return rx_label_put(lab, PAYLOAD_TYPE_TXT_MSG, ms_now(), w);
    }
    void sentAdd(const mesh::Packet *pkt, const uint8_t h[8]) {
        uint32_t now = ms_now(); uint8_t ty = pkt->getPayloadType(); bool flood = pkt->isRouteFlood();
        int li = rx_label_take(lab, ty, now);
        uint32_t t = s_st.clock_set ? getRTCClock()->getCurrentTime() : 0, id;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        rx_sent_t *e = rx_sent_add(&s_sent);
        e->t = t; e->t_ms = now; e->ptype = ty; e->route = pkt->getRouteType(); memcpy(e->hash, h, 8);
        snprintf(e->what, sizeof e->what, "%s", li >= 0 && lab[li].what[0] ? lab[li].what : rx_sent_kind(ty, flood));
        id = e->id;
        if (li >= 0 && lab[li].msg_id) {                                   // the chat message it carries: follow it too
            hx_msg_t *m = msg_find_locked(lab[li].msg_id);
            if (m && m->outgoing) { memcpy(m->pk.hash, h, 8); bump_msgs(); }
        }
        xSemaphoreGive(s_lock);
        bump_sent();
        if (!flood) return;                                                // only a flood's repeats name who carried it
        int k = -1;
        for (int i = 0; i < HX_HEARD_TRACK && k < 0; i++) if (!strk[i].id || now - strk[i].t_ms >= HX_HEARD_WINDOW_MS) k = i;
        if (k < 0) { k = 0; for (int i = 1; i < HX_HEARD_TRACK; i++) if (now - strk[i].t_ms > now - strk[k].t_ms) k = i; }   // else the oldest
        strk[k].id = id; strk[k].t_ms = now; memcpy(strk[k].hash, h, 8);
    }
    void sentHeard(const mesh::Packet *pkt, const uint8_t h[8]) {
        if (!pkt->isRouteFlood()) return;
        uint32_t now = ms_now();
        for (int k = 0; k < HX_HEARD_TRACK; k++) {
            SentTrk &r = strk[k];
            if (!r.id || now - r.t_ms >= HX_HEARD_WINDOW_MS || memcmp(r.hash, h, 8)) continue;
            int hs = pkt->getPathHashSize(), hops = pkt->getPathHashCount();
            if (hops < 1 || hs < 1 || hs > 3 || hops * hs > MAX_PATH_SIZE) return;    // not a relay
            // the first code is the repeater that heard us directly; our SNR is its signal only when we heard it
            // straight from that one (a 1-hop copy), else the signal of a repeater further on, so it isn't kept
            xSemaphoreTake(s_lock, portMAX_DELAY);
            rx_sent_t *e = rx_sent_find(&s_sent, r.id);
            if (e) rx_sent_heard(e, pkt->path, hs, hops == 1 ? rx_snr4(pkt->getSNR()) : (int8_t)-128);
            xSemaphoreGive(s_lock);
            if (e) bump_sent(); else r.id = 0;                                       // dropped from the ring: stop
            return;
        }
    }
    // ---- TRACE (see hx_cmd_trace) ----
    uint32_t tr_tag = 0, dc_tag = 0;     // mesh task only; 0 = nothing pending
    bool sendTrace(const uint8_t *path, int bytes, int hs, uint32_t &timeout_ms) {
        uint32_t tag = 0, auth = 0;
        getRNG()->random((uint8_t *)&tag, 4); if (!tag) tag = 1;
        getRNG()->random((uint8_t *)&auth, 4);
        mesh::Packet *pkt = createTrace(tag, auth, hs == 2 ? 1 : 0);  // flags: low 2 bits = log2(code size)
        if (!pkt) return false;
        uint32_t air = _radio->getEstAirtimeFor(2 + 9 + bytes);
        sendDirect(pkt, path, (uint8_t)bytes, 0);                       // TRACE puts the codes in the payload
        uint32_t t = 500 + (air * 6 + 250) * (uint32_t)(bytes / hs + 1);  // companion's direct timeout, per hop
        timeout_ms = t < 5000 ? 5000 : t > 90000 ? 90000 : t;
        tr_tag = tag;
        return true;
    }
    // Route to a contact for a trace, from us outwards: its stored path, plus itself if it is a repeater, and
    // back again. Returns HX_TR_WAIT if 'out' is ready, else HX_TR_NOROUTE / HX_TR_FAILED.
    uint8_t contactTracePath(const uint8_t pub6[6], uint8_t *out, int &n, int &hs) {
        ContactInfo *c = lookupContactByPubKey(pub6, 6);
        if (!c || c->out_path_len == OUT_PATH_UNKNOWN) return HX_TR_NOROUTE;
        hs = (c->out_path_len >> 6) + 1; int k = c->out_path_len & 63;
        if (hs > 2 || k * hs > MAX_PATH_SIZE) return HX_TR_FAILED;
        uint8_t fw[HX_TRACE_MAX * 2]; int m = 0;
        if (k > HX_TRACE_MAX) return HX_TR_FAILED;
        memcpy(fw, c->out_path, k * hs); m = k;
        if (c->type == ADV_TYPE_REPEATER && m < HX_TRACE_MAX) { memcpy(fw + m * hs, c->id.pub_key, hs); m++; }
        if (!m) return HX_TR_NOROUTE;
        if (2 * m - 1 > HX_TRACE_MAX) return HX_TR_FAILED;
        memcpy(out, fw, m * hs); n = m;
        for (int i = m - 2; i >= 0; i--) { memcpy(out + n * hs, fw + i * hs, hs); n++; }   // and back
        return HX_TR_WAIT;
    }
    void onTraceRecv(mesh::Packet *pkt, uint32_t tag, uint32_t, uint8_t flags, const uint8_t *snrs, const uint8_t *hashes, uint8_t len) override {
        if (!tr_tag || tag != tr_tag) return;                             // not ours (or already answered)
        xSemaphoreTake(s_lock, portMAX_DELAY);
        int hs = 1 << (flags & 3), cnt = pkt->path_len;                   // path_len = SNRs collected
        if (s_tr.state == HX_TR_WAIT && ms_now() - s_tr.t_start_ms <= s_tr.timeout_ms && hs == s_tr.hs && len == s_tr.n * s_tr.hs && !memcmp(hashes, s_tr.path, len)) {
            if (cnt > s_tr.n) cnt = s_tr.n;
            for (int i = 0; i < cnt; i++) s_tr.snr4[i] = (int8_t)snrs[i];
            s_tr.snr4[cnt] = (int8_t)(pkt->getSNR() * 4); s_tr.snr_n = (uint8_t)(cnt + 1);
            s_tr.state = HX_TR_DONE; s_tr.rtt_ms = ms_now() - s_tr.t_start_ms; s_tr.seq++;
            tr_tag = 0;
        }
        xSemaphoreGive(s_lock);
    }
    // ---- DISCOVER (see hx_cmd_discover); same packet format as MeshCore's repeaters use for neighbours ----
    bool sendDiscover(void) {
        uint8_t d[10]; uint32_t tag = 0, since = 0;
        getRNG()->random((uint8_t *)&tag, 4); if (!tag) tag = 1;
        d[0] = 0x80 | 1;                                                  // CTL_TYPE_NODE_DISCOVER_REQ, prefix only
        d[1] = 1 << ADV_TYPE_REPEATER;                                    // who should answer
        memcpy(d + 2, &tag, 4); memcpy(d + 6, &since, 4);
        mesh::Packet *pkt = createControlData(d, sizeof d);
        if (!pkt) return false;
        sendZeroHop(pkt);
        dc_tag = tag;
        return true;
    }
    void onControlDataRecv(mesh::Packet *pkt) override {              // MeshCore only passes zero-hop ones here
        if (!dc_tag || pkt->payload_len < 6 + 8 || (pkt->payload[0] & 0xF0) != 0x90 || (pkt->payload[0] & 0x0F) != ADV_TYPE_REPEATER) return;
        uint32_t tag; memcpy(&tag, pkt->payload + 2, 4);
        if (tag != dc_tag) return;
        const uint8_t *pre = pkt->payload + 6;
        if (!memcmp(pre, self_id.pub_key, 8)) return;
        uint32_t now = ms_now();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (now - s_dc.t_sent_ms < HX_DISC_WINDOW_MS) {
            int k = 0; while (k < s_dc.n && memcmp(s_dc.r[k].pre, pre, 8)) k++;
            if (k < HX_DISC_MAX) {
                if (k == s_dc.n) s_dc.n++;
                hx_disc_t &r = s_dc.r[k];
                memcpy(r.pre, pre, 8); r.their4 = (int8_t)pkt->payload[1]; r.our4 = pkt->_snr; r.t_ms = now;
                s_dc.seq++; bump();
            }
        } else dc_tag = 0;
        xSemaphoreGive(s_lock);
    }
    void resetPath(const uint8_t pub6[6]) {
        ContactInfo *c = lookupContactByPubKey(pub6, 6);
        if (c && c->out_path_len != OUT_PATH_UNKNOWN) { resetPathTo(*c); contacts_dirty = true; bump_contacts(); }
    }
    // ==== [/B] ====
    // ==== [R] repeater stats (repstat.cpp): a guest login and a status request, nothing else ====
    int rsLogin(const uint8_t pub6[6], const char *pw, uint8_t &type, uint8_t &plen) {
        ContactInfo *c = lookupContactByPubKey(pub6, 6);
        if (!c) return -1;
        type = c->type; plen = c->out_path_len;
        if (c->type != ADV_TYPE_REPEATER) return -1;
        uint32_t est;
        return sendLogin(*c, pw, est);
    }
    int rsStatus(const uint8_t pub6[6], uint32_t &tag, uint8_t &plen) {
        ContactInfo *c = lookupContactByPubKey(pub6, 6);
        if (!c || c->type != ADV_TYPE_REPEATER) return -1;
        plen = c->out_path_len;
        uint32_t est;
        return sendRequest(*c, (uint8_t)REQ_TYPE_GET_STATUS, tag, est);
    }
    // ==== [/R] ====
};

// ---------------- objects ----------------
static P4Hal s_hal;
static Module s_mod(&s_hal, HX_PIN_LORA_NSS, HX_PIN_LORA_DIO1, HX_PIN_LORA_RST, HX_PIN_LORA_BUSY);
static CustomSX1262 s_radio(&s_mod);
static HxBoard s_board;
// Same driver, plus a split of receive errors by signal strength. A damaged packet with low SNR is a far node
// at the edge of range (normal for an observer); one with good SNR points at collisions or interference.
class HxRadio : public CustomSX1262Wrapper {
public:
    HxRadio(CustomSX1262 &r, mesh::MainBoard &b) : CustomSX1262Wrapper(r, b) {}
    uint32_t err_weak = 0, err_strong = 0;          // written by the mesh task only; 32-bit reads are atomic
    int recvRaw(uint8_t *bytes, int sz) override {
        uint32_t before = getPacketsRecvErrors();
        int n = CustomSX1262Wrapper::recvRaw(bytes, sz);
        if (getPacketsRecvErrors() != before) { if (getLastSNR() < weak_snr) err_weak++; else err_strong++; }
        return n;
    }
    float weak_snr = -7.0f;                         // set from the SF (hx_weak_snr): ~5.5 dB above the demodulation floor
    // Safe to retune now: listening, and not in the middle of receiving a packet (not sending either).
    bool quiet() { return isInRecvMode() && !isReceivingPacket(); }
    // Retune in place (no restart). The next recvRaw() starts receiving again on the new settings.
    void apply(const hx_radio_cfg_t &c) {
        idle();
        setParams(c.freq, c.bw, c.sf, c.cr);
        setTxPower(c.tx);
        weak_snr = hx_weak_snr(c.sf);
        _num_floor_samples = 0; _floor_sample_sum = 0; _noise_floor = 0;   // noise floor belongs to the old channel
        idle();
    }
};
static HxRadio s_radio_drv(s_radio, s_board);
static ArduinoMillis s_ms;
static VolatileRTCClock s_rtc;
static RadioNoiseListener s_rng(s_radio);
static StaticPoolPacketManager s_pool(32);
static SimpleMeshTables s_tables;
static HxMesh *s_mesh;

// ---------------- commands from the UI ----------------
enum { C_ADVERT, C_NAME, C_CHAN, C_DM, C_TAG, C_SAVE, C_PRIV, C_CHDEL, C_NEWID };
typedef struct { uint8_t op; int8_t chan; bool flag; uint8_t pub[6]; uint8_t key[16]; char text[HX_TEXT_MAX]; } cmd_t;
static QueueHandle_t s_q;

static bool post(const cmd_t &c) { return s_q && xQueueSend(s_q, &c, 0) == pdTRUE; }   // false: queue full (or no radio)
extern "C" void hx_cmd_advert(bool flood) { cmd_t c = {}; c.op = C_ADVERT; c.flag = flood; post(c); }
extern "C" void hx_cmd_set_name(const char *n) { cmd_t c = {}; c.op = C_NAME; clean_text(c.text, HX_NAME_MAX, n); post(c); }
extern "C" bool hx_cmd_send_chan(int ch, const char *t) { cmd_t c = {}; c.op = C_CHAN; c.chan = (int8_t)ch; clean_text(c.text, sizeof c.text, t); return post(c); }
extern "C" bool hx_cmd_send_dm(const uint8_t p[6], const char *t) { cmd_t c = {}; c.op = C_DM; memcpy(c.pub, p, 6); clean_text(c.text, sizeof c.text, t); return post(c); }
extern "C" void hx_cmd_add_hashtag(const char *t) { cmd_t c = {}; c.op = C_TAG; clean_text(c.text, HX_NAME_MAX, t); post(c); }
static volatile uint8_t s_newid;                     // HX_NEWID_*: UI sets BUSY, the mesh task the result
extern "C" bool hx_cmd_new_id(void) { cmd_t c = {}; c.op = C_NEWID; s_newid = HX_NEWID_BUSY; if (post(c)) return true; s_newid = HX_NEWID_IDLE; return false; }
extern "C" int hx_new_id_state(void) { return s_newid; }
extern "C" void hx_cmd_save_now(void) { cmd_t c = {}; c.op = C_SAVE; post(c); }
extern "C" bool hx_cmd_add_private(const char *name, const uint8_t key[16]) {
    cmd_t c = {}; c.op = C_PRIV; clean_text(c.text, HX_NAME_MAX, name); memcpy(c.key, key, 16);
    bool ok = post(c); memset(c.key, 0, 16); return ok;
}
extern "C" bool hx_cmd_remove_channel(const char *name) { cmd_t c = {}; c.op = C_CHDEL; clean_text(c.text, HX_NAME_MAX, name); return post(c); }

static volatile bool s_have_pos; static double s_lat, s_lon;
static volatile int8_t s_share_pos = -1;                // -1 = not read from NVS yet
bool hx_get_share_pos(void) {
    if (s_share_pos < 0) {
        nvs_handle_t h; uint8_t v = 0;
        if (nvs_open("hxnode", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, "sharepos", &v); nvs_close(h); }
        s_share_pos = v == 1;                           // anything but an explicit 1 means off
    }
    return s_share_pos == 1;
}
void hx_set_share_pos(bool on) {
    s_share_pos = on;
    nvs_handle_t h;
    if (nvs_open("hxnode", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, "sharepos", on ? 1 : 0); nvs_commit(h); nvs_close(h); }
}
// ---- blocked senders: the UI's side (any task). Saved in NVS "hxnode"/"blocked" (block_fmt.h blob). ----
static void block_save(void) {
    static uint8_t blob[HX_BLOCK_BLOB];                  // UI task only (callers below), so one buffer is enough
    xSemaphoreTake(s_lock, portMAX_DELAY); size_t n = hx_block_save(&s_block, blob); xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("hxnode", NVS_READWRITE, &h) == ESP_OK) { nvs_set_blob(h, "blocked", blob, n); nvs_commit(h); nvs_close(h); }
}
static void block_load(void) {                           // at start, before the mesh task runs
    static uint8_t blob[HX_BLOCK_BLOB]; size_t n = sizeof blob; nvs_handle_t h;
    if (nvs_open("hxnode", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "blocked", blob, &n) == ESP_OK) hx_block_load(&s_block, blob, n);
    nvs_close(h);
}
extern "C" void hx_block_get(hx_block_list_t *out) { xSemaphoreTake(s_lock, portMAX_DELAY); *out = s_block; xSemaphoreGive(s_lock); }
extern "C" bool hx_block_sender(const char *name, const uint8_t *key6) {
    xSemaphoreTake(s_lock, portMAX_DELAY); bool ok = hx_block_add(&s_block, name, key6); xSemaphoreGive(s_lock);
    if (ok) block_save();
    return ok;
}
extern "C" bool hx_unblock(int i) {
    xSemaphoreTake(s_lock, portMAX_DELAY); bool ok = hx_block_remove(&s_block, i); xSemaphoreGive(s_lock);
    if (ok) block_save();
    return ok;
}
extern "C" void hx_block_exempt_chan(int chan) { s_block_exempt = chan; }

extern "C" void hx_node_set_position(bool fix, double lat, double lon, uint8_t sats, float hdop) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_st.gps_fix = fix; s_st.sats = sats; s_st.hdop = hdop;
    if (fix && lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180) { s_st.lat = lat; s_st.lon = lon; s_lat = lat; s_lon = lon; s_have_pos = true; }
    xSemaphoreGive(s_lock);
}
extern "C" void hx_node_set_gps_link(bool data, uint8_t in_view) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_st.gps_data = data; s_st.gps_view = in_view;
    xSemaphoreGive(s_lock);
}
static volatile uint32_t s_gps_time;
// Plausible-time window: never before this firmware was built, never more than 5 years after. A spoofed clock in
// the future would make the rest of the mesh reject this node's real adverts as replays until that date.
static uint32_t build_epoch(void) {
    static uint32_t e;
    if (e) return e;
    const esp_app_desc_t *d = esp_app_get_description();         // date like "Dec 15 2026"
    static const char *mon = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char m[4] = {0}; int day = 0, yr = 0; const char *p = strstr(mon, (memcpy(m, d->date, 3), m));
    if (p && sscanf(d->date + 3, "%d %d", &day, &yr) == 2 && yr >= 2024) {
        struct tm tm = {}; tm.tm_year = yr - 1900; tm.tm_mon = (int)((p - mon) / 3); tm.tm_mday = day;
        time_t t = mktime(&tm); e = t > 1700000000 ? (uint32_t)t - 86400 : 1700000000u;
    } else e = 1700000000u;
    return e;
}
static bool time_plausible(uint32_t t) { uint32_t b = build_epoch(); return t >= b && t <= b + 5u * 365u * 86400u; }
static volatile int64_t s_gps_set_us;                              // when GPS last set the clock (0 = never)
static volatile bool s_time_trusted;                               // GPS or internet time has set it (worth saving to the clock chip)
static void set_time_any(uint32_t t);
// Internet time is unauthenticated: use it only when GPS hasn't set the clock in the last hour, and once the
// clock is set, ignore jumps of more than an hour (GPS can still correct anything).
extern "C" void hx_node_set_time_ntp(uint32_t t) {
    if (!time_plausible(t)) { ESP_LOGW(TAG, "ignoring internet time %lu (implausible)", (unsigned long)t); return; }
    if (s_gps_set_us && esp_timer_get_time() - s_gps_set_us < 3600LL * 1000000) return;
    time_t now = time(NULL);
    // the one-hour jump limit only protects a clock that GPS or internet time set (the clock chip may have drifted)
    if (s_time_trusted && now > 1700000000 && ((time_t)t - now > 3600 || now - (time_t)t > 3600)) { ESP_LOGW(TAG, "ignoring internet time jump of %lld s", (long long)((time_t)t - now)); return; }
    s_time_trusted = true;
    set_time_any(t);
}
extern "C" void hx_node_set_time(uint32_t t) {                    // from GPS
    if (!time_plausible(t)) return;
    s_gps_set_us = esp_timer_get_time();
    s_time_trusted = true;
    set_time_any(t);
}
// From the board's clock chip at start: only when nothing better has set the clock yet.
extern "C" void hx_node_set_time_rtc(uint32_t t) {
    if (!time_plausible(t) || s_time_trusted) return;
    set_time_any(t);
}
extern "C" bool hx_node_time_trusted(void) { return s_time_trusted; }
static void set_time_any(uint32_t t) {
    s_gps_time = t;
    time_t now = time(NULL);
    if (now < 1700000000 || now - (time_t)t > 2 || (time_t)t - now > 2) { struct timeval tv = { (time_t)t, 0 }; settimeofday(&tv, NULL); }
}
// [R] repeater stats: mesh task only (called from repstat_tick)
extern "C" int hx_mesh_login(const uint8_t pub6[6], const char *pw, uint8_t *type, uint8_t *pl) { return s_mesh ? s_mesh->rsLogin(pub6, pw, *type, *pl) : -1; }
extern "C" int hx_mesh_status_req(const uint8_t pub6[6], uint32_t *tag, uint8_t *pl) { return s_mesh ? s_mesh->rsStatus(pub6, *tag, *pl) : -1; }
extern "C" void hx_node_pubkey(uint8_t out[32]) { if (s_mesh) memcpy(out, s_mesh->self_id.pub_key, 32); else memset(out, 0, 32); }
extern "C" void hx_node_sign(const uint8_t *msg, int len, uint8_t sig[64]) {   // no node (radio init failed): an all-zero, invalid signature
    if (s_mesh && msg && len >= 0) s_mesh->self_id.sign(sig, msg, len); else memset(sig, 0, 64);
}

// ==== [B] sending our messages (mesh task) ====
#define C_RESEND 0x40                 // payload: msg id in text[0..3], reset-path flag in 'flag'
extern "C" bool hx_cmd_resend(uint32_t id, bool reset_path) { cmd_t c = {}; c.op = C_RESEND; c.flag = reset_path; memcpy(c.text, &id, 4); return post(c); }
static void our_pk(hx_msg_t *m, uint8_t route, uint8_t ptype) {
    m->pk.tx = true; m->pk.t_ms = ms_now(); m->pk.route = route; m->pk.ptype = ptype;
    m->pk.hash_size = s_path_hash; m->pk.rssi = NAN; m->pk.snr = NAN;
}
static uint32_t send_chan_msg(int chan, const char *text, uint8_t tries, uint32_t resend_ms) {
    s_mesh->cap_on = true; s_mesh->cap_got = false;
    int li = s_mesh->labelChan(chan);                                   // [RX] what the sent log calls it
    bool ok = s_mesh->sendChan(chan, text);
    s_mesh->cap_on = false;
    bool got = ok && s_mesh->cap_got;
    if (!ok) s_mesh->lab[li].used = false;                              // nothing went out
    xSemaphoreTake(s_lock, portMAX_DELAY);
    hx_msg_t *m = msg_push_locked();
    m->kind = HX_MSG_CHAN; m->chan = (int8_t)chan; m->outgoing = true; m->t = s_rtc.getCurrentTime();
    m->state = ok ? HX_ST_SENT : HX_ST_FAILED;
    memcpy(m->from, s_mesh->node_name, HX_NAME_MAX); snprintf(m->text, sizeof m->text, "%s", text);
    m->tries = tries; m->resend_ms = resend_ms;
    our_pk(m, ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_GRP_TXT); if (got) { m->pk.len = s_mesh->cap_len; memcpy(m->pk.hash, s_mesh->cap_hash, 8); }
    uint32_t id = m->id;
    if (ok) s_mesh->lab[li].msg_id = id;
    bump_msgs();
    xSemaphoreGive(s_lock);
    if (got) s_mesh->track(id, s_mesh->cap_hash);
    return id;
}
static int s_dm_last_r; static uint32_t s_dm_last_ack, s_dm_last_est;   // [CMP] the last send's result (mesh task)
static uint32_t send_dm_msg(const uint8_t pub[6], const char *text, uint8_t tries, uint32_t resend_ms) {
    uint32_t ack = 0, est = 0;
    s_mesh->cap_on = true; s_mesh->cap_got = false;
    int li = s_mesh->labelDm(pub);                                      // [RX] what the sent log calls it
    int r = s_mesh->sendDm(pub, text, ack, est, tries);                 // attempt number = resend count (max 3)
    if (r == MSG_SEND_FAILED) s_mesh->lab[li].used = false;             // nothing went out
    s_dm_last_r = r; s_dm_last_ack = ack; s_dm_last_est = est;
    s_mesh->cap_on = false;
    bool got = r == MSG_SEND_SENT_FLOOD && s_mesh->cap_got;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    hx_msg_t *m = msg_push_locked();
    m->kind = HX_MSG_DM; memcpy(m->peer, pub, 6); m->outgoing = true; m->t = s_rtc.getCurrentTime(); m->ack = ack;
    m->state = r == MSG_SEND_FAILED ? HX_ST_FAILED : HX_ST_SENT;
    if (m->state == HX_ST_SENT) { uint32_t due = ms_now() + (est < 5000 ? 5000 : est > 600000 ? 600000 : est); m->ack_due_ms = due ? due : 1; }
    memcpy(m->from, s_mesh->node_name, HX_NAME_MAX); snprintf(m->text, sizeof m->text, "%s", text);
    m->tries = tries; m->resend_ms = resend_ms;
    our_pk(m, r == MSG_SEND_SENT_DIRECT ? ROUTE_TYPE_DIRECT : ROUTE_TYPE_FLOOD, PAYLOAD_TYPE_TXT_MSG); if (got) { m->pk.len = s_mesh->cap_len; memcpy(m->pk.hash, s_mesh->cap_hash, 8); }
    uint32_t id = m->id;
    if (r != MSG_SEND_FAILED) s_mesh->lab[li].msg_id = id;              // direct DMs get their hash when they go out
    bump_msgs();
    xSemaphoreGive(s_lock);
    if (got) s_mesh->track(id, s_mesh->cap_hash);
    return id;
}
// Chat send limiter (node_util.h), under s_lock so the UI can ask how long to wait. Mesh task decides.
static hx_chat_rl_t s_chat_rl;
static bool chat_take(void) {                                   // true = may send now (and counted)
    uint32_t now = ms_now(); if (!now) now = 1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = hx_chat_wait(&s_chat_rl, now) == 0;
    if (ok) hx_chat_note(&s_chat_rl, now);
    xSemaphoreGive(s_lock);
    return ok;
}
extern "C" uint32_t hx_chat_wait_ms(void) {
    uint32_t now = ms_now(); if (!now) now = 1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t w = hx_chat_wait(&s_chat_rl, now);
    xSemaphoreGive(s_lock);
    return w;
}
// A send the limiter refused: keep the text in the history as failed, so the user sees it and can resend later.
static void chat_refused(uint8_t kind, int chan, const uint8_t *pub, const char *text) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    hx_msg_t *m = msg_push_locked();
    m->kind = kind; m->chan = (int8_t)chan; if (pub) memcpy(m->peer, pub, 6); m->outgoing = true;
    m->t = s_rtc.getCurrentTime(); m->state = HX_ST_FAILED;
    memcpy(m->from, s_mesh->node_name, HX_NAME_MAX); snprintf(m->text, sizeof m->text, "%s", text);
    bump_msgs();
    xSemaphoreGive(s_lock);
}
// User-initiated resend. Checked here, on the mesh task, whatever the UI did: own message, not resent in the
// last 10 s, a DM not still waiting for its ACK. Sends once; never loops.
static void do_resend(uint32_t id, bool reset_path) {
    hx_msg_t o = {}; bool ok = false; uint32_t now = ms_now(); if (!now) now = 1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    hx_msg_t *m = msg_find_locked(id);
    if (m && m->outgoing && m->text[0] && !(m->resend_ms && now - m->resend_ms < HX_RESEND_GAP_MS) &&
        !(m->kind == HX_MSG_DM && m->state == HX_ST_SENT)) { o = *m; ok = true; }
    xSemaphoreGive(s_lock);
    if (!ok || !chat_take()) return;                                // limiter: the original stays as it was (no 10 s wait)
    xSemaphoreTake(s_lock, portMAX_DELAY);                          // only this task resends: nothing changed meanwhile
    if ((m = msg_find_locked(id)) != NULL) m->resend_ms = now;
    xSemaphoreGive(s_lock);
    uint8_t tries = o.tries < 250 ? o.tries + 1 : 250;
    if (o.kind == HX_MSG_CHAN) send_chan_msg(o.chan, o.text, tries, now);
    else { if (reset_path) s_mesh->resetPath(o.peer); send_dm_msg(o.peer, o.text, tries, now); }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if ((m = msg_find_locked(id)) != NULL) { m->resent = true; bump_msgs(); }
    xSemaphoreGive(s_lock);
}
// ---- TRACE / DISCOVER commands: payload in text[] (n, then path bytes), code size in 'chan' ----
#define C_TRACE 0x41
#define C_TRACE_CONTACT 0x42
#define C_DISCOVER 0x43
extern "C" void hx_cmd_trace(const uint8_t *path, int n, int hs) {
    if (!path || n < 1 || n > HX_TRACE_MAX || (hs != 1 && hs != 2)) return;
    cmd_t c = {}; c.op = C_TRACE; c.chan = (int8_t)hs; c.text[0] = (char)n; memcpy(c.text + 1, path, n * hs); post(c);
}
extern "C" void hx_cmd_trace_contact(const uint8_t pub6[6]) { cmd_t c = {}; c.op = C_TRACE_CONTACT; memcpy(c.pub, pub6, 6); post(c); }
extern "C" void hx_cmd_discover(void) { cmd_t c = {}; c.op = C_DISCOVER; post(c); }

// ---- radio settings ----
#define C_RADIO 0x44                                     // payload: hx_radio_cfg_t in text[]
static_assert(sizeof(hx_radio_cfg_t) <= HX_TEXT_MAX, "radio settings must fit a command");
static hx_radio_cfg_t s_rpend; static bool s_rpend_on; static uint32_t s_rpend_ms;   // mesh task only
static volatile uint32_t s_radio_seq;
static bool s_radio_saved;                               // false: never chosen (the UI suggests picking a preset)
extern "C" bool hx_radio_chosen(void) { return s_radio_saved || __atomic_load_n(&s_radio_seq, __ATOMIC_RELAXED) > 1; }                    // +1 each time new settings are in use (UI watches it)
static bool radio_load(hx_radio_cfg_t *c) {
    nvs_handle_t h; size_t n = sizeof *c;
    if (nvs_open("hxnode", NVS_READONLY, &h) != ESP_OK) return false;
    bool ok = nvs_get_blob(h, "radio", c, &n) == ESP_OK && n == sizeof *c;
    nvs_close(h);
    char err[96];
    if (ok && !hx_radio_check(c, err, sizeof err)) { ESP_LOGW(TAG, "saved radio settings ignored: %s", err); ok = false; }
    return ok;
}
static void radio_save(const hx_radio_cfg_t &c) {
    nvs_handle_t h;
    if (nvs_open("hxnode", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "radio", &c, sizeof c); nvs_commit(h); nvs_close(h);
}
static void radio_publish(const hx_radio_cfg_t &c) {   // into the status snapshot (caller holds no lock)
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_rcfg = c;
    s_st.freq = c.freq; s_st.bw = c.bw; s_st.sf = c.sf; s_st.cr = c.cr; s_st.tx_power = c.tx; s_st.path_hash = c.path_hash;
    s_st.preset = c.preset;
    xSemaphoreGive(s_lock);
    s_path_hash = c.path_hash;
    __atomic_add_fetch(&s_radio_seq, 1, __ATOMIC_RELAXED);
}
extern "C" void hx_radio_get(hx_radio_cfg_t *out) { xSemaphoreTake(s_lock, portMAX_DELAY); *out = s_rcfg; xSemaphoreGive(s_lock); }
extern "C" uint32_t hx_radio_seq(void) { return __atomic_load_n(&s_radio_seq, __ATOMIC_RELAXED); }
extern "C" bool hx_radio_set(const hx_radio_cfg_t *c, char *err, size_t n) {
    if (!hx_radio_check(c, err, n)) return false;
    cmd_t m = {}; m.op = C_RADIO; memcpy(m.text, c, sizeof *c);
    if (!post(m)) { if (err && n) snprintf(err, n, "Radio is busy, try again"); return false; }
    return true;
}
// mesh task: retune when the radio is quiet, or after 10 s anyway (a packet in flight is then lost, not the setting)
static void radio_poll(void) {
    if (!s_rpend_on) return;
    if (!s_radio_drv.quiet() && (int32_t)(ms_now() - s_rpend_ms) < 10000) return;
    s_rpend_on = false;
    s_radio_drv.apply(s_rpend);
    radio_save(s_rpend);
    radio_publish(s_rpend);
    ESP_LOGI(TAG, "radio now %.3f MHz / %.1f kHz / SF%u / CR%u, %d dBm, %u-byte path hashes",
             (double)s_rpend.freq, (double)s_rpend.bw, s_rpend.sf, s_rpend.cr, s_rpend.tx, s_rpend.path_hash);
}
static void tr_result(uint8_t state) {                    // a trace that never went out
    xSemaphoreTake(s_lock, portMAX_DELAY); s_tr.state = state; s_tr.n = 0; s_tr.snr_n = 0; s_tr.seq++; xSemaphoreGive(s_lock);
}
static void do_trace(const cmd_t &c) {
    uint32_t now = ms_now(); if (!now) now = 1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool busy = (s_tr.t_start_ms && now - s_tr.t_start_ms < HX_TRACE_GAP_MS) ||
                (s_tr.state == HX_TR_WAIT && now - s_tr.t_start_ms <= s_tr.timeout_ms);   // still waiting for the last one
    xSemaphoreGive(s_lock);
    if (busy) return;                                     // one per 15 s; the UI says so before posting
    uint8_t path[HX_TRACE_MAX * 2]; int n = 0, hs = 0;
    if (c.op == C_TRACE) {
        n = (uint8_t)c.text[0]; hs = c.chan;
        if (n < 1 || n > HX_TRACE_MAX || (hs != 1 && hs != 2)) return;
        memcpy(path, c.text + 1, n * hs);
    } else {
        uint8_t st = s_mesh->contactTracePath(c.pub, path, n, hs);
        if (st != HX_TR_WAIT) { tr_result(st); return; }
    }
    uint32_t to = 0;
    if (!s_mesh->sendTrace(path, n * hs, hs, to)) { tr_result(HX_TR_FAILED); return; }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_tr.state = HX_TR_WAIT; s_tr.hs = (uint8_t)hs; s_tr.n = (uint8_t)n; memcpy(s_tr.path, path, n * hs);
    s_tr.snr_n = 0; s_tr.t_start_ms = now; s_tr.timeout_ms = to; s_tr.rtt_ms = 0; s_tr.seq++;
    xSemaphoreGive(s_lock);
}
static void do_discover(void) {
    uint32_t now = ms_now(); if (!now) now = 1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool busy = s_dc.t_sent_ms && now - s_dc.t_sent_ms < HX_DISC_GAP_MS;
    xSemaphoreGive(s_lock);
    if (busy || !s_mesh->sendDiscover()) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_dc.n = 0; s_dc.sent = true; s_dc.t_sent_ms = now; s_dc.seq++;
    xSemaphoreGive(s_lock);
}
extern "C" void hx_get_trace(hx_trace_t *o) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_tr.state == HX_TR_WAIT && ms_now() - s_tr.t_start_ms > s_tr.timeout_ms) { s_tr.state = HX_TR_TIMEOUT; s_tr.seq++; }
    *o = s_tr;
    xSemaphoreGive(s_lock);
}
extern "C" void hx_get_discover(hx_disc_res_t *o) { xSemaphoreTake(s_lock, portMAX_DELAY); *o = s_dc; xSemaphoreGive(s_lock); }
extern "C" uint32_t hx_sent_version(void) { return __atomic_load_n(&s_ver_sent, __ATOMIC_RELAXED); }   // [RX]
extern "C" int hx_get_sent(rx_sent_t *out, int max) {
    if (!out || max <= 0 || !s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY); int n = rx_sent_copy(&s_sent, out, max); xSemaphoreGive(s_lock);
    return n;
}
extern "C" uint32_t hx_heard_version(void) { return __atomic_load_n(&s_ver_heard, __ATOMIC_RELAXED); }
extern "C" int hx_get_heard(hx_heard_t *out, int max) {
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int k = 0; k < s_msg_count && n < max; k++) {               // newest first; reads a few fields, copies ~16 B each
        const hx_msg_t *m = &s_msgs[(s_msg_head - 1 - k + HX_MSG_HIST) % HX_MSG_HIST];
        if (!m->outgoing || !m->heard) continue;
        hx_heard_t *h = &out[n++];
        h->id = m->id; h->heard = m->heard; h->heard_n = m->heard_n; memcpy(h->heard_by, m->heard_by, sizeof h->heard_by);
    }
    xSemaphoreGive(s_lock);
    return n;
}
// ==== [/B] ====

// Advert limits (see the table at the top): written by the mesh task, read by the UI through hx_advert_wait_ms.
// One wait for both kinds: 60 s after a flood advert, 10 s after a zero-hop one, whichever was sent last. The kind
// rides in the low 2 bits of the time (1 = zero hop, 2 = flood; 0 = none since boot), so one 32-bit word holds both
// and a reader never sees a new time with an old kind. Losing 3 ms of the time doesn't matter here.
static uint32_t s_adv;
static uint32_t advert_wait(bool) {
    uint32_t v = __atomic_load_n(&s_adv, __ATOMIC_RELAXED);
    if (!v) return 0;
    uint32_t last = v & ~3u, gap = (v & 3u) == 2 ? HX_ADV_FLOOD_GAP_MS : HX_ADV_ZH_GAP_MS, el = ms_now() - last;
    return el < gap ? gap - el : 0;
}
extern "C" uint32_t hx_advert_wait_ms(bool flood) { return advert_wait(flood); }

static void cmp_open(bool on);                          // [CMP]
static void handle(const cmd_t &c) {
    char text[HX_TEXT_MAX]; memcpy(text, c.text, sizeof text); text[sizeof text - 1] = 0;
    if (c.op == C_RESEND) { uint32_t id; memcpy(&id, c.text, 4); do_resend(id, c.flag); return; }   // [B]
    if (c.op == C_TRACE || c.op == C_TRACE_CONTACT) { do_trace(c); return; }                      // [B]
    if (c.op == C_DISCOVER) { do_discover(); return; }                                             // [B]
    if (c.op == 0x45) { cmp_open(c.flag); return; }                                                 // [CMP] C_CMP
    if (c.op == C_RADIO) {                               // checked again here: the queue is the trust boundary
        hx_radio_cfg_t r; memcpy(&r, c.text, sizeof r); char err[96];
        if (!hx_radio_check(&r, err, sizeof err)) { ESP_LOGW(TAG, "radio change refused: %s", err); return; }
        s_rpend = r; s_rpend_on = true; s_rpend_ms = ms_now(); radio_poll(); return;
    }
    switch (c.op) {
    case C_ADVERT: {                                   // the GPS task writes the position under s_lock (doubles can tear)
        if (advert_wait(c.flag)) break;                // a double tap must not send twice
        xSemaphoreTake(s_lock, portMAX_DELAY); bool hp = s_have_pos; double la = s_lat, lo = s_lon; xSemaphoreGive(s_lock);
        if (s_mesh->advert(c.flag, hp && hx_get_share_pos(), la, lo)) {   // only a real send starts the wait
            __atomic_store_n(&s_adv, (ms_now() & ~3u) | (c.flag ? 2u : 1u), __ATOMIC_RELAXED);
        }
        break; }
    case C_NAME: s_mesh->setName(text); break;
    case C_TAG: s_mesh->addHashtag(text); if (s_mesh->channels_dirty) s_mesh->saveChannels(); break;
    case C_PRIV: s_mesh->addPrivate(text, c.key); if (s_mesh->channels_dirty) s_mesh->saveChannels(); break;
    case C_CHDEL: s_mesh->removeChannel(text); if (s_mesh->channels_dirty) s_mesh->saveChannels(); break;
    case C_NEWID: s_newid = s_mesh->newIdentity() ? HX_NEWID_SAVED : HX_NEWID_FAILED; break;
    case C_SAVE: if (s_mesh->contacts_dirty) s_mesh->saveContacts(); if (s_mesh->channels_dirty) s_mesh->saveChannels(); break;
    case C_CHAN: if (text[0]) { if (chat_take()) send_chan_msg(c.chan, text, 0, 0); else chat_refused(HX_MSG_CHAN, c.chan, NULL, text); } break;   // [B]
    case C_DM: if (text[0]) { if (chat_take()) send_dm_msg(c.pub, text, 0, 0); else chat_refused(HX_MSG_DM, 0, c.pub, text); } break;
    }
}

// ==== [A] rolling airtime ====
// 60-slot rolling sums of a growing counter (MeshCore's airtime totals are unsigned long, so deltas use unsigned
// arithmetic and a 32-bit wrap still gives the right difference). Mesh task only; results go into s_st under the lock.
typedef struct { uint32_t slot[60], sum, last, cur; } roll60_t;
static uint32_t roll60(roll60_t *r, uint32_t total, uint32_t idx) {
    uint32_t d = total - r->last;
    r->last = total;
    if (idx != r->cur) {                                     // clear the slots of the periods that passed
        uint32_t gap = idx - r->cur; if (gap > 60) gap = 60;
        for (uint32_t k = 1; k <= gap; k++) { uint32_t i = (r->cur + k) % 60; r->sum -= r->slot[i]; r->slot[i] = 0; }
        r->cur = idx;
    }
    r->slot[idx % 60] += d; r->sum += d;
    return r->sum;
}
static roll60_t s_at_roll, s_busy_roll;
// Our TX airtime over the last hour (one-minute slots), and channel busy over the last minute (one-second slots:
// our TX plus the time-on-air of every packet we decoded, the same figure Meshtastic calls channel utilization).
static void airtime_roll(uint32_t tx_ms, uint32_t rx_ms, uint64_t now_ms) {
    uint32_t up_s = (uint32_t)(now_ms / 1000);
    s_st.airtime_1h_ms = roll60(&s_at_roll, tx_ms, up_s / 60);
    s_st.window_s = up_s < 3600 ? up_s : 3540 + up_s % 60;   // 59 full minutes plus the current one
    s_st.chan_busy_ms = roll60(&s_busy_roll, tx_ms + rx_ms, up_s);
    s_st.chan_window_ms = now_ms < 60000 ? (uint32_t)now_ms : 59000 + (uint32_t)(now_ms % 1000);
}
// ==== [/A] ====

void hx_contacts_refresh(void);
static void dm_timeouts(void);
#include "companion.inc"                              // [CMP] companion protocol on the J10 port

static void mesh_task(void *) {
    int64_t t_save = esp_timer_get_time(), t_ref = 0;
    uint32_t seen = (uint32_t)-1;
    hx_contacts_refresh();
    for (;;) {
        cmd_t c;
        while (xQueueReceive(s_q, &c, 0) == pdTRUE) { handle(c); memset(c.key, 0, sizeof c.key); }
        if (s_gps_time) {
            uint32_t old = s_rtc.getCurrentTime(), nt = s_gps_time; s_gps_time = 0;
            bool first = !s_st.clock_set;                         // only this task writes clock_set
            s_rtc.setCurrentTime(nt);
            if (first && old < 1700000000u) s_mesh->shiftEarlyTimes(1700000000u, (int64_t)nt - (int64_t)old);
            xSemaphoreTake(s_lock, portMAX_DELAY); s_st.clock_set = true; xSemaphoreGive(s_lock);
        }
        s_mesh->loop();
        radio_poll();
        cmp_poll();                                       // [CMP] companion port
        repstat_tick();                                   // [R]
        static int64_t t_dm;
        if (esp_timer_get_time() - t_dm > 500000) { t_dm = esp_timer_get_time(); dm_timeouts(); }
        s_rtc.tick();
        ft_mesh_poll();                                   // [FT] field test session (cheap when idle)
        int64_t now = esp_timer_get_time();
        uint32_t chg = hx_change_counter();
        if (now - t_ref > 1000000 && seen != chg) { t_ref = now; seen = chg; hx_contacts_refresh(); }
        if (now - t_save > 30000000) {                  // persist at most every 30 s (flash wear)
            t_save = now;
            if (s_mesh->contacts_dirty) s_mesh->saveContacts();
            if (s_mesh->channels_dirty) s_mesh->saveChannels();
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        memcpy(s_st.name, s_mesh->node_name, HX_NAME_MAX); s_st.named = s_mesh->node_name[0] != 0;
        s_st.rx = s_radio_drv.getPacketsRecv(); s_st.tx = s_radio_drv.getPacketsSent(); s_st.rx_err = s_radio_drv.getPacketsRecvErrors();
        s_st.rx_err_weak = s_radio_drv.err_weak; s_st.rx_err_strong = s_radio_drv.err_strong;
        s_st.noise_floor = (int16_t)s_radio_drv.getNoiseFloor(); s_st.airtime_ms = (uint32_t)s_mesh->getTotalAirTime();
        s_st.uptime_s = (uint32_t)(now / 1000000); s_st.clock = s_rtc.getCurrentTime();
        airtime_roll(s_st.airtime_ms, (uint32_t)s_mesh->getReceiveAirTime(), (uint64_t)(now / 1000));   // [A]
        xSemaphoreGive(s_lock);
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

extern "C" bool hx_node_start(void) {
    s_lock = xSemaphoreCreateMutex();
    s_q = xQueueCreate(16, sizeof(cmd_t));
    hx_radio_cfg_t rc;
    bool saved = radio_load(&rc);
    if (!saved) rc = hx_radio_default();                  // SMF, what every Console ran before presets
    s_radio_saved = saved;
    radio_publish(rc);
    if (!s_radio.std_init(NULL)) { ESP_LOGE(TAG, "SX1262 init failed"); return false; }
    s_st.radio_ok = true;
    s_mesh = new HxMesh(s_radio_drv, s_ms, s_rng, s_rtc, s_pool, s_tables);
    s_mesh->beginNode();                                  // Dispatcher::begin() starts the radio driver
    s_radio_drv.apply(rc);                                // the build-time LORA_* values are only a starting point
    mesh::Utils::toHex(s_st.pub_hex, s_mesh->self_id.pub_key, 8);
    ESP_LOGI(TAG, "node %s ready, id %s, %s %.3f/%.1f/SF%d/CR%d, %d dBm, %d-byte path hashes%s",
             s_mesh->node_name[0] ? s_mesh->node_name : "(unnamed)", s_st.pub_hex,
             rc.preset < HX_PRESET_N ? HX_PRESETS[rc.preset].tag : "custom", (double)rc.freq, (double)rc.bw, rc.sf, rc.cr, rc.tx, rc.path_hash,
             saved ? "" : " (default)");
    hx_get_share_pos();                                   // load the privacy setting now: the lazy load never races a UI write
    block_load();                                         // blocked senders, before the first message can arrive
    cmp_start();                                          // [CMP] companion port (opens only if the owner turned it on)
    xTaskCreatePinnedToCore(mesh_task, "mesh", 12288, NULL, 6, NULL, 1);
    return true;
}

// ---------------- snapshot reads ----------------
extern "C" void hx_get_status(hx_status_t *o) { xSemaphoreTake(s_lock, portMAX_DELAY); *o = s_st; xSemaphoreGive(s_lock); }
extern "C" uint32_t hx_change_counter(void) { return __atomic_load_n(&s_changes, __ATOMIC_RELAXED); }
// Every DM still waiting past its own ACK deadline is marked failed (mesh task, twice a second). MeshCore's single
// timer could only fail the newest one, leaving an earlier unanswered DM "sent" for good (and never resendable).
static void dm_timeouts(void) {
    uint32_t now = ms_now(); bool any = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int k = 0; k < s_msg_count; k++) {
        hx_msg_t *m = &s_msgs[(s_msg_head - 1 - k + HX_MSG_HIST) % HX_MSG_HIST];
        if (m->state == HX_ST_SENT && m->ack_due_ms && (int32_t)(now - m->ack_due_ms) >= 0) { m->state = HX_ST_FAILED; any = true; }
    }
    if (any) bump_msgs();
    xSemaphoreGive(s_lock);
}
extern "C" uint32_t hx_msgs_version(void) { return __atomic_load_n(&s_ver_msgs, __ATOMIC_RELAXED); }
extern "C" uint32_t hx_contacts_version(void) { return __atomic_load_n(&s_ver_contacts, __ATOMIC_RELAXED); }

extern "C" int hx_get_messages(hx_msg_t *out, int max, uint32_t since) {
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = s_msg_count - 1; i >= 0 && n < max; i--) {                 // oldest first
        const hx_msg_t *m = &s_msgs[(s_msg_head + HX_MSG_HIST - 1 - i) % HX_MSG_HIST];
        if (m->id > since) out[n++] = *m;
    }
    xSemaphoreGive(s_lock);
    return n;
}
extern "C" void hx_set_watch(const uint8_t pub6[][6], int n) {
    if (n < 0) n = 0;
    if (n > HX_WATCH_MAX) n = HX_WATCH_MAX;
    uint8_t w[HX_WATCH_MAX][6]; uint32_t seen[HX_WATCH_MAX] = {0};
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < n; i++) {                                // keep what we already saw for devices still listed
        memcpy(w[i], pub6[i], 6);
        for (int k = 0; k < s_watch_n; k++) if (!memcmp(s_watch[k], pub6[i], 6)) { seen[i] = s_watch_seen[k]; break; }
    }
    memcpy(s_watch, w, sizeof w); memcpy(s_watch_seen, seen, sizeof seen); s_watch_n = n;
    xSemaphoreGive(s_lock);
}
extern "C" void hx_get_watch_seen(const uint8_t pub6[][6], int n, uint32_t *seen) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < n; i++) {
        seen[i] = 0;
        for (int k = 0; k < s_watch_n; k++) if (!memcmp(s_watch[k], pub6[i], 6)) { seen[i] = s_watch_seen[k]; break; }
    }
    xSemaphoreGive(s_lock);
}
extern "C" int hx_get_packets(hx_pkt_t *out, int max) {
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_pkt_count && n < max; i++) out[n++] = s_pkts[(s_pkt_head + HX_PKT_HIST - 1 - i) % HX_PKT_HIST];
    xSemaphoreGive(s_lock);
    return n;
}
// Contacts and channels live in MeshCore's tables, which the mesh task owns. Reading them from the UI task
// races with the mesh task, so the UI gets a copy refreshed on the mesh task (see hx_contacts_refresh below).
EXT_RAM_BSS_ATTR static hx_contact_t s_cc[HX_UI_CONTACTS]; static int s_cc_n;
static char s_ch[HX_UI_CHANNELS][HX_NAME_MAX]; static int s_ch_n;
extern "C" int hx_get_contacts(hx_contact_t *out, int max) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_cc_n < max ? s_cc_n : max; memcpy(out, s_cc, n * sizeof(hx_contact_t));
    xSemaphoreGive(s_lock);
    return n;
}
extern "C" int hx_get_channels(char names[][HX_NAME_MAX], int max) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_ch_n < max ? s_ch_n : max; memcpy(names, s_ch, n * HX_NAME_MAX);
    xSemaphoreGive(s_lock);
    return n;
}
// newest first; equal times by key so the order is the same on every refresh (the UI lists don't shuffle)
static int cmp_newest(const void *a, const void *b) {
    const hx_contact_t *x = (const hx_contact_t *)a, *y = (const hx_contact_t *)b;
    if (x->last_heard != y->last_heard) return x->last_heard < y->last_heard ? 1 : -1;
    return memcmp(x->pub, y->pub, 6);
}
// called from mesh_task context only
void hx_contacts_refresh(void) {
    EXT_RAM_BSS_ATTR static hx_contact_t tmp[HX_UI_CONTACTS]; int n = 0; ContactInfo c;
    for (int i = MAX_ANON_CONTACTS; i < s_mesh->getTotalContactSlots() && n < HX_UI_CONTACTS; i++) {
        if (!s_mesh->getContactByIdx(i, c)) continue;
        hx_contact_t *o = &tmp[n++];
        memcpy(o->pub, c.id.pub_key, 6); clean_text(o->name, sizeof o->name, c.name);
        o->type = c.type; o->path_len = c.out_path_len; o->last_heard = c.lastmod; o->lat = c.gps_lat; o->lon = c.gps_lon;
        hh_t *e = hh_get(o->pub, true);                                       // [C] heard history (entry kept for relay matching)
        e->relays = c.type == 2 || c.type == 3;
        o->heard_bits = e->bits; o->heard_hour = e->hour;
    }
    qsort(tmp, (size_t)n, sizeof tmp[0], cmp_newest);   // was an insertion sort: ~30k 60-byte moves per refresh at 350 contacts
    char ch[HX_UI_CHANNELS][HX_NAME_MAX]; int cn = 0; ChannelDetails d;
    for (int i = 0; i < MAX_GROUP_CHANNELS && cn < HX_UI_CHANNELS; i++) if (s_mesh->getChannel(i, d) && d.name[0]) clean_text(ch[cn++], HX_NAME_MAX, d.name);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_cc, tmp, n * sizeof(hx_contact_t)); s_cc_n = n;
    memcpy(s_ch, ch, sizeof ch); s_ch_n = cn;
    xSemaphoreGive(s_lock);
}
