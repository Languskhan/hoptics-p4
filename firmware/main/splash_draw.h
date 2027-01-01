// The start-up splash's pictures: the four animations of Hoptics Zero, drawn for this screen. Drawing only, no screen,
// clock or tasks (host-tested by test/splash_test.cpp). splash.cpp shows one while the console starts.
#pragma once
#include <stddef.h>
#include <stdint.h>
enum { SPLASH_W = 1024, SPLASH_H = 600, SPLASH_BAND = 8, SPLASHES = 4 };   // drawn a band of rows at a time, so it stays in the cache
#define SPLASH_DONE 8.6f                             // seconds: from here on the whole picture is there
size_t splash_mem(void);                             // bytes of working memory splash_frame needs (zeroed once)
// One RGB565 frame. which: 0 Signal, 1 First hop, 2 Waterfall, 3 Ridgeline; t: seconds since the first frame; bar: 0..1,
// how far the start-up is. Anything out of range is pulled into it. Only what changed since the last frame is drawn, so fb
// must still hold that one; mem zeroed again starts afresh. band, if given, is called after each band that changed.
void splash_frame(int which, float t, float bar, uint16_t *fb, void *mem, void (*band)(uint16_t *px, size_t bytes));
