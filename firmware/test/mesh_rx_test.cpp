// Host test: the vendored MeshCore receive path (Mesh::onRecvPacket) against hostile packets, under ASan/UBSan.
// Covers the HOPTICS PATCH bounds checks in Mesh.cpp: a PATH return whose path is longer than its decrypted data
// (valid MAC: anyone who shares a key with us can send it), and TRACE packets shorter than their 9-byte header or
// whose next hash would run past the payload.
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <RNG.h>                                                   // before MeshCore.h (its SEED_SIZE macro)
#include "Mesh.h"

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
    mesh::Packet pool[4]; bool used[4] = {};
    mesh::Packet *allocNew() override { for (int i = 0; i < 4; i++) if (!used[i]) { used[i] = true; return &pool[i]; } return nullptr; }
    void free(mesh::Packet *p) override { for (int i = 0; i < 4; i++) if (p == &pool[i]) used[i] = false; }
    void queueOutbound(mesh::Packet *p, uint8_t, uint32_t) override { free(p); }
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

    printf(fails ? "mesh_rx_test: %d FAILED\n" : "mesh_rx_test: all passed\n", fails);
    return fails ? 1 : 0;
}
