#include "ui_int.h"

// ================= RADIO =================
static lv_obj_t *r_stats, *r_hdr, *r_table, *r_chart; static lv_chart_series_t *r_ser;
void build_radio(lv_obj_t *pg) {
    lv_obj_t *c = box(pg, 12, 12, CONTENT_W - 24, 160, C_CARD);
    r_hdr = text(c, &hx_f14, C_DIM, 0, 0, "");                   // live radio settings
    lv_obj_set_width(r_hdr, 500); lv_label_set_long_mode(r_hdr, LV_LABEL_LONG_DOT);
    r_stats = text(c, &hx_f16, C_TEXT, 0, 24, "");               // stays left of the noise chart
    lv_obj_set_width(r_stats, 500); lv_label_set_long_mode(r_stats, LV_LABEL_LONG_DOT);
    button(c, 0, 84, 200, 46, LV_SYMBOL_GPS " Advert (flood)", advert_cb, (void *)1, true);
    button(c, 212, 84, 200, 46, "Zero-hop advert", advert_cb, NULL, false);
    r_chart = lv_chart_create(c);
    lv_obj_set_pos(r_chart, 520, 22); lv_obj_set_size(r_chart, 360, 100);
    lv_chart_set_type(r_chart, LV_CHART_TYPE_LINE); lv_chart_set_point_count(r_chart, 90);
    lv_chart_set_range(r_chart, LV_CHART_AXIS_PRIMARY_Y, -130, -90);
    lv_obj_set_style_bg_color(r_chart, C_BG, 0); lv_obj_set_style_border_width(r_chart, 0, 0);
    lv_obj_set_style_size(r_chart, 0, 0, LV_PART_INDICATOR);
    r_ser = lv_chart_add_series(r_chart, C_ACC, LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < 90; i++) lv_chart_set_value_by_id(r_chart, r_ser, i, LV_CHART_POINT_NONE);
    text(c, &hx_f14, C_DIM, 520, 124, "noise floor, last 90 s (-130..-90 dBm)");

    lv_obj_t *t = box(pg, 12, 184, CONTENT_W - 24, CONTENT_H - 196, C_CARD);
    text(t, &hx_f14, C_DIM, 0, 0, "   when    dir  type        route   hops  via     RSSI    SNR   bytes");
    r_table = text(t, &hx_f16, C_TEXT, 0, 22, "");
    lv_obj_set_width(r_table, CONTENT_W - 48); lv_label_set_long_mode(r_table, LV_LABEL_LONG_CLIP);
}
void radio_tick(const ui_ctx_t *c) {
    const hx_status_t &st = c->st;
    if (s_page == P_RADIO && (c->changed || c->page_new)) {
        EXT_RAM_BSS_ATTR static char tb[2048]; size_t o = 0; tb[0] = 0;
        for (int i = 0; i < c->pn && i < 16 && o < sizeof tb - 100; i++) {
            const hx_pkt_t *p = &c->pk[i];
            uint32_t age = (uint32_t)((c->now_ms - p->t_ms) / 1000);
            static const char *rt[4] = {"T-FLOOD", "FLOOD", "DIRECT", "T-DIRECT"};
            if (p->tx) o += snprintf(tb + o, sizeof tb - o, "%6lus   TX   %-10s  %-8s %3u\n", (unsigned long)age, ptype_name(p->ptype), rt[p->route & 3], p->hops);
            else o += snprintf(tb + o, sizeof tb - o, "%6lus   RX   %-10s  %-8s %3u   %-6s %6.1f %6.1f %5u\n", (unsigned long)age, ptype_name(p->ptype), rt[p->route & 3], p->hops, p->via[0] ? p->via : "-", p->rssi, p->snr, p->len);
        }
        lv_label_set_text(r_table, tb);
    }
    if (!c->second) return;
    lv_chart_set_next_value(r_chart, r_ser, st.noise_floor ? st.noise_floor : LV_CHART_POINT_NONE);   // history runs even off-screen
    if (s_page != P_RADIO) return;
    char buf[256];
    float busy = st.uptime_s ? 100.0f * st.airtime_ms / (st.uptime_s * 1000.0f) : 0;
    snprintf(buf, sizeof buf, "Received %lu \xC2\xB7 Sent %lu \xC2\xB7 Errors %lu weak, %lu strong\n"
             "Noise floor %d dBm \xC2\xB7 Airtime %.2f%% since start",
             (unsigned long)st.rx, (unsigned long)st.tx, (unsigned long)st.rx_err_weak, (unsigned long)st.rx_err_strong, st.noise_floor, busy);
    set_text_if(r_stats, buf);
    snprintf(buf, sizeof buf, "%.3f MHz \xC2\xB7 %.1f kHz \xC2\xB7 SF%u \xC2\xB7 CR 4/%u \xC2\xB7 %d dBm \xC2\xB7 %u-byte path hashes",
             st.freq, st.bw, st.sf, st.cr, st.tx_power, (unsigned)(st.path_hash ? st.path_hash : 2));
    set_text_if(r_hdr, buf);
}
