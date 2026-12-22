/* os9_ini.h — Portable `/os9/os9.ini` boot configuration parser & formatter
 * (design.md §7 M9).
 *
 * Pure C11, zero Pico SDK headers, zero malloc/free (AGENTS.md).
 * Settings live exclusively on the SD card at `/os9/os9.ini` (written
 * atomically via `/os9/os9.ini.new` + rename on Core 1; zero internal flash
 * writes during normal operation).
 */
#ifndef PICO_OS9_INI_H
#define PICO_OS9_INI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "os9_joy.h"
#include "os9_vdg_gfx.h"
#include "os9_vm.h"

#define OS9_INI_KBD_UNSET  0xFFu   /* leave keyboard backlight untouched */

typedef enum {
    OS9_RAMDISK_PRESERVE = 0, /* keep /r0 across soft reboot if valid RBF, else format */
    OS9_RAMDISK_FORMAT   = 1, /* always format blank /r0 on boot */
    OS9_RAMDISK_PRELOAD  = 2, /* preload /r0 from SD image `ramdisk_path` */
} os9_ramdisk_mode_t;

typedef struct {
    char               dd_dev[8];                     /* empty/"h0" = /h0, or d0..d3/r0/sd */
    char               boot_disk[OS9_INI_PATH_MAX];   /* empty = auto-discover */
    char               drives[OS9_INI_DRIVES][OS9_INI_PATH_MAX];
    bool               drives_explicit[OS9_INI_DRIVES]; /* true if dN key was present */
    os9_vm_cpu_mode_t  cpu_mode;          /* default OS9_VM_CPU_6309_NAT     */
    uint8_t            console_sty;       /* OS9_STY_PC_40/53/64/80X32       */
    bool               status_bar;        /* default true                    */
    bool               subpixel;          /* view: default true, by sub-pixel */
    os9_artifacts_t    artifacts;         /* a VDG screen's: default simple  */
    os9_artifact_phase_t artifact_phase;  /* default blue                    */
    os9_joy_mode_t     joystick;          /* the keyboard joystick: default off */
    os9_ramdisk_mode_t ramdisk_mode;      /* default OS9_RAMDISK_PRESERVE    */
    char               ramdisk_path[OS9_INI_PATH_MAX];
    uint16_t           clock_mhz;         /* 0 = build default, 150, or 300  */
    uint32_t           vm_speed_khz;      /* 0 = Max (unthrottled), 100..20000 */
    uint8_t            lcd_bkl;           /* 0 = unchanged, else 16..240     */
    uint8_t            kbd_bkl;           /* 0xFF = unchanged, else 0..240   */
    bool               t1_shell;          /* auto-spawn a shell on /t1       */
    bool               net_listen;        /* `tcp listen` on /N, for inetd   */
    bool               startup;           /* run /dd/startup at boot (def on)*/
    int16_t            tz_offset_min;     /* RTC fallback TZ offset (minutes)*/
    bool               tz_offset_set;     /* true if tz_offset was explicit  */
    bool               loaded;            /* true if parsed from disk        */
} os9_ini_t;

/* Populate `cfg` with clean defaults. */
void os9_ini_defaults(os9_ini_t *cfg);

/* Parse INI text `data[0..len-1]` onto `cfg` (preserving any unset defaults).
 * Sets `cfg->loaded = true`. Returns count of recognized keys applied. */
unsigned os9_ini_parse(os9_ini_t *cfg, const char *data, size_t len);

/* Serialize `cfg` to clean human-readable INI text in `out[0..cap-1]`.
 * Always NUL-terminates when `cap > 0`. Returns byte length written (excluding NUL). */
size_t os9_ini_format(const os9_ini_t *cfg, char *out, size_t cap);

/* Helper: convert CPU mode to canonical string ("6809", "6309", "6309_emu"). */
const char *os9_ini_cpu_name(os9_vm_cpu_mode_t mode);

/* Helper: convert console STy to column count (40, 53, 64, 80). */
unsigned os9_ini_sty_cols(uint8_t sty);

#endif /* PICO_OS9_INI_H */
