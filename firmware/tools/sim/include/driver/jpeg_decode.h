// Simulator stand-in for the P4 JPEG hardware: decodes in software with stb_image (public domain, include/stb_image.h)
// so theme background pictures (and cached USGS tiles) show in the simulator. RGB888 out, like the board.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "esp_err.h"
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "../stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
typedef struct jpeg_decoder_t *jpeg_decoder_handle_t;
typedef enum { JPEG_DECODE_OUT_FORMAT_RGB888 = 0 } jpeg_dec_output_format_t;
typedef enum { JPEG_DEC_RGB_ELEMENT_ORDER_BGR = 0, JPEG_DEC_RGB_ELEMENT_ORDER_RGB = 1 } jpeg_dec_rgb_element_order_t;
typedef enum { JPEG_YUV_RGB_CONV_STD_BT601 = 0 } jpeg_yuv_rgb_conv_std_t;
typedef enum { JPEG_DEC_ALLOC_INPUT_BUFFER = 0, JPEG_DEC_ALLOC_OUTPUT_BUFFER = 1 } jpeg_dec_buffer_alloc_direction_t;
typedef struct { jpeg_dec_output_format_t output_format; jpeg_dec_rgb_element_order_t rgb_order; jpeg_yuv_rgb_conv_std_t conv_std; } jpeg_decode_cfg_t;
typedef struct { int intr_priority; int timeout_ms; } jpeg_decode_engine_cfg_t;
typedef struct { uint32_t width, height; int sample_method; } jpeg_decode_picture_info_t;
typedef struct { jpeg_dec_buffer_alloc_direction_t buffer_direction; } jpeg_decode_memory_alloc_cfg_t;
static inline esp_err_t jpeg_new_decoder_engine(const jpeg_decode_engine_cfg_t *, jpeg_decoder_handle_t *h) { *h = (jpeg_decoder_handle_t)1; return ESP_OK; }
static inline esp_err_t jpeg_del_decoder_engine(jpeg_decoder_handle_t) { return ESP_OK; }
static inline esp_err_t jpeg_decoder_get_info(const uint8_t *b, uint32_t n, jpeg_decode_picture_info_t *pi) {
    int w, h, c; if (!stbi_info_from_memory(b, (int)n, &w, &h, &c)) return ESP_FAIL;
    pi->width = (uint32_t)w; pi->height = (uint32_t)h; pi->sample_method = 0; return ESP_OK;
}
static inline esp_err_t jpeg_decoder_process(jpeg_decoder_handle_t, const jpeg_decode_cfg_t *cfg, const uint8_t *in, uint32_t n,
                                             uint8_t *out, uint32_t out_n, uint32_t *got) {
    int w, h, c; uint8_t *p = stbi_load_from_memory(in, (int)n, &w, &h, &c, 3);
    if (!p) return ESP_FAIL;
    size_t sz = (size_t)w * h * 3;
    if (sz > out_n) { stbi_image_free(p); return ESP_FAIL; }
    if (cfg->rgb_order == JPEG_DEC_RGB_ELEMENT_ORDER_BGR) for (size_t i = 0; i < sz; i += 3) { uint8_t t = p[i]; p[i] = p[i + 2]; p[i + 2] = t; }
    memcpy(out, p, sz); stbi_image_free(p); *got = (uint32_t)sz; return ESP_OK;
}
static inline void *jpeg_alloc_decoder_mem(size_t size, const jpeg_decode_memory_alloc_cfg_t *, size_t *got) { void *p = malloc(size); if (got) *got = p ? size : 0; return p; }
