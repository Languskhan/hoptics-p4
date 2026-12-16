#include "ui_int.h"

// ================= ALERTS: the full attention list (Home shows the top 3) =================
static lv_obj_t *al_list, *al_head; static uint32_t al_sig = 1;
void build_alerts(lv_obj_t *pg) {
    lv_obj_t *c = panel(pg, 10, 10, CONTENT_W - 20, CONTENT_H - 20);
    al_head = text(c, &hx_f24, C_TEXT, 0, 0, "Alerts");
    lv_obj_t *n = text(c, &hx_f14, C_DIM, 0, 34, "Things on your mesh that need a look. Tap one to jump to it. Weather and outage alerts come later and are never sent to the mesh without your OK.");
    lv_obj_set_width(n, CONTENT_W - 60); lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    al_list = lv_obj_create(c);
    lv_obj_set_pos(al_list, 0, 80); lv_obj_set_size(al_list, CONTENT_W - 48, CONTENT_H - 120);
    lv_obj_set_style_bg_opa(al_list, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(al_list, 0, 0); lv_obj_set_style_pad_all(al_list, 0, 0);
    lv_obj_set_flex_flow(al_list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(al_list, 8, 0);
}
static void alerts_render(void) {
    uint32_t sig = 2166136261u;                                       // rebuild only when the list really changed
    for (int i = 0; i < s_attn_n; i++) { const char *f[3] = { s_attn[i].tag, s_attn[i].title, s_attn[i].sub };
        for (int k = 0; k < 3; k++) for (const char *q = f[k]; *q; q++) sig = (sig ^ (uint8_t)*q) * 16777619u; }
    sig ^= (uint32_t)s_attn_n;
    if (sig == al_sig) return;
    al_sig = sig;
    char h[40]; snprintf(h, sizeof h, s_attn_n ? "Alerts  (%d)" : "Alerts", s_attn_n); lv_label_set_text(al_head, h);
    lv_obj_clean(al_list);
    if (!s_attn_n) { lv_obj_t *l = text(al_list, &hx_f18, C_OK, 0, 0, LV_SYMBOL_OK "  All clear. Your repeaters and uplinks look good."); (void)l; return; }
    for (int i = 0; i < s_attn_n; i++) {
        const attn_t *a = &s_attn[i];
        lv_obj_t *b = lv_button_create(al_list);
        lv_obj_set_size(b, LV_PCT(100), 64); lv_obj_set_style_bg_color(b, C_CARD, 0); lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_border_side(b, LV_BORDER_SIDE_LEFT, 0); lv_obj_set_style_border_width(b, 4, 0); lv_obj_set_style_border_color(b, a->c, 0);
        lv_obj_t *t = text(b, &hx_f14, a->c, 4, 0, a->tag); (void)t;
        lv_obj_t *ti = text(b, &hx_f18, C_TEXT, 110, -2, a->title); lv_obj_set_width(ti, 520); lv_label_set_long_mode(ti, LV_LABEL_LONG_DOT);
        lv_obj_t *su = text(b, &hx_f14, C_DIM, 110, 24, a->sub); lv_obj_set_width(su, 640); lv_label_set_long_mode(su, LV_LABEL_LONG_DOT);
        lv_obj_add_event_cb(b, goto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)a->page);
    }
}
void alerts_tick(const ui_ctx_t *c) { if (s_page == P_ALERTS && (c->second || c->page_new)) alerts_render(); }
