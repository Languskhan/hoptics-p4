// Stand-ins for region.cpp (UI simulator only): a fixed snapshot shaped like a live.sacmesh.org reply.
// RG_MODE=1 loading, 2 error, 3 nothing yet, 4 stale data, 5 no source set (default: fresh data).
#include <stdlib.h>
#include "sim.h"
#include "region.h"
#include "net.h"
#include "esp_timer.h"

static uint32_t now_unix(void) { return SIM_UNIX_AT_BOOT + (uint32_t)(g_sim_ms / 1000); }
static rg_snap_t S; static rg_status_t ST; static bool have;
static int mode() { const char *m = getenv("RG_MODE"); return m ? atoi(m) : 0; }   // 0 ok, 1 loading, 2 error, 3 empty, 4 stale
static void build() {
    static const char *N[] = {"SMF Sutter Butte RPT", "Folsom Lake RPT", "WARFish Base Repeater", "RSTK UA Base RP", "Auburn Ridge RPT",
        "R180 Repeater", "KO6MEZ Foothill \xF0\x9F\x93\xA1", "slipknot-lv-repeater", "Very Long Repeater Name That Never Ends At All", "Davis Core RPT",
        "Roseville Hub", "Grass Valley Summit", "Lincoln Hills RPT", "SMF Room", "Placerville RPT", "Galt Water Tower", "Citrus Heights RPT", "Elk Grove South"};
    int n = sizeof N / sizeof N[0];
    uint32_t now = (uint32_t)now_unix();
    memset(&S, 0, sizeof S);
    for (int i = 0; i < n; i++) {
        rg_node_t *d = &S.nodes[i];
        snprintf(d->name, sizeof d->name, "%.31s", N[i]);
        for (int k = 0; k < 32; k++) d->pub[k] = (uint8_t)(i * 31 + k * 7);
        for (int c = 0; c < 30; c++) { const hx_contact_t *ct = sim_contact(c); if (ct && !strcmp(ct->name, N[i])) memcpy(d->pub, ct->pub, 6); }
        d->role = i == 13 ? RG_ROLE_ROOM : RG_ROLE_REPEATER;
        d->today = 900 - i * 47; d->packets = 2400 - i * 90;
        d->snr_ok = i != 5; d->snr = 12.5f - i * 1.7f;
        d->last_heard = now - (uint32_t)(i * i * 40);
        d->observers = (uint16_t)(1 + i % 5); d->relay_obs = (uint16_t)(60 - i * 3);
        snprintf(d->best_obs, sizeof d->best_obs, "%s", i % 2 ? "AB0OO-909" : "KO6MEZ-Observer");
        d->best_snr_ok = true; d->best_snr = d->snr + 1;
        d->pos_ok = true; d->lat = 38.6f + i * 0.03f; d->lon = -121.3f + i * 0.02f;
    }
    S.n = (uint16_t)n; S.raw_n = 100; S.saturated = true; S.rpt_24h = 61; S.nodes_24h = 97; S.list_ok = true;
    static const char *O[] = {"AB0OO-909", "WARFish Base Repeater", "KO6MEZ-Observer", "Kesh-obs-909", "Bluffs G3 Observer", "Hoptics P4", "Davis obs", "Galt obs (offline)"};
    for (int i = 0; i < 8; i++) { rg_obs_t *o = &S.obs[i]; snprintf(o->name, sizeof o->name, "%s", O[i]); o->online = i < 7; o->nf_ok = true; o->nf = -90.0f - i; o->rx_ok = i < 7; o->rx_pct = 4.2f - i * 0.4f; }
    S.obs_n = 8; S.obs_total = 17; S.obs_online = 12; S.obs_ok = true; S.obs_nf_ok = true; S.obs_nf_avg = -93.3f;
    for (int i = 0; i < RG_HOURS; i++) S.hours[i] = 120 + (uint32_t)((i * 53) % 290);
    S.hours_n = RG_HOURS; S.per_hour = S.hours[RG_HOURS - 1]; S.rf_ok = true; S.snr_ok = true; S.snr_avg = 4.0f;
    snprintf(S.host, sizeof S.host, "live.sacmesh.org"); snprintf(S.code, sizeof S.code, "SMF");
}
extern "C" void region_start(void) { build(); int m = mode(); have = m == 0 || m == 4; ST.version = 1; ST.updated_up_s = have ? 1 : 0; }
extern "C" void region_set_visible(bool on) { sim_note("region_set_visible(%d)", on); }
extern "C" int region_refresh(void) { sim_note("region_refresh()"); return 0; }
extern "C" void region_get_status(rg_status_t *o) {
    int m = mode(); *o = ST;
    uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000);
    o->state = m == 1 ? RG_ST_LOADING : m == 2 ? RG_ST_ERROR : m == 3 ? RG_ST_IDLE : m == 5 ? RG_ST_UNSET : RG_ST_OK;
    if (m == 2) snprintf(o->err, sizeof o->err, "Repeaters: Server answered HTTP 503");
    o->updated_up_s = have ? (m == 4 ? (up > 1800 ? up - 1800 : 1) : (up > 120 ? up - 120 : 1)) : 0;
    o->next_s = 180; o->fails = m == 2;
}
extern "C" uint32_t region_version(void) { return ST.version; }
extern "C" bool region_get(rg_snap_t *o) { if (have) *o = S; return have; }
extern "C" void region_get_cfg(char *u, size_t un, char *c, size_t cn) { bool off = mode() == 5; snprintf(u, un, "%s", off ? "" : "https://live.sacmesh.org"); snprintf(c, cn, "%s", off ? "" : "SMF"); }   // sample source (the firmware has none)
extern "C" bool region_set_cfg(const char *u, const char *c, char *e, size_t en) { char x[RG_URL_MAX + 1], y[16]; if (!rg_url_ok(u, x, sizeof x)) { snprintf(e, en, "Address must be https://host.name (no login, query or ..)"); return false; } if (!rg_code_ok(c, y, sizeof y)) { snprintf(e, en, "Region code: 2-12 letters or digits, like SMF"); return false; } return true; }
