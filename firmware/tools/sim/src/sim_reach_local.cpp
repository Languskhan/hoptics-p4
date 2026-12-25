// Simulator: the console's own side of Reach. The real test store (reach_store.cpp, on the simulated NVS) and a
// sent log, so the Reach page's Sent log and Test tabs have something to show.
// "set rxsent N": 0 a normal log (default), 1 empty, 2 full: 24 entries, 8 repeaters each, odd names, unknown clock,
// 3 chips that only just fit (wide names, "+N more" at the edge) and repeats heard with no SNR (grey chips).
// An advert sent from the page (hx_cmd_advert) adds an entry whose repeats come in over the next few seconds.
#include <string.h>
#include "sim.h"
#include "../../../main/reach_store.cpp"

static rx_sent_ring_t s_r; static int s_made = -1; static uint32_t s_ver = 1;
static uint32_t s_adv_ms; static uint32_t s_adv_id; static int s_adv_shown;
static void by(rx_sent_t *e, const uint8_t *c, int hs, float snr) { rx_sent_heard(e, c, hs, rx_snr4(snr)); }
static void make(int mode) {
    memset(&s_r, 0, sizeof s_r); s_made = mode; s_ver++; s_adv_id = 0;
    if (mode == 1) return;
    const uint32_t now_u = SIM_UNIX_AT_BOOT + (uint32_t)(g_sim_ms / 1000), now_m = (uint32_t)g_sim_ms;
    const hx_contact_t *fol = sim_contact(1), *aub = sim_contact(2), *pla = sim_contact(3), *cit = sim_contact(10);
    if (mode == 2) {
        static const char *W[] = {"DM to \xC3\x91o \xC3\x91" "ame \xE2\x9C\x93 \xC3\xA9moji", "#aaaaaaaaaaaaaaaaaaaaaaa", "%s%n%x <b>bold</b>", "Advert (flood)",
                                  "\xF0\x9F\x93\xA1\xF0\x9F\x93\xA1\xF0\x9F\x93\xA1\xF0\x9F\x93\xA1\xF0\x9F\x93\xA1", "Channel message"};
        for (int i = RX_SENT_MAX - 1; i >= 0; i--) {
            rx_sent_t *e = rx_sent_add(&s_r);
            e->ptype = (uint8_t)(i % 3 ? 5 : 4); e->route = 1; e->t = i % 4 == 1 ? 0 : now_u - (uint32_t)i * 400; e->t_ms = now_m - (uint32_t)i * 400000;
            snprintf(e->what, sizeof e->what, "%s", W[i % 6]);
            for (int k = 0; k < 8; k++) e->hash[k] = (uint8_t)(0x91 + 13 * i + 7 * k);
            for (int h = 0; h < RX_BY_MAX + 2; h++) {
                const hx_contact_t *c = sim_contact(h % 14);
                uint8_t u[2] = {(uint8_t)(0xE0 + h), (uint8_t)(0x10 * h)};
                by(e, h % 3 == 2 ? u : c->pub, h == 5 ? 1 : 2, 9.0f - 3.3f * h);
            }
        }
        return;
    }
    if (mode == 3) {
        const hx_contact_t *smf = sim_contact(sim_contact_find("Sutter")), *ci = sim_contact(sim_contact_find("Citrus"));
        uint8_t u1[1] = {0xE7};
        for (int i = 2; i >= 0; i--) {
            rx_sent_t *e = rx_sent_add(&s_r);
            e->ptype = 5; e->route = 1; e->t = now_u - 300 * (uint32_t)(i + 1); e->t_ms = now_m - 300000 * (uint32_t)(i + 1);
            snprintf(e->what, sizeof e->what, "%s", i == 0 ? "Wide chips" : i == 1 ? "No SNR" : "Five wide");
            for (int k = 0; k < 8; k++) e->hash[k] = (uint8_t)(0x51 + 11 * i + 3 * k);
            if (i == 0) { by(e, smf->pub, 2, 9.0f); by(e, aub->pub, 2, -6.0f); by(e, ci->pub, 2, 2.0f); by(e, fol->pub, 2, NAN); }
            if (i == 1) { by(e, fol->pub, 2, NAN); by(e, pla->pub, 2, NAN); by(e, u1, 1, NAN); by(e, aub->pub, 2, -1.0f); }
            if (i == 2) { by(e, smf->pub, 2, NAN); by(e, aub->pub, 2, NAN); by(e, ci->pub, 2, NAN); by(e, pla->pub, 2, NAN); by(e, fol->pub, 2, 1.0f); }
        }
        return;
    }
    struct { uint8_t ty, rt; const char *what; int ago_s; } S[] = {
        {4, 1, "Advert (flood)", 600}, {5, 1, "#test", 1260}, {2, 2, "DM to Ava Heltec V4", 3000}, {5, 1, "Public", 3900}, {4, 1, "Advert (flood)", 8000}, {5, 1, "#test", 9100},
    };
    for (int i = 5; i >= 0; i--) {
        rx_sent_t *e = rx_sent_add(&s_r);
        e->ptype = S[i].ty; e->route = S[i].rt; e->t = now_u - (uint32_t)S[i].ago_s; e->t_ms = now_m - (uint32_t)S[i].ago_s * 1000;
        snprintf(e->what, sizeof e->what, "%s", S[i].what);
        for (int k = 0; k < 8; k++) e->hash[k] = (uint8_t)(0x3c + 17 * i + 29 * k);
        if (i == 0) { by(e, fol->pub, 2, 4.5f); by(e, pla->pub, 2, -9.0f); }
        if (i == 1) { by(e, fol->pub, 2, 5.0f); by(e, aub->pub, 2, -6.0f); by(e, pla->pub, 2, -10.0f); }
        if (i == 3) { by(e, fol->pub, 2, 6.5f); by(e, cit->pub, 1, -3.0f); }
        if (i == 4) by(e, fol->pub, 2, 3.0f);
    }
}
static void tick(void) {
    if (s_made != g_knobs.rxsent) make(g_knobs.rxsent);
    if (!s_adv_id) return;                         // repeats of the page's advert arrive over the first seconds
    int want = (int)((g_sim_ms - s_adv_ms) / 2500); if (want > 3) want = 3;
    rx_sent_t *e = rx_sent_find(&s_r, s_adv_id);
    if (!e) { s_adv_id = 0; return; }
    while (s_adv_shown < want) {
        static const int who[3] = {1, 3, 12}; static const float snr[3] = {5.5f, -8.5f, -11.0f};
        by(e, sim_contact(who[s_adv_shown])->pub, 2, snr[s_adv_shown]); s_adv_shown++; s_ver++;
    }
}
void sim_reach_advert(bool flood) {
    tick();
    rx_sent_t *e = rx_sent_add(&s_r);
    e->ptype = 4; e->route = 1; e->t = SIM_UNIX_AT_BOOT + (uint32_t)(g_sim_ms / 1000); e->t_ms = (uint32_t)g_sim_ms;
    snprintf(e->what, sizeof e->what, "%s", rx_sent_kind(4, flood));
    for (int k = 0; k < 8; k++) e->hash[k] = (uint8_t)(0xA5 ^ (uint8_t)(g_sim_ms >> (k % 4 * 8)) ^ (uint8_t)(k * 37));
    s_adv_id = e->id; s_adv_ms = (uint32_t)g_sim_ms; s_adv_shown = 0; s_ver++;
}
extern "C" uint32_t hx_sent_version(void) { tick(); return s_ver; }
extern "C" int hx_get_sent(rx_sent_t *out, int max) { tick(); return rx_sent_copy(&s_r, out, max); }
