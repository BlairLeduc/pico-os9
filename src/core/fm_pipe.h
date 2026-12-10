/* fm_pipe.h — Native ARM OS-9 Level 2 PipeMan (unnamed & named pipes).
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 * Implements /pipe (anonymous) and /pipe/<name> (named) with blocking
 * read/write, EOF detection on writer close, and SS.Ready/SS.Size/SS.EOF/SS.SSig.
 */
#ifndef PICO_OS9_FM_PIPE_H
#define PICO_OS9_FM_PIPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "os9_defs.h"
#include "os9_kernel.h"

typedef enum {
    OS9_PIPE_STEP_DONE  = 0,
    OS9_PIPE_STEP_BLOCK = 1,
} os9_pipe_step_t;

typedef struct {
    bool     in_use;
    bool     named;
    char     name[OS9_DIR_NM_MAX + 1u];

    uint8_t  buf[OS9_PIPE_BUF_SIZE];
    uint16_t head;      /* next write index                                  */
    uint16_t tail;      /* next read index                                   */
    uint16_t count;     /* bytes currently buffered                          */

    uint16_t open_refs; /* total open handles (including I$Dup & F$Fork)     */
    uint8_t  owner_pid;

    /* SS.SSig armed notification on data ready. */
    uint8_t  ssig_pid;
    uint8_t  ssig_code;
} os9_pipe_t;

typedef struct {
    os9_pipe_t slots[OS9_MAX_PIPES];
} os9_pipeman_t;

typedef struct {
    os9_pipe_t *pipe;
    uint8_t     mode;
} os9_pipe_path_t;

void    os9_pipeman_init(os9_pipeman_t *pm);

/* Open or create an anonymous ("") or named ("foo") pipe. */
uint8_t os9_pipe_open(os9_pipeman_t *pm, const char *rel_path, uint8_t mode,
                      uint8_t owner_pid, os9_pipe_path_t *out);

/* Increment/decrement open_refs when path is duplicated (I$Dup/F$Fork) or closed. */
void    os9_pipe_dup(os9_pipe_path_t *p);
void    os9_pipe_close(os9_pipe_path_t *p, uint8_t pid);

/* Delete an idle named pipe (/pipe/<name>). */
uint8_t os9_pipe_delete(os9_pipeman_t *pm, const char *rel_path);

/* Non-blocking step for I$Read / I$ReadLn directly into guest memory `[buf_addr]`. */
os9_pipe_step_t os9_pipe_read_step(os9_pipe_path_t *p, os9_proc_t *proc,
                                   uint16_t buf_addr, uint16_t req,
                                   bool line_mode, uint16_t *io_done,
                                   uint8_t *out_err);

/* Non-blocking step for I$Write / I$WritLn directly from guest memory `[buf_addr]`. */
os9_pipe_step_t os9_pipe_write_step(os9_pipe_path_t *p, os9_proc_t *proc,
                                    uint16_t buf_addr, uint16_t req,
                                    bool line_mode, uint16_t *io_done,
                                    os9_kernel_t *k, uint8_t *out_err);

/* GetStat / SetStat on a pipe path. */
uint8_t os9_pipe_getstt(os9_pipe_path_t *p, os9_proc_t *proc, uint8_t code);
uint8_t os9_pipe_setstt(os9_pipe_path_t *p, os9_proc_t *proc, uint8_t code,
                        os9_kernel_t *k);

#endif /* PICO_OS9_FM_PIPE_H */
