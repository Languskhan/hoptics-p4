// Stand-ins for fieldtest.cpp (UI simulator only): a 25-sample session against Folsom Lake RPT along a route
// heading east out of Sacramento (good near the start, fading, a dead stretch, then back).
// "set ft N": 0 idle (set-up screen), 1 running, 2 paused, 3 finished (summary). Start/Pause/Stop taps move it too.
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <math.h>
#include "sim.h"
#include "fieldtest.h"

#define NS 25
static ft_sample_t S[NS]; static bool s_init;
static ft_cfg_t s_cfg;
static void init(void) {
    if (s_init) return;
    s_init = true;
    int fi = sim_contact_find("Folsom Lake RPT"), ai = sim_contact_find("Auburn Ridge RPT"), ci = sim_contact_find("Carmichael Bridge");
    memset(&s_cfg, 0, sizeof s_cfg);
    if (fi >= 0) { memcpy(s_cfg.pub, sim_contact(fi)->pub, 6); snprintf(s_cfg.name, sizeof s_cfg.name, "%s", sim_contact(fi)->name); }
    s_cfg.tests = FT_T_TRACE | FT_T_HEARD; s_cfg.interval_s = 60; s_cfg.max_s = 30 * 60; s_cfg.gps_pause = true;
    uint32_t t0 = SIM_UNIX_AT_BOOT + (uint32_t)(SIM_BOOT_MS / 1000) + 70 - NS * 60;
    for (int i = 0; i < NS; i++) {
        ft_sample_t *s = &S[i]; memset(s, 0, sizeof *s);
        s->idx = (uint32_t)i + 1; s->el_s = (uint32_t)i * 60; s->t = t0 + s->el_s;
        double f = i / (double)(NS - 1);
        s->lat = (int32_t)((38.5816 + 0.06 * f + 0.004 * sin(i * 0.7)) * 1e6); s->lon = (int32_t)((-121.4944 + 0.25 * f) * 1e6);
        s->fix = i == 13 ? 0 : 1; s->alt_m = (int16_t)(30 + i * 6); s->hdop10 = 9; s->sats = 10;
        s->tests = (i % 3 == 0) ? (FT_T_TRACE | FT_T_HEARD) : FT_T_TRACE;
        bool dead = i >= 15 && i <= 18;
        s->trace = dead ? FT_TR_NOREPLY : FT_TR_OK; s->hops = 1;
        s->up4 = (int8_t)((9 - i * 0.7) * 4); s->down4 = (int8_t)((10 - i * 0.65) * 4);
        if (i > 18) { s->up4 = (int8_t)((-6 + (i - 19) * 1.5) * 4); s->down4 = (int8_t)((-5 + (i - 19) * 1.2) * 4); }
        s->rssi = dead ? INT16_MIN : (int16_t)(-70 - i * 2); s->rtt_ms = dead ? 0 : (uint16_t)(900 + i * 40);
        if (s->tests & FT_T_HEARD) {
            s->heard_total = dead ? 0 : (uint8_t)(3 - i / 10); s->heard_n = s->heard_total;
            const int who[3] = {fi, ai, ci};
            for (int k = 0; k < s->heard_n && k < 3; k++) if (who[k] >= 0) {
                memcpy(s->heard[k], sim_contact(who[k])->pub, 2); s->heard_up4[k] = (int8_t)(s->up4 - k * 8); s->heard_dn4[k] = (int8_t)(s->down4 - k * 6);
            }
        } else s->heard_total = 0xFF;
        s->ok = s->trace == FT_TR_OK || (s->heard_total != 0xFF && s->heard_total > 0);
    }
}
static int last_knob = -1;
static void sync(void) { init(); if (g_knobs.ft != last_knob) last_knob = g_knobs.ft; }
static int nsamples(void) { return g_knobs.ft == 0 ? 0 : NS; }

static double mi(int32_t la1, int32_t lo1, int32_t la2, int32_t lo2) {
    double a = la1 / 1e6 * M_PI / 180, b = la2 / 1e6 * M_PI / 180, dl = (lo2 - lo1) / 1e6 * M_PI / 180;
    double x = sin((b - a) / 2), y = sin(dl / 2), h = x * x + cos(a) * cos(b) * y * y;
    return 3958.8 * 2 * asin(sqrt(h));
}
extern "C" void ft_start(const ft_cfg_t *cfg) {
    sync(); sim_note("ft_start(target %02X%02X.., tests %u, every %u s, %lu min)", cfg->pub[0], cfg->pub[1], cfg->tests, cfg->interval_s, (unsigned long)(cfg->max_s / 60));
    s_cfg = *cfg; g_knobs.ft = 1;
}
extern "C" void ft_pause(bool p) { sim_note("ft_pause(%d)", p); if (g_knobs.ft == 1 || g_knobs.ft == 2) g_knobs.ft = p ? 2 : 1; }
extern "C" void ft_stop(void) { sim_note("ft_stop()"); if (g_knobs.ft) g_knobs.ft = 3; }
extern "C" void ft_get_status(ft_status_t *o) {
    sync(); memset(o, 0, sizeof *o);
    static const uint8_t ST[4] = {FT_IDLE, FT_RUN, FT_PAUSED, FT_DONE};
    int k = g_knobs.ft < 0 || g_knobs.ft > 3 ? 0 : g_knobs.ft;
    o->seq = 10 + (uint32_t)k * 7; o->state = ST[k]; o->cfg = s_cfg;
    if (k == 0) { o->sd = FT_SD_OK; return; }
    o->wait = k == 2 ? FT_W_NONE : FT_W_NONE; o->end = k == 3 ? FT_END_USER : FT_END_NONE; o->sd = FT_SD_OK;
    o->n = NS; for (int i = 0; i < NS; i++) o->ok += S[i].ok;
    o->el_s = S[NS - 1].el_s + 20; o->next_s = k == 1 ? 40 : 0; o->air_ms = 2150; o->skipped_air = 0;
    o->have_start = true; o->lat0 = S[0].lat; o->lon0 = S[0].lon;
    o->dist_mi = (float)mi(S[0].lat, S[0].lon, S[NS - 1].lat, S[NS - 1].lon);
    for (int i = 0; i < NS; i++) if (S[i].ok && S[i].fix) { float d = (float)mi(S[0].lat, S[0].lon, S[i].lat, S[i].lon); if (d > o->max_mi_ok) o->max_mi_ok = d; }
    snprintf(o->file, sizeof o->file, "ft_20261216_1006.csv"); o->written = NS;
    o->last = S[NS - 1];
}
extern "C" int ft_get_samples(ft_sample_t *out, int max, uint32_t since) {
    sync(); int n = 0;
    for (int i = 0; i < nsamples() && n < max; i++) if (S[i].idx > since) out[n++] = S[i];
    return n;
}
extern "C" int ft_list_files(ft_file_t *out, int max) {
    static const ft_file_t F[] = {{"ft_20261216_1006.csv", 4210}, {"ft_20261214_1730.csv", 18820}};
    int n = 0; for (int i = 0; i < 2 && n < max; i++) out[n++] = F[i]; return n;
}
extern "C" void ft_mesh_poll(void) {}
extern "C" void ft_set_alt(float) {}
