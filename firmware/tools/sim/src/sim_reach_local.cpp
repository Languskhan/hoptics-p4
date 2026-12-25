// Simulator: the console's own side of Reach. The real test store (reach_store.cpp, on the simulated NVS) and a
// fixed sent log, so the Reach page's Sent log tab has something to show.
#include <string.h>
#include "sim.h"
#include "../../../main/reach_store.cpp"

static void by(rx_sent_t *e, uint8_t a, uint8_t b, float snr) { uint8_t c[2] = {a, b}; rx_sent_heard(e, c, 2, rx_snr4(snr)); }
extern "C" uint32_t hx_sent_version(void) { return 1; }
extern "C" int hx_get_sent(rx_sent_t *out, int max) {
    static rx_sent_ring_t r; static bool made;
    if (!made) {
        made = true;
        static const struct { uint8_t ty, rt; const char *what; int heard; } S[] = {
            {4, 1, "Advert (flood)", 5}, {5, 1, "#test", 3}, {2, 2, "DM to Bluffs", 0}, {3, 2, "ACK", 0}, {11, 2, "Who hears me", 0}, {4, 2, "Advert (zero-hop)", 0},
        };
        for (int i = (int)(sizeof S / sizeof S[0]) - 1; i >= 0; i--) {
            rx_sent_t *e = rx_sent_add(&r);
            e->ptype = S[i].ty; e->route = S[i].rt; e->t = 1766600000u + (uint32_t)(6 - i) * 300; e->t_ms = (uint32_t)(6 - i) * 300000;
            snprintf(e->what, sizeof e->what, "%s", S[i].what);
            for (int k = 0; k < 8; k++) e->hash[k] = (uint8_t)(0x3c + 17 * i + 29 * k);
            static const uint8_t C[][2] = {{0xA1, 0x07}, {0x5E, 0x22}, {0xC3, 0x90}};
            for (int h = 0; h < S[i].heard; h++) by(e, C[h % 3][0], C[h % 3][1], 6.5f - 4.25f * (h % 3));
        }
    }
    return rx_sent_copy(&r, out, max);
}
