/* sd_pcf.h — Core 1 FatFs RPC service for OS-9 /sd (DT.PCF, M5).
 *
 * Core 1 owns spi0 + FatFs exclusively (design.md §3.2, HW §10).
 * Every FatFs FIL/DIR/FILINFO lives in static SRAM (HW §2.3).
 * Core 0 mounts /sd through os9_pcf_mount() using sd_pcf_make_ops().
 */
#ifndef PICO_OS9_SD_PCF_H
#define PICO_OS9_SD_PCF_H

#include <stdbool.h>

#include "fm_pcf.h"

/* Core 1: reset static FatFs handle tables & RPC state (call after sd_blk_core1_init). */
void sd_pcf_core1_init(void);

/* Core 1: service one pending PCF RPC from Core 0 if present.
 * Returns true if an RPC was handled. */
bool sd_pcf_core1_poll(void);

/* Core 1: sync & close all open /sd handles (call BEFORE sd_blk_core1_shutdown). */
void sd_pcf_core1_shutdown(void);

/* Core 0: populate an os9_hostfs_ops_t backed by Core 1 FatFs RPCs. */
void sd_pcf_make_ops(os9_hostfs_ops_t *out_ops);

#endif /* PICO_OS9_SD_PCF_H */
