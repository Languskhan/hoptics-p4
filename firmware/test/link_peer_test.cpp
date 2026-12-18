// Hoptics Link end to end: this console-side code (link_fmt.h) against the reference board (tools/hxlink_peer.py)
// over real sockets on this machine. argv: tcp port.
#include <string>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "../main/link_fmt.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static char buf[8192];
static int get(int port, const char *path, const char **body, size_t *bl, char mac[65]) {
    int s = socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_port = htons(port); inet_aton("127.0.0.1", &a.sin_addr);
    if (connect(s, (sockaddr *)&a, sizeof a)) { close(s); return -2; }
    std::string rq = std::string("GET ") + path + " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"; send(s, rq.data(), rq.size(), 0);
    size_t n = 0; ssize_t k; while (n < sizeof buf - 1 && (k = recv(s, buf + n, sizeof buf - 1 - n, 0)) > 0) n += (size_t)k;
    close(s); buf[n] = 0; return link_http_parse(buf, n, body, bl, mac);
}
static std::string req(const uint8_t key[32], const char *cid, const char *nonce) {
    char m[64], h[65]; uint8_t mac[32]; snprintf(m, sizeof m, "req|%s|%s", cid, nonce); link_hmac(key, 32, m, strlen(m), mac); link_hex(mac, 32, h);
    return std::string("/hxlink/v1/status?c=") + cid + "&n=" + nonce + "&m=" + h;
}
int main(int argc, char **argv) {
    int port = argc > 1 ? atoi(argv[1]) : 0;
    int u = socket(AF_INET, SOCK_DGRAM, 0); timeval tv = {3, 0}; setsockopt(u, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    sockaddr_in to = {}; to.sin_family = AF_INET; to.sin_port = htons(LINK_PORT); inet_aton("127.0.0.1", &to.sin_addr);
    sendto(u, "HXL1?", 5, 0, (sockaddr *)&to, sizeof to);
    char hb[600]; ssize_t hn = recv(u, hb, sizeof hb, 0); close(u);
    link_hello_t h; CHECK(hn > 0 && link_parse_hello(hb, (size_t)hn, &h) && h.port == port && !strcmp(h.id, "a1b2c3d4e5f6") && !strcmp(h.name, "TEST_G3"));
    char norm[17]; uint8_t key[32]; CHECK(link_code_norm("K7QM-2HXA-9PRD-W4RT", norm) && link_key(norm, key));
    const char *body; size_t bl; char rmac[65];
    const char *nonce = "00112233445566778899aabbccddeeff";
    int code = get(port, req(key, "0a0b0c0d0e0f", nonce).c_str(), &body, &bl, rmac);
    CHECK(code == 200);
    std::string sig = std::string("rsp|") + nonce + "|" + std::string(body ? body : "", bl); uint8_t mac[32];
    link_hmac(key, 32, sig.data(), sig.size(), mac); CHECK(link_mac_eq(rmac, mac));
    link_stat_t st; CHECK(link_parse_status(body, bl, &st) && !strcmp(st.name, "TEST_G3") && (st.has & LS_UP));
    CHECK(get(port, req(key, "0a0b0c0d0e0f", nonce).c_str(), &body, &bl, rmac) == 409);              // same nonce again
    uint8_t wrong[32]; link_key("0000000000000000", wrong);
    CHECK(get(port, req(wrong, "0a0b0c0d0e0f", "ffeeddccbbaa99887766554433221100").c_str(), &body, &bl, rmac) == 401);
    CHECK(get(port, "/hxlink/v1/status?c=0a0b0c0d0e0f&n=1&m=2", &body, &bl, rmac) == 404);
    CHECK(get(port, "/../etc/passwd", &body, &bl, rmac) == 404);
    printf(fails ? "link end to end: %d FAILED\n" : "link end to end: all passed\n", fails);
    return fails != 0;
}
