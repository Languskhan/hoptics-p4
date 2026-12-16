// Top bar and navigation rail (see ui_int.h).
#include "ui_int.h"
#include "net.h"

static const char *NAV[P_COUNT] = {LV_SYMBOL_HOME "\nHome", LV_SYMBOL_IMAGE "\nMap", LV_SYMBOL_LIST "\nFleet", LV_SYMBOL_ENVELOPE "\nChats",
                                   LV_SYMBOL_SHUFFLE "\nRegion", LV_SYMBOL_EDIT "\nTools", LV_SYMBOL_BELL "\nAlerts", LV_SYMBOL_SETTINGS "\nSettings"};
static lv_obj_t *s_top_name, *s_top_right;

static void nav_cb(lv_event_t *e) { show_page((int)(intptr_t)lv_event_get_user_data(e)); }

void build_chrome(lv_obj_t *scr) {
    lv_obj_t *top = lv_obj_create(scr);
    lv_obj_set_pos(top, 0, 0); lv_obj_set_size(top, 1024, TOP_H);
    lv_obj_set_style_bg_color(top, C_RAIL, 0); lv_obj_set_style_border_width(top, 0, 0); lv_obj_set_style_radius(top, 0, 0);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    text(top, &hx_f24, C_ACC, 0, -2, "HOPTICS");
    s_top_name = text(top, &hx_f18, C_TEXT, 150, 2, "");
    lv_obj_set_width(s_top_name, 330); lv_label_set_long_mode(s_top_name, LV_LABEL_LONG_DOT);   // never runs into the status text
    s_top_right = text(top, &hx_f16, C_DIM, 0, 4, "");
    lv_obj_align(s_top_right, LV_ALIGN_TOP_RIGHT, -12, 4);        // grows to the left as the counters get longer

    lv_obj_t *rail = lv_obj_create(scr);
    lv_obj_set_pos(rail, 0, TOP_H); lv_obj_set_size(rail, RAIL_W, 600 - TOP_H);
    lv_obj_set_style_bg_color(rail, C_RAIL, 0); lv_obj_set_style_border_width(rail, 0, 0); lv_obj_set_style_radius(rail, 0, 0);
    lv_obj_set_style_pad_all(rail, 6, 0); lv_obj_clear_flag(rail, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < P_COUNT; i++) {
        lv_obj_t *b = lv_button_create(rail);
        lv_obj_set_pos(b, 0, i * 67); lv_obj_set_size(b, RAIL_W - 12, 62);
        lv_obj_set_style_bg_color(b, C_RAIL, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_radius(b, 12, 0);
        lv_obj_t *l = lv_label_create(b); lv_label_set_text(l, NAV[i]); lv_obj_center(l);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_style_text_font(l, &hx_f14, 0);
        lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_nav[i] = b;
        if (i == P_CHAT || i == P_ALERTS) {                                // count bubble: unread chats / open alerts
            lv_obj_t *bd = lv_label_create(b);
            lv_obj_set_style_bg_color(bd, i == P_CHAT ? C_ACC : C_WARN, 0); lv_obj_set_style_bg_opa(bd, LV_OPA_COVER, 0);
            lv_obj_set_style_text_color(bd, C_ON_ACC, 0); lv_obj_set_style_text_font(bd, &hx_f14, 0);
            lv_obj_set_style_radius(bd, 10, 0); lv_obj_set_style_pad_hor(bd, 6, 0); lv_obj_set_style_pad_ver(bd, 1, 0);
            lv_obj_align(bd, LV_ALIGN_TOP_RIGHT, 2, -2); lv_obj_add_flag(bd, LV_OBJ_FLAG_HIDDEN);
            s_badge[i] = bd;
        }
    }
}

void chrome_page(int p) {
    for (int i = 0; i < P_COUNT; i++) {
        lv_obj_set_style_bg_color(s_nav[i], i == p ? C_LINE : C_RAIL, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s_nav[i], 0), i == p ? C_ACC : C_DIM, 0);
    }
}

void badges_update(void) {
    int u = chat_unread_total(), a = s_attn_n;
    lv_obj_t *bc = s_badge[P_CHAT], *ba = s_badge[P_ALERTS];
    char t[12];
    if (bc) { if (u) { snprintf(t, sizeof t, "%d", u > 99 ? 99 : u); set_text_if(bc, t); lv_obj_clear_flag(bc, LV_OBJ_FLAG_HIDDEN); } else lv_obj_add_flag(bc, LV_OBJ_FLAG_HIDDEN); }
    if (ba) { if (a) { snprintf(t, sizeof t, "%d", a > 99 ? 99 : a); set_text_if(ba, t); lv_obj_clear_flag(ba, LV_OBJ_FLAG_HIDDEN); } else lv_obj_add_flag(ba, LV_OBJ_FLAG_HIDDEN); }
}

void chrome_tick(const ui_ctx_t *c) {
    const hx_status_t &st = c->st;
    char buf[160], tbuf[32] = "--:--";
    if (st.clock_set) { time_t t = st.clock; struct tm tm; localtime_r(&t, &tm); strftime(tbuf, sizeof tbuf, "%a %H:%M", &tm); }
    set_text_if(s_top_name, st.named ? st.name : "(unnamed)");
    net_status_t nst; net_get_status(&nst);
    char upl[24] = "";                                        // MQTT uplinks, kept apart from the radio counters
    if (nst.connected && s_ops.up_on) snprintf(upl, sizeof upl, "MQTT %d/%d   ", s_ops.up_ok, s_ops.up_on);
    snprintf(buf, sizeof buf, "%s%s   " LV_SYMBOL_GPS " %s   RX %lu  TX %lu   %s%s",
             nst.connected ? LV_SYMBOL_WIFI "  " : "", st.radio_ok ? "SMF" : "RADIO FAIL", st.gps_fix ? "fix" : st.gps_data ? "searching" : "no GPS",
             (unsigned long)st.rx, (unsigned long)st.tx, upl, tbuf);
    set_text_if(s_top_right, buf);
    if (c->second) badges_update();
}
