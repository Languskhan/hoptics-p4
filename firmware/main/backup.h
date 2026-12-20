// Settings backup and restore (Settings > Backup & restore). One passphrase-locked .hxb file in /sd/files (the
// folder the web dashboard lists, so it can be downloaded or uploaded there). Format: bk_fmt.h.
// Restore is two steps: open (decrypt and check, nothing written) then apply (staged in NVS and written at the
// next start, before the radio and screen read any setting, so nothing running can overwrite it).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "bk_fmt.h"

#ifdef __cplusplus
extern "C" {
#endif
enum bk_state { BKS_IDLE = 0, BKS_BUSY, BKS_SAVED, BKS_READY, BKS_FAIL };
typedef struct {
    uint8_t state;               // bk_state
    char msg[140];               // what happened (shown as is)
    char file[52];               // saved or opened file name
    bk_info_t info;              // BKS_READY: what the backup holds
} bk_status_t;

#define BK_LIST_MAX 8
bool bk_save(const char *pass);                              // starts; false if busy, no PSRAM or a short passphrase
bool bk_open_file(const char *name, const char *pass);       // starts; BKS_READY when good
bool bk_apply(void);                                         // after BKS_READY: stage it and restart (never returns on success)
void bk_cancel(void);                                        // forget an opened backup (wiped from memory)
void bk_get_status(bk_status_t *out);
int  bk_list(char names[][52], int max);                     // .hxb files on the card, newest first
void bk_boot_apply(void);                                    // main.cpp, right after NVS starts
#ifdef __cplusplus
}
#endif
