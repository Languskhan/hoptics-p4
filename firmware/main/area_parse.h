// Area desk parsers: NWS active alerts, USGS earthquakes, NIFC (WFIGS) fire incidents, NOAA SWPC planetary Kp.
// Pure (cJSON + region_parse.h helpers): host-tested in test/area_test.cpp. Every field is checked; anything odd is
// skipped, never trusted. Text is copied UTF-8-safe (rg_text).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "cJSON.h"
#include "region_parse.h"

#define AR_N 8
enum { AR_SEV_UNKNOWN = 0, AR_SEV_MINOR, AR_SEV_MODERATE, AR_SEV_SEVERE, AR_SEV_EXTREME };
typedef struct { char event[40]; char headline[120]; uint8_t sev; int64_t ends; } ar_alert_t;
typedef struct { float mag, lat, lon, km; char place[64]; int64_t t; } ar_quake_t;
typedef struct { float acres, lat, lon, km; int8_t pct; char name[40]; int64_t found; } ar_fire_t;
typedef struct {
    ar_alert_t al[AR_N]; int al_n; bool al_ok;
    ar_quake_t q[AR_N]; int q_n; bool q_ok;
    ar_fire_t f[AR_N]; int f_n; bool f_ok;
    float kp, kp_max24; int64_t kp_t; bool kp_ok;
    // HF conditions (hamqsl.com, N0NBH): band rows 80-40, 30-20, 17-15, 12-10; cond 0 unknown, 1 poor, 2 fair, 3 good
    int sfi, ssn, a_idx, k_idx; char xray[8], geomag[24], noise[12]; uint8_t day[4], night[4]; bool hf_ok;
    double lat, lon;                     // the point these are for (rounded)
    int64_t updated;                     // unix time of the last good refresh (0: unknown)
} ar_snap_t;

static inline double ar_km(double la1, double lo1, double la2, double lo2) {
    const double r = M_PI / 180;
    double a = sin((la2 - la1) * r / 2), b = sin((lo2 - lo1) * r / 2);
    double h = a * a + cos(la1 * r) * cos(la2 * r) * b * b;
    return 2 * 6371.0 * asin(sqrt(h < 1 ? h : 1));
}
static inline uint8_t ar_sev(const char *s) {
    if (!s) return AR_SEV_UNKNOWN;
    if (!strcmp(s, "Extreme")) return AR_SEV_EXTREME;
    if (!strcmp(s, "Severe")) return AR_SEV_SEVERE;
    if (!strcmp(s, "Moderate")) return AR_SEV_MODERATE;
    if (!strcmp(s, "Minor")) return AR_SEV_MINOR;
    return AR_SEV_UNKNOWN;
}
// api.weather.gov /alerts/active?point=lat,lon (GeoJSON FeatureCollection). Worst first.
static inline bool ar_parse_nws(const char *buf, size_t len, ar_snap_t *s) {
    cJSON *j = rg_parse(buf, len); if (!j) return false;
    const cJSON *fs = cJSON_GetObjectItemCaseSensitive(j, "features");
    if (!cJSON_IsArray(fs)) { cJSON_Delete(j); return false; }
    s->al_n = 0;
    const cJSON *f;
    cJSON_ArrayForEach(f, fs) {
        const cJSON *p = cJSON_GetObjectItemCaseSensitive(f, "properties");
        if (!cJSON_IsObject(p)) continue;
        const char *ev = rg_str(p, "event", 200); if (!ev || !ev[0]) continue;
        const char *st = rg_str(p, "status", 40); if (st && strcmp(st, "Actual")) continue;   // no tests or exercises
        ar_alert_t a; memset(&a, 0, sizeof a);
        rg_text(a.event, sizeof a.event, ev);
        rg_text(a.headline, sizeof a.headline, rg_str(p, "headline", 1000));
        a.sev = ar_sev(rg_str(p, "severity", 40));
        int64_t t = 0;
        if (rg_iso(rg_str(p, "ends", 40), &t) || rg_iso(rg_str(p, "expires", 40), &t)) a.ends = t;
        // keep the AR_N worst: insert sorted by severity (stable)
        int i = s->al_n < AR_N ? s->al_n : AR_N;
        while (i > 0 && s->al[i - 1].sev < a.sev) { if (i < AR_N) s->al[i] = s->al[i - 1]; i--; }
        if (i < AR_N) { s->al[i] = a; if (s->al_n < AR_N) s->al_n++; }
    }
    cJSON_Delete(j);
    s->al_ok = true;
    return true;
}
// earthquake.usgs.gov fdsnws event query, format=geojson, orderby=time (newest first).
static inline bool ar_parse_usgs(const char *buf, size_t len, double la, double lo, ar_snap_t *s) {
    cJSON *j = rg_parse(buf, len); if (!j) return false;
    const cJSON *fs = cJSON_GetObjectItemCaseSensitive(j, "features");
    if (!cJSON_IsArray(fs)) { cJSON_Delete(j); return false; }
    s->q_n = 0;
    const cJSON *f;
    cJSON_ArrayForEach(f, fs) {
        if (s->q_n >= AR_N) break;
        const cJSON *p = cJSON_GetObjectItemCaseSensitive(f, "properties"), *g = cJSON_GetObjectItemCaseSensitive(f, "geometry");
        const cJSON *c = g ? cJSON_GetObjectItemCaseSensitive(g, "coordinates") : NULL;
        double mag, t;
        if (!cJSON_IsObject(p) || !rg_num(p, "mag", -2, 10, &mag) || !rg_num(p, "time", 0, 9e15, &t)) continue;
        if (!cJSON_IsArray(c) || cJSON_GetArraySize(c) < 2) continue;
        const cJSON *x = cJSON_GetArrayItem(c, 0), *y = cJSON_GetArrayItem(c, 1);
        if (!cJSON_IsNumber(x) || !cJSON_IsNumber(y) || !isfinite(x->valuedouble) || !isfinite(y->valuedouble) ||
            fabs(y->valuedouble) > 90 || fabs(x->valuedouble) > 180) continue;
        ar_quake_t *q = &s->q[s->q_n++]; memset(q, 0, sizeof *q);
        q->mag = (float)mag; q->t = (int64_t)(t / 1000); q->lat = (float)y->valuedouble; q->lon = (float)x->valuedouble;
        q->km = (float)ar_km(la, lo, y->valuedouble, x->valuedouble);
        rg_text(q->place, sizeof q->place, rg_str(p, "place", 200));
    }
    cJSON_Delete(j);
    s->q_ok = true;
    return true;
}
// WFIGS_Incident_Locations_Current query (f=json, outSR=4326): wildfires only (IncidentTypeCategory "WF"), biggest first.
static inline bool ar_parse_fires(const char *buf, size_t len, double la, double lo, ar_snap_t *s) {
    cJSON *j = rg_parse(buf, len); if (!j) return false;
    const cJSON *fs = cJSON_GetObjectItemCaseSensitive(j, "features");
    if (!cJSON_IsArray(fs)) { cJSON_Delete(j); return false; }
    s->f_n = 0;
    const cJSON *f;
    cJSON_ArrayForEach(f, fs) {
        const cJSON *a = cJSON_GetObjectItemCaseSensitive(f, "attributes"), *g = cJSON_GetObjectItemCaseSensitive(f, "geometry");
        if (!cJSON_IsObject(a) || !cJSON_IsObject(g)) continue;
        const char *cat = rg_str(a, "IncidentTypeCategory", 8);
        if (cat && strcmp(cat, "WF")) continue;
        double x, y; if (!rg_num(g, "x", -180, 180, &x) || !rg_num(g, "y", -90, 90, &y)) continue;
        ar_fire_t r; memset(&r, 0, sizeof r);
        rg_text(r.name, sizeof r.name, rg_str(a, "IncidentName", 200));
        if (!r.name[0]) continue;
        double v; r.acres = rg_num(a, "IncidentSize", 0, 1e8, &v) ? (float)v : -1;
        r.pct = rg_num(a, "PercentContained", 0, 100, &v) ? (int8_t)v : -1;
        r.found = rg_num(a, "FireDiscoveryDateTime", 0, 9e15, &v) ? (int64_t)(v / 1000) : 0;
        r.lat = (float)y; r.lon = (float)x; r.km = (float)ar_km(la, lo, y, x);
        int i = s->f_n < AR_N ? s->f_n : AR_N;                                    // biggest first
        while (i > 0 && s->f[i - 1].acres < r.acres) { if (i < AR_N) s->f[i] = s->f[i - 1]; i--; }
        if (i < AR_N) { s->f[i] = r; if (s->f_n < AR_N) s->f_n++; }
    }
    cJSON_Delete(j);
    s->f_ok = true;
    return true;
}
// services.swpc.noaa.gov/products/noaa-planetary-k-index.json: array of {time_tag (UTC, no zone), Kp, ...}.
static inline bool ar_parse_kp(const char *buf, size_t len, ar_snap_t *s) {
    cJSON *j = rg_parse(buf, len); if (!j) return false;
    if (!cJSON_IsArray(j)) { cJSON_Delete(j); return false; }
    int64_t last_t = 0; float last = -1, mx = -1;
    const cJSON *e;
    cJSON_ArrayForEach(e, j) {                                                   // oldest first
        double kp; int64_t t;
        if (!cJSON_IsObject(e) || !rg_num(e, "Kp", 0, 9, &kp) || !rg_iso(rg_str(e, "time_tag", 32), &t)) continue;
        if (t >= last_t) { last_t = t; last = (float)kp; }
    }
    cJSON_ArrayForEach(e, j) {                                                   // max over the newest 24 h
        double kp; int64_t t;
        if (!cJSON_IsObject(e) || !rg_num(e, "Kp", 0, 9, &kp) || !rg_iso(rg_str(e, "time_tag", 32), &t)) continue;
        if (last_t - t < 24 * 3600 && kp > mx) mx = (float)kp;
    }
    cJSON_Delete(j);
    if (last < 0) return false;
    s->kp = last; s->kp_max24 = mx; s->kp_t = last_t; s->kp_ok = true;
    return true;
}
// "G" storm level from Kp (NOAA scale): 0 below 5, G1 at 5 .. G5 at 9
// Text between <tag> and </tag> (first match, after 'from'), trimmed, copied printable-ASCII only. False if absent.
static inline bool ar_xml(const char *b, const char *from, const char *tag, char *out, size_t n) {
    char o[24], c[24]; snprintf(o, sizeof o, "<%s>", tag); snprintf(c, sizeof c, "</%s>", tag);
    const char *p = strstr(from ? from : b, o); if (!p) return false; p += strlen(o);
    const char *e = strstr(p, c); if (!e || e - p > 200) return false;
    while (p < e && *p == ' ') p++;
    while (e > p && e[-1] == ' ') e--;
    size_t k = 0; for (; p < e && k + 1 < n; p++) if (*p >= 0x20 && *p < 0x7F && *p != '<' && *p != '>') out[k++] = *p;
    out[k] = 0; return true;
}
static inline uint8_t ar_cond(const char *s) { return !strncmp(s, "Good", 4) ? 3 : !strncmp(s, "Fair", 4) ? 2 : !strncmp(s, "Poor", 4) ? 1 : 0; }
// www.hamqsl.com/solarxml.php. Needs the buffer NUL-terminated (len bytes + 0).
static inline bool ar_parse_hf(const char *buf, size_t len, ar_snap_t *s) {
    if (!buf || !len || buf[len] != 0 || !strstr(buf, "<solardata>")) return false;
    char t[24];
    s->sfi = ar_xml(buf, NULL, "solarflux", t, sizeof t) ? atoi(t) : -1;
    s->ssn = ar_xml(buf, NULL, "sunspots", t, sizeof t) ? atoi(t) : -1;
    s->a_idx = ar_xml(buf, NULL, "aindex", t, sizeof t) ? atoi(t) : -1;
    s->k_idx = ar_xml(buf, NULL, "kindex", t, sizeof t) ? atoi(t) : -1;
    if (s->sfi < 0 || s->sfi > 1000 || s->k_idx < -1 || s->k_idx > 9) return false;
    if (!ar_xml(buf, NULL, "xray", s->xray, sizeof s->xray)) s->xray[0] = 0;
    if (!ar_xml(buf, NULL, "geomagfield", s->geomag, sizeof s->geomag)) s->geomag[0] = 0;
    if (!ar_xml(buf, NULL, "signalnoise", s->noise, sizeof s->noise)) s->noise[0] = 0;
    static const char *const BAND[4] = {"80m-40m", "30m-20m", "17m-15m", "12m-10m"};
    const char *cc = strstr(buf, "<calculatedconditions>"), *ce = cc ? strstr(cc, "</calculatedconditions>") : NULL;
    memset(s->day, 0, 4); memset(s->night, 0, 4);
    for (const char *p = cc; p && ce && (p = strstr(p, "<band ")) && p < ce; p++) {
        const char *gt = strchr(p, '>'); if (!gt || gt > ce) break;
        for (int i = 0; i < 4; i++) {
            char nm[32]; snprintf(nm, sizeof nm, "name=\"%s\"", BAND[i]);
            const char *q = strstr(p, nm); if (!q || q > gt) continue;
            bool night = strstr(p, "time=\"night\"") && strstr(p, "time=\"night\"") < gt;
            (night ? s->night : s->day)[i] = ar_cond(gt + 1);
        }
    }
    s->hf_ok = true; return true;
}
static inline int ar_g(float kp) { return kp >= 9 ? 5 : kp >= 8 ? 4 : kp >= 7 ? 3 : kp >= 6 ? 2 : kp >= 5 ? 1 : 0; }
// Location shared with the feeds, rounded to 0.1 degree (about 11 km): enough for nearby alerts, not your house.
static inline double ar_round1(double v) { return round(v * 10) / 10; }

// Maidenhead locator, 6 characters (e.g. CM98jq). False for an impossible position.
static inline bool ar_grid(double lat, double lon, char out[7]) {
    if (!(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180)) return false;
    double x = lon + 180, y = lat + 90; if (x >= 360) x = 359.9999999; if (y >= 180) y = 179.9999999;
    out[0] = (char)('A' + (int)(x / 20)); out[1] = (char)('A' + (int)(y / 10));
    x = fmod(x, 20); y = fmod(y, 10);
    out[2] = (char)('0' + (int)(x / 2)); out[3] = (char)('0' + (int)y);
    x = fmod(x, 2); y = fmod(y, 1);
    out[4] = (char)('a' + (int)(x * 12)); out[5] = (char)('a' + (int)(y * 24)); out[6] = 0;
    return true;
}
