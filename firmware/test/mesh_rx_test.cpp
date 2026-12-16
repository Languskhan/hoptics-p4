// Host test: the vendored MeshCore receive path (Mesh::onRecvPacket) against hostile packets, under ASan/UBSan.
// Covers the HOPTICS PATCH bounds checks in Mesh.cpp: a PATH return whose path is longer than its decrypted data
// (valid MAC: anyone who shares a key with us can send it), and TRACE packets shorter than their 9-byte header or
// whose next hash would run past the payload. Part 2 runs the chat layer the firmware uses (BaseChatMesh, same
// table sizes) against hostile group texts, DMs, adverts, ACKs and multipart packets with valid MACs/signatures,
// and part 3 throws random packets of every type, route and length at it.
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <RNG.h>                                                   // before MeshCore.h (its SEED_SIZE macro)
#define MAX_CONTACTS 350                                           // as the firmware build (firmware/CMakeLists.txt)
#define MAX_GROUP_CHANNELS 40
#include "Mesh.h"
#include "helpers/BaseChatMesh.h"
// The chat layer is compiled here (run.sh builds only the core), with the table sizes above.
#include "helpers/BaseChatMesh.cpp"
#include "helpers/AdvertDataHelpers.cpp"
#include "helpers/TxtDataHelpers.cpp"

// ---- the small part of Arduino the core needs ----
extern "C" unsigned long millis(void) { return 1000; }
extern "C" unsigned long micros(void) { return 1000000; }
extern "C" void delay(unsigned long) {}
long random(long m) { return m ? (long)(rand() % m) : 0; }
long random(long a, long b) { return b > a ? a + (long)(rand() % (b - a)) : a; }
RNGClass RNG;                                                       // rweather's RNG (key generation only)
RNGClass::RNGClass() : credits(0), firstSave(0), initialized(0), trngPending(0), timer(0), timeout(3600000UL), count(0), trngPosn(0) {}
RNGClass::~RNGClass() {}
void RNGClass::rand(uint8_t *data, size_t len) { for (size_t i = 0; i < len; i++) data[i] = (uint8_t)::rand(); }

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

struct Ms : mesh::MillisecondClock { unsigned long getMillis() override { return 1000; } };
struct Rng : mesh::RNG { void random(uint8_t *d, size_t n) override { for (size_t i = 0; i < n; i++) d[i] = (uint8_t)(i * 7 + 3); } };
struct Rtc : mesh::RTCClock { uint32_t getCurrentTime() override { return 1800000000u; } void setCurrentTime(uint32_t) override {} };
struct Radio : mesh::Radio {
    int recvRaw(uint8_t *, int) override { return 0; }
    uint32_t getEstAirtimeFor(int n) override { return (uint32_t)n * 10; }
    float packetScore(float, int) override { return 1; }
    bool startSendRaw(const uint8_t *, int) override { return true; }
    bool isSendComplete() override { return true; }
    void onSendFinished() override {}
    bool isInRecvMode() const override { return true; }
};
struct Mgr : mesh::PacketManager {
    mesh::Packet pool[4]; bool used[4] = {}; int queued = 0;          // queued = packets handed over for sending
    mesh::Packet *allocNew() override { for (int i = 0; i < 4; i++) if (!used[i]) { used[i] = true; return &pool[i]; } return nullptr; }
    void free(mesh::Packet *p) override { for (int i = 0; i < 4; i++) if (p == &pool[i]) used[i] = false; }
    void queueOutbound(mesh::Packet *p, uint8_t, uint32_t) override { queued++; free(p); }
    mesh::Packet *getNextOutbound(uint32_t) override { return nullptr; }
    int getOutboundCount(uint32_t) const override { return 0; }
    int getOutboundTotal() const override { return 0; }
    int getFreeCount() const override { return 4; }
    mesh::Packet *getOutboundByIdx(int) override { return nullptr; }
    mesh::Packet *removeOutboundByIdx(int) override { return nullptr; }
    void queueInbound(mesh::Packet *p, uint32_t) override { free(p); }
    mesh::Packet *getNextInbound(uint32_t) override { return nullptr; }
};
struct Tables : mesh::MeshTables {
    bool wasSeen(const mesh::Packet *) override { return false; }
    void markSeen(const mesh::Packet *) override {}
    void clear(const mesh::Packet *) override {}
};

static const uint8_t SECRET[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};

struct TestMesh : mesh::Mesh {
    TestMesh(Radio &r, Ms &m, Rng &g, Rtc &c, Mgr &p, Tables &t) : mesh::Mesh(r, m, g, c, p, t) {}
    int path_calls = 0, trace_calls = 0; uint8_t got_extra_len = 0, got_path_len = 0, got_trace_len = 0;
    int searchPeersByHash(const uint8_t *) override { return 1; }
    void getPeerSharedSecret(uint8_t *d, int) override { memcpy(d, SECRET, 32); }
    bool onPeerPathRecv(mesh::Packet *, int, const uint8_t *, uint8_t *path, uint8_t path_len, uint8_t, uint8_t *extra, uint8_t extra_len) override {
        path_calls++; got_extra_len = extra_len; got_path_len = path_len;
        volatile uint8_t sum = 0;                                   // touch every byte handed over (ASan checks them)
        for (int i = 0; i < (path_len & 63) * ((path_len >> 6) + 1); i++) sum += path[i];
        for (int i = 0; i < extra_len; i++) sum += extra[i];
        return false;                                               // no reciprocal path
    }
    void onTraceRecv(mesh::Packet *, uint32_t, uint32_t, uint8_t, const uint8_t *, const uint8_t *hashes, uint8_t len) override {
        trace_calls++; got_trace_len = len;
        volatile uint8_t sum = 0; for (int i = 0; i < len; i++) sum += hashes[i];
    }
    mesh::DispatcherAction rx(mesh::Packet *p) { return onRecvPacket(p); }
};

// A PATH packet from 'us' to 'us' whose encrypted data is the given plaintext (padded to 16 by the cipher).
static void make_path(TestMesh &m, mesh::Packet &p, const uint8_t *plain, int n) {
    memset(&p, 0, sizeof p);
    p.header = (PAYLOAD_TYPE_PATH << PH_TYPE_SHIFT) | ROUTE_TYPE_DIRECT;
    p.path_len = 0;
    int i = 0;
    m.self_id.copyHashTo(&p.payload[i]); i += PATH_HASH_SIZE;       // dest = us
    p.payload[i++] = 0x42;                                          // src hash (searchPeersByHash says it's a peer)
    i += mesh::Utils::encryptThenMAC(SECRET, &p.payload[i], plain, n);
    p.payload_len = (uint16_t)i;
}


// ================= part 2: the chat layer (BaseChatMesh) =================
struct CRng : mesh::RNG {                                           // different bytes on every call (two identities)
    uint32_t x = 12345;
    void random(uint8_t *d, size_t n) override { for (size_t i = 0; i < n; i++) { x = x * 1103515245u + 12345u; d[i] = (uint8_t)(x >> 16); } }
};
struct ChatMesh : BaseChatMesh {
    ChatMesh(Radio &r, Ms &m, CRng &g, Rtc &c, Mgr &p, Tables &t) : BaseChatMesh(r, m, g, c, p, t) {}
    int chan_msgs = 0, chan_data = 0, dms = 0, cli = 0, acks = 0, resp = 0, found = 0; size_t last_len = 0; int last_dlen = -1, last_rlen = -1;
    void onDiscoveredContact(ContactInfo &c, bool, uint8_t, const uint8_t *) override { found++; last_len = strnlen(c.name, sizeof c.name); }
    ContactInfo *processAck(const uint8_t *) override { acks++; return NULL; }
    void onContactPathUpdated(const ContactInfo &) override {}
    void onMessageRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *t) override { dms++; last_len = strlen(t); }
    void onCommandDataRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *) override {}
    void onCLICommandRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *t, char *reply) override { cli++; last_len = strlen(t); reply[0] = 0; }
    void onSignedMessageRecv(const ContactInfo &, mesh::Packet *, uint32_t, const uint8_t *, const char *t) override { dms++; last_len = strlen(t); }
    uint32_t calcFloodTimeoutMillisFor(uint32_t a) const override { return 500 + 16 * a; }
    uint32_t calcDirectTimeoutMillisFor(uint32_t a, uint8_t) const override { return 500 + 6 * a; }
    void onSendTimeout() override {}
    void onChannelMessageRecv(const mesh::GroupChannel &, mesh::Packet *, uint32_t, const char *t) override { chan_msgs++; last_len = strlen(t); }
    void onChannelDataRecv(const mesh::GroupChannel &, mesh::Packet *, uint16_t, const uint8_t *d, size_t n) override {
        chan_data++; last_dlen = (int)n; volatile uint8_t sum = 0; for (size_t i = 0; i < n; i++) sum += d[i];
    }
    uint8_t onContactRequest(const ContactInfo &, uint32_t, const uint8_t *, uint8_t, uint8_t *) override { return 0; }   // as node.cpp
    void onContactResponse(const ContactInfo &, const uint8_t *d, uint8_t n) override {
        resp++; last_rlen = n; volatile uint8_t sum = 0; for (int i = 0; i < n; i++) sum += d[i];
    }
    bool allowPacketForward(const mesh::Packet *) override { return false; }   // as node.cpp: a companion, not a repeater
    mesh::DispatcherAction rx(mesh::Packet *p) { return onRecvPacket(p); }
};

static void hdr(mesh::Packet &p, uint8_t type, uint8_t route) {
    memset(&p, 0, sizeof p);
    p.header = (uint8_t)(type << PH_TYPE_SHIFT | route);
}
// [dest hash][src hash][MAC + data] (TXT_MSG / REQ / RESPONSE / PATH) or [channel hash][MAC + data] (GRP_*)
static void seal(mesh::Packet &p, int at, const uint8_t *secret, const uint8_t *plain, int n) {
    p.payload_len = (uint16_t)(at + mesh::Utils::encryptThenMAC(secret, &p.payload[at], plain, n));
}

static void chat_tests() {
    static Radio r; static Ms ms; static CRng g; static Rtc c; static Mgr mgr; static Tables t;
    static ChatMesh m(r, ms, g, c, mgr, t);                         // ~100 KB of tables: not on the stack
    m.self_id = mesh::LocalIdentity(&g);
    mesh::LocalIdentity alice(&g);
    CHECK(memcmp(alice.pub_key, m.self_id.pub_key, PUB_KEY_SIZE) != 0);
    CHECK(m.addChannel("Public", "izOH6cXN6mrJ5e26oRXNcg==") != NULL);
    ChannelDetails ch; CHECK(m.getChannel(0, ch));
    ContactInfo ci; memset(&ci, 0, sizeof ci);
    ci.id = mesh::Identity(alice.pub_key); strcpy(ci.name, "alice"); ci.type = ADV_TYPE_CHAT; ci.out_path_len = OUT_PATH_UNKNOWN;
    CHECK(m.addContact(ci));
    uint8_t dm_secret[PUB_KEY_SIZE]; m.self_id.calcSharedSecret(dm_secret, alice.pub_key);
    mesh::Packet p; uint8_t d[MAX_PACKET_PAYLOAD];

    // ---- GRP_TXT ----
    // too short to hold a MAC + one block: dropped before any decrypt
    for (int n = 1; n <= 18; n++) { hdr(p, PAYLOAD_TYPE_GRP_TXT, ROUTE_TYPE_FLOOD); p.payload[0] = ch.channel.hash[0]; p.payload_len = (uint16_t)n; m.rx(&p); }
    CHECK(m.chan_msgs == 0);
    // the longest text a packet can carry (176 bytes of data), with no NUL anywhere: a C string of 171 bytes
    memset(d, 'A', sizeof d); d[4] = 0;                              // timestamp 'AAAA', plain text
    hdr(p, PAYLOAD_TYPE_GRP_TXT, ROUTE_TYPE_FLOOD); p.payload[0] = ch.channel.hash[0]; seal(p, 1, ch.channel.secret, d, 176);
    CHECK(p.payload_len == 1 + 2 + 176);
    m.rx(&p);
    CHECK(m.chan_msgs == 1); CHECK(m.last_len == 171);
    // unsupported text type (upper bits of byte 4): dropped
    d[4] = 4 << 2;
    hdr(p, PAYLOAD_TYPE_GRP_TXT, ROUTE_TYPE_FLOOD); p.payload[0] = ch.channel.hash[0]; seal(p, 1, ch.channel.secret, d, 16);
    m.rx(&p); CHECK(m.chan_msgs == 1);
    // ciphertext cut off the end of a block (valid MAC over the rest is impossible): dropped
    d[4] = 0;
    hdr(p, PAYLOAD_TYPE_GRP_TXT, ROUTE_TYPE_FLOOD); p.payload[0] = ch.channel.hash[0]; seal(p, 1, ch.channel.secret, d, 32);
    p.payload_len -= 5; m.rx(&p); CHECK(m.chan_msgs == 1);
    // a wrong channel hash: no channel to try, nothing delivered
    hdr(p, PAYLOAD_TYPE_GRP_TXT, ROUTE_TYPE_FLOOD); p.payload[0] = (uint8_t)(ch.channel.hash[0] + 1); seal(p, 1, ch.channel.secret, d, 32);
    m.rx(&p); CHECK(m.chan_msgs == 1);
    // GRP_DATA: a length byte larger than the data is dropped; one that fits exactly is delivered with that length
    memset(d, 0, sizeof d); d[0] = 1; d[2] = 200;
    hdr(p, PAYLOAD_TYPE_GRP_DATA, ROUTE_TYPE_FLOOD); p.payload[0] = ch.channel.hash[0]; seal(p, 1, ch.channel.secret, d, 32);
    m.rx(&p); CHECK(m.chan_data == 0);
    d[2] = 32 - 3;
    hdr(p, PAYLOAD_TYPE_GRP_DATA, ROUTE_TYPE_FLOOD); p.payload[0] = ch.channel.hash[0]; seal(p, 1, ch.channel.secret, d, 32);
    m.rx(&p); CHECK(m.chan_data == 1); CHECK(m.last_dlen == 29);

    // ---- TXT_MSG / REQ from a contact ----
    // the longest DM, no NUL: delivered as 171 bytes; the ACK goes back once (a path return: it came by flood)
    memset(d, 'B', sizeof d); d[4] = 0;
    hdr(p, PAYLOAD_TYPE_TXT_MSG, ROUTE_TYPE_FLOOD); p.payload[0] = m.self_id.pub_key[0]; p.payload[1] = alice.pub_key[0];
    seal(p, 2, dm_secret, d, 176);
    int q0 = mgr.queued;
    m.rx(&p);
    CHECK(m.dms == 1); CHECK(m.last_len == 171); CHECK(mgr.queued == q0 + 1);
    // a CLI command: handed to the callback (which never answers), nothing sent
    memset(d, 0, sizeof d); d[4] = TXT_TYPE_CLI_COMMAND << 2; strcpy((char *)d + 5, "set name pwned");
    hdr(p, PAYLOAD_TYPE_TXT_MSG, ROUTE_TYPE_FLOOD); p.payload[0] = m.self_id.pub_key[0]; p.payload[1] = alice.pub_key[0];
    seal(p, 2, dm_secret, d, 32);
    q0 = mgr.queued; m.rx(&p);
    CHECK(m.cli == 1); CHECK(mgr.queued == q0);
    // a request: we answer nothing (0 bytes), so nothing is sent
    memset(d, 0, sizeof d); d[4] = REQ_TYPE_GET_STATUS;
    hdr(p, PAYLOAD_TYPE_REQ, ROUTE_TYPE_DIRECT); p.payload[0] = m.self_id.pub_key[0]; p.payload[1] = alice.pub_key[0];
    seal(p, 2, dm_secret, d, 16);
    q0 = mgr.queued; m.rx(&p); CHECK(mgr.queued == q0);
    // TXT_MSG / RESPONSE too short for MAC + data: dropped
    for (int n = 1; n <= 4; n++) { hdr(p, PAYLOAD_TYPE_TXT_MSG, ROUTE_TYPE_FLOOD); p.payload[0] = m.self_id.pub_key[0]; p.payload[1] = alice.pub_key[0]; p.payload_len = (uint16_t)n; m.rx(&p); }
    CHECK(m.dms == 1);
    // a RESPONSE from the contact is handed over with its (padded) length
    memset(d, 7, sizeof d);
    hdr(p, PAYLOAD_TYPE_RESPONSE, ROUTE_TYPE_DIRECT); p.payload[0] = m.self_id.pub_key[0]; p.payload[1] = alice.pub_key[0];
    seal(p, 2, dm_secret, d, 64);
    m.rx(&p); CHECK(m.resp == 1); CHECK(m.last_rlen == 64);
    // a PATH return whose extra is a RESPONSE: the extra is handed over inside the decrypted data
    memset(d, 0, sizeof d); d[0] = 0x40 | 2; d[1] = 1; d[2] = 2; d[3] = 3; d[4] = 4; d[5] = PAYLOAD_TYPE_RESPONSE;
    hdr(p, PAYLOAD_TYPE_PATH, ROUTE_TYPE_DIRECT); p.payload[0] = m.self_id.pub_key[0]; p.payload[1] = alice.pub_key[0];
    seal(p, 2, dm_secret, d, 32);
    m.rx(&p); CHECK(m.resp == 2); CHECK(m.last_rlen == 32 - 6);

    // ---- ADVERT ----
    auto advert = [&](const uint8_t *app, int n, int sign_n, bool bad_sig) {
        hdr(p, PAYLOAD_TYPE_ADVERT, ROUTE_TYPE_FLOOD);
        static uint32_t ts = 1700000000u; ts++;                     // newer each time (replays are refused)
        uint8_t msg[PUB_KEY_SIZE + 4 + MAX_PACKET_PAYLOAD]; int ml = 0;
        memcpy(msg, alice.pub_key, PUB_KEY_SIZE); ml += PUB_KEY_SIZE; memcpy(msg + ml, &ts, 4); ml += 4; memcpy(msg + ml, app, sign_n); ml += sign_n;
        int i = 0;
        memcpy(p.payload, alice.pub_key, PUB_KEY_SIZE); i += PUB_KEY_SIZE; memcpy(p.payload + i, &ts, 4); i += 4;
        alice.sign(p.payload + i, msg, ml); if (bad_sig) p.payload[i] ^= 1; i += SIGNATURE_SIZE;
        memcpy(p.payload + i, app, n); p.payload_len = (uint16_t)(i + n);
        m.rx(&p);
    };
    uint8_t app[MAX_PACKET_PAYLOAD];
    // app data far over its 32-byte cap (84 bytes), signed over the 32 that count, name with no NUL: the name is cut
    // to 31 bytes and terminated; the rest is ignored
    memset(app, 'N', sizeof app); app[0] = ADV_NAME_MASK | ADV_TYPE_REPEATER;
    int f0 = m.found;
    advert(app, MAX_PACKET_PAYLOAD - 100, MAX_ADVERT_DATA_SIZE, false);
    CHECK(m.found == f0 + 1); CHECK(m.last_len == 31);
    // the same with a bad signature: refused
    advert(app, 40, MAX_ADVERT_DATA_SIZE, true); CHECK(m.found == f0 + 1);
    // every optional field flagged but only the flags byte sent: refused (too short), nothing read past it
    app[0] = ADV_NAME_MASK | ADV_LATLON_MASK | ADV_FEAT1_MASK | ADV_FEAT2_MASK | ADV_TYPE_CHAT;
    advert(app, 1, 1, false); CHECK(m.found == f0 + 1);
    // name flagged, but empty: refused
    app[0] = ADV_NAME_MASK | ADV_TYPE_CHAT; advert(app, 1, 1, false); CHECK(m.found == f0 + 1);
    // no app data at all: refused
    advert(app, 0, 0, false); CHECK(m.found == f0 + 1);
    // shorter than key + time + signature: refused
    for (int n = 1; n < PUB_KEY_SIZE + 4 + SIGNATURE_SIZE; n += 7) { hdr(p, PAYLOAD_TYPE_ADVERT, ROUTE_TYPE_FLOOD); p.payload_len = (uint16_t)n; m.rx(&p); }
    CHECK(m.found == f0 + 1);

    // ---- ACK and MULTIPART ----
    int a0 = m.acks;
    for (int n = 1; n < 4; n++) { hdr(p, PAYLOAD_TYPE_ACK, ROUTE_TYPE_FLOOD); p.payload_len = (uint16_t)n; m.rx(&p); }
    CHECK(m.acks == a0);                                            // under 4 bytes: not an ACK
    hdr(p, PAYLOAD_TYPE_ACK, ROUTE_TYPE_FLOOD); p.payload_len = 4; m.rx(&p); CHECK(m.acks == a0 + 1);
    for (int n = 1; n < 4; n++) {                                   // direct, one hop still ahead ('early' ACK check)
        hdr(p, PAYLOAD_TYPE_ACK, ROUTE_TYPE_DIRECT); p.path_len = 1; p.path[0] = 0x99; p.payload_len = (uint16_t)n; m.rx(&p);
    }
    CHECK(m.acks == a0 + 1);
    for (int n = 1; n <= 4; n++) {                                  // multipart ACK needs 1 + 4 bytes
        hdr(p, PAYLOAD_TYPE_MULTIPART, ROUTE_TYPE_DIRECT); p.payload[0] = 1 << 4 | PAYLOAD_TYPE_ACK; p.payload_len = (uint16_t)n; m.rx(&p);
    }
    CHECK(m.acks == a0 + 1);
    hdr(p, PAYLOAD_TYPE_MULTIPART, ROUTE_TYPE_DIRECT); p.payload[0] = 1 << 4 | PAYLOAD_TYPE_ACK; p.payload_len = 5; m.rx(&p);
    CHECK(m.acks == a0 + 2);
    hdr(p, PAYLOAD_TYPE_MULTIPART, ROUTE_TYPE_DIRECT); p.payload[0] = 1 << 4 | PAYLOAD_TYPE_TXT_MSG; p.payload_len = MAX_PACKET_PAYLOAD; m.rx(&p);
    CHECK(m.acks == a0 + 2);                                        // other multipart types: ignored

    // ---- ANON_REQ / CONTROL: short ones ----
    for (int n = 1; n <= 1 + PUB_KEY_SIZE + 2; n++) { hdr(p, PAYLOAD_TYPE_ANON_REQ, ROUTE_TYPE_FLOOD); p.payload[0] = m.self_id.pub_key[0]; p.payload_len = (uint16_t)n; m.rx(&p); }
    hdr(p, PAYLOAD_TYPE_CONTROL, ROUTE_TYPE_DIRECT); p.payload[0] = 0x90; p.payload_len = 1; m.rx(&p);

    // none of the hostile packets above made us send anything (the DM's ACK was the only reply)
    CHECK(mgr.queued == q0);

    // ================= part 3: random packets of every type, route and length, as the radio hands them over ==========
    srand(7);
    uint8_t raw[256];
    int parsed = 0;
    for (int it = 0; it < 6000; it++) {
        int len = 1 + rand() % 255;
        for (int i = 0; i < len; i++) raw[i] = (uint8_t)rand();
        int ty = it % 16; raw[0] = (uint8_t)(ty << PH_TYPE_SHIFT | (rand() & 3));
        if (len > 1 && (rand() & 1)) raw[(raw[0] & 3) == 0 || (raw[0] & 3) == 3 ? 5 : 1] = (uint8_t)(rand() % 8);   // short paths often
        mesh::Packet *q = mgr.allocNew(); if (!q) { CHECK(false); break; }
        if (q->readFrom(raw, (uint8_t)len)) { parsed++; m.rx(q); }
        mgr.free(q);
    }
    CHECK(parsed > 1000);
}

int main() {
    Radio r; Ms ms; Rng g; Rtc c; Mgr mgr; Tables t;
    TestMesh m(r, ms, g, c, mgr, t);
    m.self_id = mesh::LocalIdentity(&g);

    mesh::Packet p; uint8_t d[64];
    // 1. sane PATH: 3 one-byte hops, then extra type + 4 bytes: handed over whole
    memset(d, 0, sizeof d); d[0] = 3; d[1] = 0xA1; d[2] = 0xA2; d[3] = 0xA3; d[4] = PAYLOAD_TYPE_ACK; d[5] = 9;
    make_path(m, p, d, 9);
    m.rx(&p);
    CHECK(m.path_calls == 1); CHECK(m.got_path_len == 3); CHECK(m.got_extra_len == 16 - 5);

    // 2. hostile PATH: 40 one-byte hops claimed, but only 16 bytes of data: must be dropped (used to wrap extra_len)
    m.path_calls = 0;
    memset(d, 0, sizeof d); d[0] = 40;
    make_path(m, p, d, 16);
    m.rx(&p);
    CHECK(m.path_calls == 0);

    // 3. hostile PATH: 2-byte hashes, 30 of them (60 bytes) in 48 bytes of data: dropped
    memset(d, 0, sizeof d); d[0] = 0x40 | 30;
    make_path(m, p, d, 48);
    m.rx(&p);
    CHECK(m.path_calls == 0);

    // 4. edge: path fills the data exactly up to the extra-type byte (1 + 14 + 1 = 16): accepted, extra_len 0
    memset(d, 0, sizeof d); d[0] = 0x40 | 7; d[15] = PAYLOAD_TYPE_ACK;
    make_path(m, p, d, 16);
    m.rx(&p);
    CHECK(m.path_calls == 1); CHECK(m.got_extra_len == 0);

    // 5. edge: one byte too long (path would end where the extra-type byte should be): dropped
    m.path_calls = 0;
    memset(d, 0, sizeof d); d[0] = 15;
    make_path(m, p, d, 16);
    m.rx(&p);
    CHECK(m.path_calls == 0);

    // 6. TRACE shorter than its 9-byte header (len used to wrap to ~250): dropped, nothing read past the payload
    memset(&p, 0, sizeof p);
    p.header = (PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT) | ROUTE_TYPE_DIRECT;
    for (int n = 0; n < 9; n++) { p.payload_len = (uint16_t)n; p.path_len = 30; m.rx(&p); }
    CHECK(m.trace_calls == 0);

    // 7. TRACE with 8-byte codes whose next code runs past the end of the payload: dropped
    memset(&p, 0, sizeof p);
    p.header = (PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT) | ROUTE_TYPE_DIRECT;
    p.payload[8] = 3;                                               // flags: 8-byte codes
    p.payload_len = MAX_PACKET_PAYLOAD; p.path_len = (MAX_PACKET_PAYLOAD - 9) / 8;   // 21 codes = 168 of 175 bytes
    m.rx(&p);                                                       // offset 168 < 175, but 168 + 8 > 175
    CHECK(m.trace_calls == 0);

    // 8. a TRACE at the end of its path is still delivered (the normal answer to our own trace)
    memset(&p, 0, sizeof p);
    p.header = (PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT) | ROUTE_TYPE_DIRECT;
    p.payload[8] = 1;                                               // 2-byte codes
    p.payload_len = 9 + 6; p.path_len = 3;                          // 3 codes, all answered
    m.rx(&p);
    CHECK(m.trace_calls == 1); CHECK(m.got_trace_len == 6);

    chat_tests();

    printf(fails ? "mesh_rx_test: %d FAILED\n" : "mesh_rx_test: all passed\n", fails);
    return fails ? 1 : 0;
}
