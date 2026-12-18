// Hoptics Link: your other Hoptics boards (Hoptics Scope, Hoptics-MC, Hoptics MT) on the same Wi-Fi.
// Find (UDP broadcast, only when you tap Find), pair with a code typed on the board, then every 30 s each
// paired board is asked for its status over HTTP; a reply counts only if it is signed with that board's
// pairing key. Read-only: the console never sends a board a command. No radio is used. Spec: docs/hoptics-link.md
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "link_fmt.h"

#ifdef __cplusplus
extern "C" {
#endif
#define LINK_PEERS 8
#define LINK_FOUND 8

enum link_state { LK_WAIT = 0, LK_ONLINE, LK_OFFLINE, LK_BADKEY };
typedef struct {
    link_hello_t h;              // id, name, kind, fw, port
    char ip[16];
    uint8_t state;               // link_state
    uint32_t seen_s;             // seconds since the last good reply (UINT32_MAX = never)
    link_stat_t st;              // last good status
    char err[60];
} link_view_t;

void link_start(void);
bool link_find(void);                                        // starts a search (about 3 s); false while one runs
bool link_finding(void);
int  link_found(link_hello_t *out, char ips[][16], int max); // boards that answered and aren't paired yet
// Pair the found board 'id': makes its code (shown once, "XXXX-XXXX-XXXX-XXXX") and keeps the board.
bool link_pair(const char *id, char code_out[20], char *err, size_t en);
void link_forget(const char *id);
int  link_get(link_view_t *out, int max);
uint32_t link_version(void);                                 // changes when anything above changes
#ifdef __cplusplus
}
#endif
