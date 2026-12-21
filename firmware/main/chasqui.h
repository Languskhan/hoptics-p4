// Hoptics Chasqui: a team picture over the mesh only (no internet). The console is the command post; runners
// (Hoptics-MC handhelds, or anyone on the team channel with a MeshCore app) share positions, status and markers.
// Messages: chq_fmt.h. They ride on a private MeshCore channel whose 128-bit key is the team code.
// Nothing is sent unless you tap something, or you switched the position beacon on (5 minutes or longer apart,
// longer when the mesh is busy). UI task only.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "chq_fmt.h"

#ifdef __cplusplus
extern "C" {
#endif
#define CHQ_RUNNERS 24
#define CHQ_MARKS 32
#define CHQ_LOG 96

typedef struct {
    char name[32];
    uint8_t st;                  // ST_*
    bool has_pos, help, me;      // me: this console
    bool post;                   // sent a roll call: another command post, not counted as a runner who didn't answer
    double lat, lon;
    uint32_t t_pos, t_seen;      // unix time of the last position, of the last message
    uint16_t ans_seq;            // last roll call answered
    uint8_t hops; float snr;
    char note[CHQ_NOTE];
} chq_runner_t;
typedef struct { char owner[32], id[4], label[25]; uint8_t kind; double lat, lon; uint32_t t; bool mine; } chq_mark_t;
enum { LG_POS = 0, LG_STAT, LG_HELP, LG_ROLL, LG_ANS, LG_MARK, LG_REPORT, LG_TEAM };
typedef struct { uint32_t t; uint8_t kind; char who[24]; char text[80]; } chq_log_t;

typedef struct {
    bool on;                     // in a team
    char team[24];
    int chan;                    // its channel slot, -1 while being added
    uint8_t my_st;
    uint8_t beacon_min;          // 0 = off
    uint16_t roll_seq; uint32_t roll_t;   // last roll call we sent (0 = none)
    uint32_t help_n;             // HELP calls received (changes = new alarm)
    char labels[CHQ_LABELS][CHQ_LABEL + 1]; // the team's names for the status buttons (chq_st_name)
    bool own;                    // this console created the team: it sets the button names. Joined: it takes them from the team
    uint32_t ver;                // changes when anything here or in the lists changes
} chq_state_t;

void chq_start(void);
void chq_tick(void);                                         // UI task, about once a second
void chq_get(chq_state_t *out);
int  chq_runners(chq_runner_t *out, int max);                // HELP first, then most recently heard
int  chq_marks(chq_mark_t *out, int max);
int  chq_log(chq_log_t *out, int max);                       // newest first
// Team: create (new random key) or join (typed code). Name: 1..23 printable characters, not starting with '#'.
bool chq_create(const char *team, char *err, size_t en);
bool chq_join(const char *team, const char *code, char *err, size_t en);
void chq_leave(void);
bool chq_code(char out[34], char hex[33]);                   // the team code to share (and the raw key as hex)
// Actions: true = queued; false and err says why (rate limit, no team, no position...)
bool chq_send_pos(char *err, size_t en);
bool chq_set_status(int st, const char *note, char *err, size_t en);
bool chq_help(const char *note, char *err, size_t en);
bool chq_roll(char *err, size_t en);
bool chq_mark(int kind, double lat, double lon, const char *label, char *err, size_t en);
bool chq_unmark(const char *id, char *err, size_t en);       // your own markers only
bool chq_report(int kind, const char *text, char *err, size_t en);
void chq_set_beacon(uint8_t minutes);                        // 0, 5, 10 or 15 (saved)
// The team's names for the status buttons (OK, MOVE, RALLY, OUT, S1, S2, S3; HELP stays HELP): set, saved and sent
// to the team as one ^L line. The console is the only place they are set; ^L from anyone else is logged and ignored.
// They go out again by themselves 3 s after each roll call, so late joiners pick them up.
bool chq_set_labels(const char labels[CHQ_LABELS][CHQ_LABEL + 1], char *err, size_t en);
bool chq_send_labels(char *err, size_t en);                  // send them again as they are
bool chq_st_offered(int st);                                 // a status button to show: S1-S3 only once named
#ifdef __cplusplus
}
#endif
