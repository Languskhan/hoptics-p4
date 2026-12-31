// Hoptics Chasqui: a team picture over the mesh only (no internet). The console is the command post; runners
// (Hoptics-MC handhelds, or anyone on the team channel with a MeshCore app) share positions, status and markers.
// Messages: chq_fmt.h. They ride on a private MeshCore channel whose 128-bit key is the team code.
// By itself it sends only a short "hears you" to each new runner, with the team's settings (10 s apart, never ahead of
// a tap). Everything else is sent because you tapped something, or you switched the position beacon on (5 minutes or longer apart,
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
    uint8_t role;                // CHR_* (kept on this console only)
    bool acked;                  // this console answered their call for help (^K ACK)
    uint32_t alarm_ms;           // when their call for help last sounded here (ms clock), 0 never
    char by[24];                 // a teammate on the way to them (^K ENRT), "" none
} chq_runner_t;
enum { CHR_NONE = 0, CHR_LEAD, CHR_MEDIC, CHR_SWEEP, CHR_DRIVER, CHR_N };   // roles: a label on the console, not sent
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
    bool own;                    // this console created the team: it sets the button names and quick reports. Joined: it takes them from the team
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
// ---- v2
bool chq_ack(const char *name, char *err, size_t en);        // answer a runner's call for help (^K ACK)
bool chq_reroll(char *err, size_t en);                       // the last roll call again, for those who haven't answered
int  chq_missing(void);                                      // runners who haven't answered the last roll call
const char *chq_st_label(int st);                            // the team's name for a status (^L), or its word
bool chq_st_offered(int st);                                 // a status button to show: S1-S3 only once named
// The status names and quick reports are set only by the command post that created the team (chq_state_t.own). They go
// out when set and again for new runners; the names also follow each roll call. A console that joined takes them from
// the team, and these two setters refuse there.
void chq_labels(char out[CHQ_LABELS][CHQ_LABEL + 1]);
bool chq_set_labels(const char in[CHQ_LABELS][CHQ_LABEL + 1], char *err, size_t en);   // saved, and sent to the team
int  chq_quicks(chq_quick_t out[CHQ_QUICKS]);                // the team's quick reports (count)
bool chq_set_quicks(const chq_quick_t *in, int n, char *err, size_t en);              // saved, and sent to the team
void chq_set_role(const char *name, uint8_t role);           // CHR_* (saved)
const char *chq_role_name(uint8_t role);
// ---- the web dashboard (any task): a JSON copy of the team picture, made on the UI task whenever it changes (never
// the team code or key), and actions put in a queue that the UI task runs with the same checks as the touch screen
enum { CW_STATUS = 1, CW_HELP, CW_POS, CW_ROLL, CW_REROLL, CW_ACK, CW_MARK, CW_UNMARK, CW_ROLE, CW_LABELS, CW_QUICKS };
typedef struct {
    uint8_t op; int n;           // n: the status, marker kind or role
    double lat, lon;             // CW_MARK
    char a[32];                  // a runner's name (CW_ACK, CW_ROLE) or a marker id (CW_UNMARK)
    char s[320];                 // a note or label; CW_LABELS: "name|name|..." as ^L; CW_QUICKS: "KEY=text|..." as ^U
} chq_wcmd_t;
size_t chq_web_json(char *out, size_t cap);                  // bytes copied (0: not ready, or cap too small)
bool chq_web_post(const chq_wcmd_t *c);                      // false: the queue is full (try again)
#ifdef __cplusplus
}
#endif
