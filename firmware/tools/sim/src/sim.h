// Hoptics P4 UI simulator: shared declarations between the simulator's own files.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "node.h"
extern uint64_t g_sim_ms;                 // simulated ms since boot (drives esp_timer_get_time and lv_tick)
#define SIM_BOOT_MS (5ull * 3600 * 1000)  // the UI starts 5 h after "boot", so the fake history has a past
#define SIM_UNIX_AT_BOOT 1797427800u      // clock time at boot: 2026-12-16 05:30 PST, so the UI starts at 10:30
void sim_note(const char *fmt, ...);      // "[stub] ..." line in the log: what a tap made the firmware do
void sim_data_init(void);
// knobs the script can turn (see README: "set")
struct sim_knobs_t { bool gps_fix, clock_set, wifi, radio_ok, named; int ota_state; int live_rx; int ft; int rs; bool busy; int rx, rxsent, rxlate; };
// ft: field test 0 idle (no session), 1 running, 2 paused, 3 finished (summary). rs: state of the repeater-stats job
// (repstat.h rs_state; default 2 = waiting for Placerville RPT's login answer). busy: the mesh task's command queue is
// full (chat sends and resends are refused: hx_cmd_send_* / hx_cmd_resend return false).
extern sim_knobs_t g_knobs;
void sim_team_msg(const char *who, const char *text);   // incoming, on the Chasqui team channel
void sim_inject_msg(bool dm, const char *from, const char *text);   // incoming message (as if heard on the air)
const hx_pkt_t *sim_packet(int i);        // i-th newest packet now visible to the UI (NULL if none)
const hx_contact_t *sim_contact(int i);   // i-th contact (NULL past the end)
int sim_contact_find(const char *name_part);
void sim_heard_advert(int contact, int hops, bool other);   // its advert heard here (packet log + last heard); other: another node's too
// Reach stand-ins (sim_reach.cpp). rx: 0 server answers, 1 no server set, 2 no Wi-Fi, 3 loading forever,
// 4 error + back-off, 5 empty answers, 6 hostile (longest names, odd characters, every list full and cut).
// rxsent: sent log 0 normal, 1 empty, 2 full and hostile. rxlate: ms after open before the server side knows the
// server and Wi-Fi (as if only the feed task set them), then Wi-Fi follows "set wifi" (0 off).
void sim_reach_advert(bool flood);        // hx_cmd_advert went out: a new sent-log entry
int sim_reach_asks(int kind);             // server asks of this RX_Q_* kind taken since the last call (then reset)
void sim_reach_bump(void);                // seq bumps with nothing new in the result
