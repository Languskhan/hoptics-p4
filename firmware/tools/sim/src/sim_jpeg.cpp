// The P4's JPEG hardware on a PC: LVGL's tjpgd behind the same calls (include/driver/jpeg_decode.h). RGB888 only.
#include <stdlib.h>
#include <string.h>
#include "driver/jpeg_decode.h"
#include "src/libs/tjpgd/tjpgd.h"

struct jpeg_decoder_t { int unused; };
struct Src { const uint8_t *p; size_t left; uint8_t *out; size_t w; };
static size_t rd(JDEC *j, uint8_t *b, size_t n) {
    Src *s = (Src *)j->device; if (n > s->left) n = s->left;
    if (b) memcpy(b, s->p, n);
    s->p += n; s->left -= n; return n;
}
static int wr(JDEC *j, void *bmp, JRECT *r) {            // tjpgd as LVGL ships it writes blue first
    Src *s = (Src *)j->device; const uint8_t *b = (const uint8_t *)bmp;
    for (int y = r->top; y <= r->bottom; y++)
        for (int x = r->left; x <= r->right; x++, b += 3) { uint8_t *o = s->out + ((size_t)y * s->w + (size_t)x) * 3; o[0] = b[2]; o[1] = b[1]; o[2] = b[0]; }
    return 1;
}
esp_err_t jpeg_new_decoder_engine(const jpeg_decode_engine_cfg_t *, jpeg_decoder_handle_t *h) { *h = new jpeg_decoder_t(); return ESP_OK; }
esp_err_t jpeg_del_decoder_engine(jpeg_decoder_handle_t h) { delete h; return ESP_OK; }
esp_err_t jpeg_decoder_get_info(const uint8_t *b, uint32_t n, jpeg_decode_picture_info_t *i) {
    static uint8_t work[8192]; Src s = {b, n, NULL, 0}; JDEC j;
    if (jd_prepare(&j, rd, work, sizeof work, &s) != JDR_OK) return ESP_FAIL;
    i->width = j.width; i->height = j.height; return ESP_OK;
}
esp_err_t jpeg_decoder_process(jpeg_decoder_handle_t h, const jpeg_decode_cfg_t *, const uint8_t *b, uint32_t n, uint8_t *out, uint32_t out_n, uint32_t *got) {
    static uint8_t work[8192]; Src s = {b, n, out, 0}; JDEC j;
    if (!h || jd_prepare(&j, rd, work, sizeof work, &s) != JDR_OK) return ESP_FAIL;
    s.w = j.width;
    if ((size_t)j.width * j.height * 3 > out_n) return ESP_FAIL;
    const unsigned mx = j.msx * 8u, my = j.msy * 8u; uint16_t rst = 0, rsc = 0;      // LVGL's copy has no jd_decomp: the same loop
    for (unsigned y = 0; y < j.height; y += my)
        for (unsigned x = 0; x < j.width; x += mx) {
            if (j.nrst && rst++ == j.nrst) { if (jd_restart(&j, rsc++) != JDR_OK) return ESP_FAIL; rst = 1; }
            if (jd_mcu_load(&j) != JDR_OK || jd_mcu_output(&j, wr, x, y) != JDR_OK) return ESP_FAIL;
        }
    if (got) *got = (uint32_t)j.width * j.height * 3;
    return ESP_OK;
}
