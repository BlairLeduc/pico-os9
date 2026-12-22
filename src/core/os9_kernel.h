/* os9_kernel.h — Native ARM OS-9 Level 2 kernel: processes, scheduler, signals & syscalls.
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 * Implements all Tier A system calls (design.md §4.4) with clean extension
 * hooks for M3 file managers (RBF, SCF, PipeMan, PCF) and F$Load.
 */
#ifndef PICO_OS9_KERNEL_H
#define PICO_OS9_KERNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "os9_defs.h"
#include "os9_mem.h"
#include "os9_mod.h"
#include "os9_vm.h"

typedef enum {
    OS9_PROC_FREE       = 0,
    OS9_PROC_READY      = 1,
    OS9_PROC_SLEEP      = 2,
    OS9_PROC_WAIT_CHILD = 3,
    OS9_PROC_WAIT_IO    = 4,
    OS9_PROC_ZOMBIE     = 5,
} os9_proc_state_t;

typedef struct {
    uint8_t year;   /* years since 1900 (e.g. 126 = 2026) */
    uint8_t month;  /* 1..12                              */
    uint8_t day;    /* 1..31                              */
    uint8_t hour;   /* 0..23                              */
    uint8_t min;    /* 0..59                              */
    uint8_t sec;    /* 0..59                              */
    uint8_t tick;   /* 0..OS9_TPS-1                       */
} os9_time_t;

typedef struct {
    os9_vm_t         vm;

    os9_proc_state_t state;
    uint8_t          pid;
    uint8_t          parent_pid;
    uint8_t          sibling_pid;
    uint8_t          child_pid;

    uint16_t         user_id;
    uint8_t          priority;
    uint8_t          age;
    uint8_t          p_state_flags;       /* OS9_PS_* flags for F$GPrDsc   */

    uint8_t          data_pages;          /* P$PagCnt (256-byte pages)     */
    uint8_t          data_blocks;         /* 8 KB DAT slots used for data  */

    uint16_t         p_modul;             /* logical addr of primary mod   */
    int              primary_mod_idx;     /* moddir index of primary mod   */
    uint16_t         slot_links[OS9_DAT_SLOTS]; /* P$Links per DAT slot    */
    uint8_t          held_slots;          /* bit per slot whose block this
                                           * process holds a reference to:
                                           * its data, SS.MpGPB, F$MapBlk.
                                           * Released once when the slot is
                                           * emptied; other slots (modules,
                                           * SS.AScrn) are only unmapped   */
    uint8_t          data_slots;          /* bit per slot whose block is the
                                           * process's own data (F$Mem)    */
    uint8_t          n_parked;
    uint16_t         parked[OS9_MAX_PARKED]; /* own data blocks F$ClrBlk took
                                           * out of the DAT: still the
                                           * process's, as in NitrOS-9,
                                           * until F$Exit or F$Chain       */

    uint8_t          pending_sig;         /* P$Signal / zombie exit status */
    uint16_t         sig_vec;             /* P$SigVec                      */
    uint16_t         sig_dat;             /* P$SigDat                      */

    bool             sleep_timed;
    bool             sleep_preserve_x;    /* true for SS.Tone (don't clobber X) */
    uint16_t         sleep_ticks;

    /* Per-process I/O paths (populated by M3 file managers). */
    uint8_t          paths[OS9_PROC_PATHS];
    uint8_t          dio[16];             /* P$DIO (CWD/CXD info)          */
    uint8_t          sel_path;            /* P$SelP                        */

    /* Accounting / creation timestamp (F$GPrDsc). */
    uint32_t         u_ticks;
    uint32_t         s_ticks;
    uint32_t         f_calls;
    uint32_t         i_calls;
    uint8_t          date_beg[3];
    uint8_t          time_beg[3];
} os9_proc_t;

struct os9_kernel_s;

/* Extension hooks for M3 I/O subsystem & F$Load (all optional; NULL safe). */
typedef struct {
    void *ctx;

    /* Handle an I$* syscall (`func` in 0x80..0x91).
     * Return true to continue the VM slice, false to yield (blocked/exited). */
    bool (*on_io_call)(struct os9_kernel_s *k, os9_proc_t *p, uint8_t func, void *ctx);

    /* Load a module from storage when F$Link did not find it in memory.
     * `path` is NUL-terminated; returns OS9_E_OK and sets `*out_mod_idx`. */
    uint8_t (*on_load_module)(struct os9_kernel_s *k, os9_proc_t *p,
                              const char *path, uint8_t type_lang,
                              int *out_mod_idx, void *ctx);

    /* Inherit CWD/CXD and duplicate paths 0..2 from parent to child on F$Fork. */
    void (*on_fork_io)(struct os9_kernel_s *k, os9_proc_t *parent,
                       os9_proc_t *child, void *ctx);

    /* Close all open paths on F$Exit. */
    void (*on_chain_io)(struct os9_kernel_s *k, os9_proc_t *p, void *ctx);
    void (*on_exit_io)(struct os9_kernel_s *k, os9_proc_t *p, void *ctx);

    /* Abort any in-flight blocking I/O when `p` is woken by a signal/kill. */
    void (*on_io_cancel)(struct os9_kernel_s *k, os9_proc_t *p, uint8_t sig, void *ctx);

    /* `p` has taken its pending signal, and there is room for another. */
    void (*on_signal_taken)(struct os9_kernel_s *k, os9_proc_t *p, void *ctx);

    /* Output F$PErr text (e.g. "Error #221\r") to stderr / log. */
    void (*on_perr)(struct os9_kernel_s *k, os9_proc_t *p,
                    const char *msg, size_t len, void *ctx);

    /* Notify platform RTC on F$STime (optional). */
    void (*on_stime)(struct os9_kernel_s *k, const os9_time_t *t, void *ctx);
} os9_io_hooks_t;

typedef struct os9_kernel_s {
    os9_mem_t         mem;
    os9_moddir_t      moddir;
    os9_proc_t        procs[OS9_MAX_PROCS];

    os9_vm_cpu_mode_t default_cpu_mode;
    uint8_t           next_pid;           /* starts at 2 (PID 1 reserved)  */
    int               current_slot;       /* index in procs[], or -1       */
    int               last_sched_slot;    /* round-robin cursor            */

    os9_time_t        time;
    uint64_t          total_ticks;
    uint64_t          total_cycles;

    /* Last abnormal VM fault (for diagnostics / `pcalc fault` / tests). */
    uint32_t          last_fault_seq;
    uint8_t           last_fault_pid;
    os9_vm_stop_t     last_fault_reason;
    uint16_t          last_fault_pc;
    uint16_t          last_fault_addr;
    uint16_t          last_fault_s;
    uint16_t          last_fault_u;
    uint16_t          last_fault_x;
    uint16_t          last_fault_y;
    uint8_t           last_fault_dp;
    uint8_t           last_fault_dat_prot[OS9_DAT_SLOTS];
    uint16_t          last_fault_mod_base;
    char              last_fault_mod[16];

    /* Last root-process (parent_pid == 0) exit code for host test runners. */
    uint8_t           last_root_exit_pid;
    uint8_t           last_root_exit_status;

    os9_io_hooks_t    io;

    /* Dedicated platform callbacks (preserved across os9_kernel_set_io_hooks). */
    void (*on_stime_cb)(struct os9_kernel_s *k, const os9_time_t *t, void *ctx);
    void  *on_stime_ctx;
    void (*on_bell_cb)(void *ctx);
    void  *on_bell_ctx;

    /* F$Alarm ($1E) CoCo 3 system alarm (level2/modules/clock.asm). */
    uint16_t          alarm_pid_sig;      /* 0=off, 1=bell, 0xFFFF=fired, else (pid<<8)|sig */
    uint8_t           alarm_pkt[6];       /* [year, month, day, hour, min, sec]             */

    /* F$TimAlm ($26) per-process tick alarms. */
    struct {
        bool     active;
        bool     cyclic;
        uint8_t  pid;
        uint8_t  sig;
        uint16_t id;
        uint16_t ticks_left;
        uint16_t reload_ticks;
    } timalms[OS9_MAX_TIMALMS];
    uint16_t          next_timalm_id;

    /* F$VIRQ ($27) virtual IRQ polling table (level2/modules/clock.asm). */
    struct {
        bool     active;
        uint8_t  pid;
        uint16_t pkt_addr;
    } virqs[OS9_MAX_VIRQS];
} os9_kernel_t;

/* Initialize kernel with physical RAM backing (`num_blocks * OS9_BLOCK_SIZE`). */
void os9_kernel_init(os9_kernel_t *k, uint8_t *ram_base, uint16_t num_blocks,
                     os9_vm_cpu_mode_t default_cpu_mode);

/* Attach optional M3 I/O hooks. */
void os9_kernel_set_io_hooks(os9_kernel_t *k, const os9_io_hooks_t *hooks);

/* Set platform F$STime write-back callback (e.g. DS3231 RTC on PicoCalc). */
void os9_kernel_set_stime_cb(os9_kernel_t *k,
                             void (*cb)(os9_kernel_t *k, const os9_time_t *t, void *ctx),
                             void *ctx);

/* Set platform bell callback for F$Alarm (D=1) bell alarms. */
void os9_kernel_set_bell_cb(os9_kernel_t *k, void (*cb)(void *ctx), void *ctx);

/* Set wall-clock time (year = year - 1900, month 1..12, day 1..31, etc.). */
void os9_kernel_set_time(os9_kernel_t *k, const os9_time_t *t);

/* Advance system clock by one 60 Hz tick, waking expired sleepers. */
void os9_kernel_tick(os9_kernel_t *k);

/* Spawn a top-level process (parent_pid = 0) from a module already in moddir.
 * `mod_name` is ASCII, `extra_pages` is optional B parameter, `params`/`param_len`
 * copied to top of data area. Returns new PID (>0) or 0 on error (`*out_err`). */
uint8_t os9_kernel_spawn(os9_kernel_t *k, const char *mod_name,
                         uint8_t type_lang, uint8_t extra_pages,
                         const void *params, uint16_t param_len,
                         uint8_t *out_err);

/* Lookup process by PID (returns NULL if free/nonexistent). */
os9_proc_t *os9_kernel_find_proc(os9_kernel_t *k, uint8_t pid);

/* Send signal `sig` to `target_pid` from kernel/hardware (e.g. Ctrl+C/E). */
uint8_t os9_kernel_send_signal(os9_kernel_t *k, uint8_t target_pid, uint8_t sig);

/* Run one scheduler step (execute up to `slice_cycles` on next ready process).
 * Returns true if a process executed, false if no process is currently READY. */
bool os9_kernel_step(os9_kernel_t *k, uint32_t slice_cycles);

/* Count active (non-FREE, non-ZOMBIE) processes. */
unsigned os9_kernel_active_procs(const os9_kernel_t *k);

/* Serialize a process descriptor into the exact 512-byte Level 2 P$* layout. */
void os9_kernel_serialize_procdesc(const os9_proc_t *p, uint8_t out[OS9_P_SIZE]);

/* Syscall return helpers (useful for M3 I/O hooks). */
void os9_sys_ok(os9_proc_t *p);
void os9_sys_err(os9_proc_t *p, uint8_t err);

#endif /* PICO_OS9_KERNEL_H */
