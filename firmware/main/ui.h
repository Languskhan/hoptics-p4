#pragma once
#include <stdint.h>
void ui_start(void);
void ui_open_dm(const uint8_t pub6[6], const char *name);

#ifdef __cplusplus
extern "C"
#endif
uint8_t ui_saved_brightness(void);   // saved Settings brightness, 5..100
