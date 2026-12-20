// Simulator stand-in: no JPEG hardware (tiles don't load in the simulator anyway).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
typedef struct jpeg_decoder_t *jpeg_decoder_handle_t;
typedef enum { JPEG_DECODE_OUT_FORMAT_RGB888 = 0 } jpeg_dec_output_format_t;
typedef enum { JPEG_DEC_RGB_ELEMENT_ORDER_BGR = 0, JPEG_DEC_RGB_ELEMENT_ORDER_RGB = 1 } jpeg_dec_rgb_element_order_t;
typedef enum { JPEG_YUV_RGB_CONV_STD_BT601 = 0 } jpeg_yuv_rgb_conv_std_t;
typedef enum { JPEG_DEC_ALLOC_INPUT_BUFFER = 0, JPEG_DEC_ALLOC_OUTPUT_BUFFER = 1 } jpeg_dec_buffer_alloc_direction_t;
typedef struct { jpeg_dec_output_format_t output_format; jpeg_dec_rgb_element_order_t rgb_order; jpeg_yuv_rgb_conv_std_t conv_std; } jpeg_decode_cfg_t;
typedef struct { int intr_priority; int timeout_ms; } jpeg_decode_engine_cfg_t;
typedef struct { uint32_t width, height; int sample_method; } jpeg_decode_picture_info_t;
typedef struct { jpeg_dec_buffer_alloc_direction_t buffer_direction; } jpeg_decode_memory_alloc_cfg_t;
static inline esp_err_t jpeg_new_decoder_engine(const jpeg_decode_engine_cfg_t *, jpeg_decoder_handle_t *h) { *h = NULL; return ESP_FAIL; }
static inline esp_err_t jpeg_decoder_get_info(const uint8_t *, uint32_t, jpeg_decode_picture_info_t *) { return ESP_FAIL; }
static inline esp_err_t jpeg_decoder_process(jpeg_decoder_handle_t, const jpeg_decode_cfg_t *, const uint8_t *, uint32_t, uint8_t *, uint32_t, uint32_t *) { return ESP_FAIL; }
static inline void *jpeg_alloc_decoder_mem(size_t size, const jpeg_decode_memory_alloc_cfg_t *, size_t *got) { void *p = malloc(size); if (got) *got = p ? size : 0; return p; }
