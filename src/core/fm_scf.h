/* fm_scf.h — Native ARM OS-9 Level 2 SCF (Sequential Character File Manager).
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 * Handles /term, /t1, /nil, and future /w1../w7 windows over an abstract
 * character TX callback + RX ring buffer.
 */
#ifndef PICO_OS9_FM_SCF_H
#define PICO_OS9_FM_SCF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "os9_defs.h"
#include "os9_kernel.h"

#define OS9_SCF_RX_SIZE 256u

typedef enum {
    OS9_SCF_STEP_DONE  = 0, /* operation completed (check out_err)           */
    OS9_SCF_STEP_BLOCK = 1, /* need more RX input; caller should wait_io     */
} os9_scf_step_t;

typedef struct {
    bool     active;
    bool     is_null;          /* true for /nil (sink TX, EOF RX)            */
    void    *tx_ctx;
    void   (*tx_byte)(void *ctx, uint8_t ch);
    bool   (*tx_ready)(void *ctx); /* optional: false -> block writer (OS9_PROC_WAIT_IO) */

    /* Optional: false while the device still acts on what it was sent, as SSPak
     * speaks a line. A write returns once it is true, and the device is the
     * writer's until then, as SCF's V.BUSY has it. */
    bool   (*tx_done)(void *ctx);
    uint8_t  busy_pid;         /* V.BUSY, for a device with tx_done; 0 none  */

    /* Optional: what I$Open may ask for (0: anything), and what a device's
     * descriptor says of its driver. A device of these modes alone answers no
     * GetStat or SetStat but SS.Opt. */
    uint8_t     modes;
    const char *driver;
    uint32_t    port;          /* extended page and address, 24 bits         */

    /* Optional extended driver hooks (used by os9_win for WindInt/GrfDrv). */
    void    *drv_ctx;
    bool    (*is_busy)(void *ctx); /* true: I$Open fails, E$DevBsy */
    uint8_t (*tx_byte_ex)(void *ctx, os9_proc_t *proc, uint8_t ch);
    uint8_t (*on_getstt)(void *ctx, os9_proc_t *proc, uint8_t code);
    uint8_t (*on_setstt)(void *ctx, os9_proc_t *proc, uint8_t code,
                         os9_kernel_t *k);
    void   (*on_open)(void *ctx);
    void   (*on_close)(void *ctx);
    void   (*on_comst)(void *ctx, uint8_t par, uint8_t bau);

    uint16_t cols;             /* SS.ScSiz width (default 80 host, 53 board) */
    uint16_t rows;             /* SS.ScSiz height (default 24 host, 32 board)*/

    /* Default 32-byte PD.OPT copied to newly opened paths. */
    uint8_t  default_opts[OS9_PD_OPT_SIZE];

    /* Live RX ring buffer (fed by host stdin, keyboard, or UART). */
    uint8_t  rx_buf[OS9_SCF_RX_SIZE];
    uint16_t rx_head;
    uint16_t rx_tail;
    uint16_t rx_count;
    bool     eof_pending;      /* out-of-band host stdin EOF                 */
    bool     hung_up;          /* eof_pending is a lost carrier: E$HangUp    */

    /* Active signal & pause characters (synced from last path's PD.OPT). */
    uint8_t  int_char;         /* V.INTR (default Ctrl-C = 0x03)             */
    uint8_t  qut_char;         /* V.QUIT (default Ctrl-E = 0x05)             */
    uint8_t  psc_char;         /* V.PAUS (default Ctrl-W = 0x17)             */
    bool     paused;           /* output paused (PD.PAU page end or V.PAUS)  */
    bool     pause_consume;    /* consume next key because a writer blocked  */
    uint8_t  last_proc_pid;    /* V.LPRC (signal target PID)                 */

    /* SS.SSig armed notification (data ready signal). */
    uint8_t  ssig_pid;
    uint8_t  ssig_code;

    /* SS.KySns ($27) live key-sense bits and mode flag (vtio.asm, §8 #8). */
    uint8_t  kysns_bits;
    bool     kysns_mode;

    /* Line-editing state for active ReadLn on this device. */
    uint8_t  edit_buf[256];
    uint16_t edit_len;
    bool     edit_in_progress;
    uint8_t  last_line[256];
    uint16_t last_len;
} os9_scf_dev_t;

typedef struct {
    os9_scf_dev_t *dev;
    uint8_t        mode;
    uint8_t        opts[OS9_PD_OPT_SIZE];
    uint8_t        lines_left;
} os9_scf_path_t;

/* Initialize an SCF character device (or /nil when is_null=true). */
void os9_scf_dev_init(os9_scf_dev_t *dev, void (*tx_byte)(void *ctx, uint8_t ch),
                      void *tx_ctx, uint16_t cols, uint16_t rows, bool is_null);

/* Update console dimensions reported by SS.ScSiz (e.g. after mode switch). */
void os9_scf_set_size(os9_scf_dev_t *dev, uint16_t cols, uint16_t rows);

/* Update live SS.KySns bitmask from keyboard state. */
void os9_scf_set_kysns(os9_scf_dev_t *dev, uint8_t bits);

/* Decode OS-9 PD.BAU low nibble (0..10) to baud rate in Hz (defs/scf.d). */
uint32_t os9_scf_baud_hz(uint8_t bau_byte);

/* Decode OS-9 PD.PAR / PD.BAU into data bits (7/8), stop bits (1/2), and
 * parity (0=none, 1=odd, 2=even). */
void os9_scf_decode_format(uint8_t par_byte, uint8_t bau_byte,
                           uint8_t *data_bits, uint8_t *stop_bits,
                           uint8_t *parity);

/* Push one received byte into `dev`.
 * If the byte matches V.INTR or V.QUIT, it is NOT queued and `*out_sig` is set
 * to OS9_S_INTRPT or OS9_S_ABORT (else 0). */
bool os9_scf_push_rx(os9_scf_dev_t *dev, uint8_t ch, uint8_t *out_sig);

/* Signal out-of-band EOF on `dev` (e.g. scripted host stdin closed). */
void os9_scf_push_eof(os9_scf_dev_t *dev);

/* Bytes that are data and no keys: none of them signals or pauses. No more than
 * there is room for (OS9_SCF_RX_SIZE - rx_count) are taken. */
void os9_scf_push_data(os9_scf_dev_t *dev, const uint8_t *data, size_t len);

/* The carrier is lost: a read past what has come fails with E$HangUp. */
void os9_scf_push_hangup(os9_scf_dev_t *dev);

/* Forget what came, a line half read and who waits: a new caller's device. */
void os9_scf_reset(os9_scf_dev_t *dev);

/* Open/close an SCF path. */
uint8_t os9_scf_open(os9_scf_dev_t *dev, uint8_t mode, os9_scf_path_t *out);
void    os9_scf_close(os9_scf_path_t *p, uint8_t pid);

/* `pid` is done with the device it was writing to, if it was (V.BUSY). */
void    os9_scf_release(os9_scf_dev_t *dev, uint8_t pid);

/* Non-blocking step for I$Read / I$ReadLn directly into guest memory `[buf_addr]`.
 * Maintains `*io_done` across calls when OS9_SCF_STEP_BLOCK is returned. */
os9_scf_step_t os9_scf_read_step(os9_scf_path_t *p, os9_proc_t *proc,
                                 uint16_t buf_addr, uint16_t req,
                                 bool line_mode, uint16_t *io_done,
                                 uint8_t *out_err);

/* Non-blocking step for I$Write / I$WritLn (blocks if dev->tx_ready returns false). */
os9_scf_step_t os9_scf_write_step(os9_scf_path_t *p, os9_proc_t *proc,
                                  uint16_t buf_addr, uint16_t req,
                                  bool line_mode, uint16_t *io_done,
                                  uint8_t *out_err);

/* Write (`I$Write` when line_mode=false, `I$WritLn` when line_mode=true). */
uint8_t os9_scf_write(os9_scf_path_t *p, os9_proc_t *proc,
                      uint16_t buf_addr, uint16_t req,
                      bool line_mode, uint16_t *out_put);

/* GetStat / SetStat on an SCF path. */
uint8_t os9_scf_getstt(os9_scf_path_t *p, os9_proc_t *proc, uint8_t code);
uint8_t os9_scf_setstt(os9_scf_path_t *p, os9_proc_t *proc, uint8_t code,
                       os9_kernel_t *k);

#endif /* PICO_OS9_FM_SCF_H */
