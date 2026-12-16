#pragma once
#include <stdint.h>
void ui_start(void);

#ifdef __cplusplus
extern "C"
#endif
uint8_t ui_saved_brightness(void);   // saved Settings brightness, 5..100
