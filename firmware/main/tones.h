// Notification tones: a built-in library, up to 8 of your own (RTTTL text in NVS), and which tone each event plays.
// UI task only.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "tone_rtttl.h"

enum { TE_DM = 0, TE_CHAN, TE_ALERT, TE_COUNT };
#define TONE_USER_MAX 8
#define TONE_OFF 0xFF                 // event plays nothing
#define TONE_USER0 100                // ids 100..107 = your tones; 0..TONE_BUILTIN_N-1 = built-in

const char *tone_event_name(int ev);
int tone_builtin_count(void);
// RTTTL text of a tone id (NULL if none / empty slot). name gets its display name.
const char *tone_text(int id, char *buf, size_t n);
bool tone_name(int id, char *out, size_t n);
int tone_for(int ev);                 // id chosen for an event
void tone_assign(int ev, int id);     // saved
uint8_t tone_wave(void); void tone_set_wave(uint8_t w);
uint8_t tone_vol(void);  void tone_set_vol(uint8_t v);
bool tone_play_id(int id);            // preview / play; false if it can't be parsed
bool tone_play_text(const char *rtttl);
void tone_event(int ev);              // plays the event's tone (respects the chime switch)
// your tones: save into slot (0..7) or the first free one (slot -1). Returns slot, or -1 (bad tone / full).
int tone_user_save(int slot, const char *rtttl);
void tone_user_delete(int slot);      // events using it go back to their default
int tone_user_used(void);
