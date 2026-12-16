// Repeater stats over a guest login: the mesh task logs in to one repeater (guest or read-only password, blank by
// default), asks for its status (REQ_TYPE_GET_STATUS) and keeps the last two readings per repeater in PSRAM.
// Read-only: only a login and a status request are ever sent, never a CLI/admin command.
// One exchange at a time; rate limits (see repstat_parse.h) are enforced on the mesh task, the UI only mirrors them.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "repstat_parse.h"

#define RS_TABLE_MAX 32              // repeaters whose last readings are kept (oldest dropped)

enum rs_state {
    RS_IDLE = 0,
    RS_SENDING,                      // asked: the mesh task hasn't sent the login yet
    RS_LOGIN,                        // login sent, waiting for the answer
    RS_STATUS,                       // logged in, status request sent, waiting
    RS_DONE,                         // reading stored
    RS_F_NOANSWER,                   // login not answered in time: wrong password, or out of range
    RS_F_DENIED,                     // the repeater answered and refused the login
    RS_F_TIMEOUT,                    // logged in, but the status reply never came
    RS_F_BADREPLY,                   // a reply came but failed the checks
    RS_F_SEND,                       // couldn't send (no packet buffer)
    RS_F_NOTREPEATER,                // contact gone, or not a repeater
    RS_F_WAIT,                       // refused by the rate limit
    RS_F_BADPW,                      // password not printable ASCII / too long
};

typedef struct {
    uint32_t seq;                    // changes whenever anything here changes
    uint8_t state;
    uint8_t pub[6];                  // the repeater this exchange is for
    bool flood;                      // the login went out as a flood (no stored route)
    uint8_t hops;                    // stored route length when sent (if !flood)
    uint32_t t_start_ms, timeout_ms; // current step: when it started and how long we wait
    uint8_t perms, fw;               // from the login reply
    bool saved;                      // the password was remembered for this repeater
    bool not_saved_admin;            // "remember" was ticked but the password gave more than read-only rights: not stored
    bool not_saved_full;             // "remember" was ticked but the store is full
    bool not_saved_unsure;           // "remember" was ticked but an earlier unanswered login here may have answered
    bool clock_unset;                // our clock wasn't set when the login went out (see ui_repstat.cpp)
} rs_job_t;

typedef struct {
    bool have, have_prev;
    uint32_t t_ms, prev_t_ms;        // ms clock when each reading arrived
    rs_stats_t cur, prev;
} rs_entry_t;

#ifdef __cplusplus
extern "C" {
#endif
// ---- UI side (any task) ----
// Ask for stats. pw may be NULL/"" (blank guest login, or the remembered password if use_saved). The password is
// copied into one RAM slot and wiped as soon as the mesh task has sent it (or saved it, if remember is set and the
// login worked). Returns false (nothing queued) when another exchange is running or the slot is taken.
bool repstat_request(const uint8_t pub6[6], const char *pw, bool remember, bool use_saved);
void repstat_get_job(rs_job_t *out);
bool repstat_get(const uint8_t pub6[6], rs_entry_t *out);          // last readings for this repeater
uint32_t repstat_wait_ms(const uint8_t pub6[6]);                   // 0 = may ask now
bool repstat_pw_saved(const uint8_t pub6[6]);                      // a password is remembered (never returned)
void repstat_pw_forget(const uint8_t pub6[6]);

// ---- mesh task side (called from node.cpp) ----
void repstat_tick(void);
void repstat_on_response(const uint8_t *pub, uint8_t type, const uint8_t *data, int len);

// ---- provided by node.cpp (mesh task only) ----
// Return MeshCore's MSG_SEND_* (0 failed, 1 flood, 2 direct), or -1 if no such contact. type/path_len: the contact's.
int hx_mesh_login(const uint8_t pub6[6], const char *pw, uint8_t *type, uint8_t *path_len);
int hx_mesh_status_req(const uint8_t pub6[6], uint32_t *tag, uint8_t *path_len);
#ifdef __cplusplus
}
#endif
