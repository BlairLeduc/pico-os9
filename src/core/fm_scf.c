/* fm_scf.c — Native ARM OS-9 Level 2 SCF (Sequential Character File Manager).
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 */
#include "fm_scf.h"

#include <string.h>

static uint8_t to_upper_ascii(uint8_t c) {
    if (c >= 'a' && c <= 'z') {
        return (uint8_t)(c - ('a' - 'A'));
    }
    return c;
}

static uint8_t dev_tx_raw_ex(os9_scf_dev_t *dev, os9_proc_t *proc, uint8_t ch) {
    if (dev == NULL || dev->is_null) {
        return OS9_E_OK;
    }
    if (dev->tx_byte_ex != NULL) {
        return dev->tx_byte_ex(dev->drv_ctx, proc, ch);
    }
    if (dev->tx_byte != NULL) {
        dev->tx_byte(dev->tx_ctx, ch);
    }
    return OS9_E_OK;
}

static void dev_tx_raw(os9_scf_dev_t *dev, uint8_t ch) {
    (void)dev_tx_raw_ex(dev, NULL, ch);
}

static void dev_tx_cr(os9_scf_dev_t *dev, const uint8_t opts[OS9_PD_OPT_SIZE]) {
    dev_tx_raw(dev, OS9_C_CR);
    if (opts[OS9_SCF_ALF] != 0u) {
        dev_tx_raw(dev, OS9_C_LF);
    }
    for (uint8_t n = 0; n < opts[OS9_SCF_NUL]; n++) {
        dev_tx_raw(dev, 0x00u);
    }
}

static void dev_echo_char(os9_scf_dev_t *dev, const uint8_t opts[OS9_PD_OPT_SIZE],
                          uint8_t ch) {
    if (opts[OS9_SCF_EKO] == 0u) {
        return;
    }
    if (ch == OS9_C_CR) {
        dev_tx_cr(dev, opts);
    } else if (ch >= OS9_C_SPAC) {
        dev_tx_raw(dev, ch);
    } else {
        /* Control chars other than CR echo as '.' (scf.asm:1246). */
        dev_tx_raw(dev, '.');
    }
}

static void dev_echo_bs(os9_scf_dev_t *dev, const uint8_t opts[OS9_PD_OPT_SIZE]) {
    if (opts[OS9_SCF_EKO] == 0u) {
        return;
    }
    uint8_t bse = opts[OS9_SCF_BSE];
    if (bse == 0u) {
        bse = OS9_C_BSP;
    }
    dev_tx_raw(dev, bse);
    if (opts[OS9_SCF_BSO] != 0u) {
        dev_tx_raw(dev, OS9_C_SPAC);
        dev_tx_raw(dev, bse);
    }
}

static void sync_dev_sig_chars(os9_scf_path_t *p, uint8_t pid) {
    os9_scf_dev_t *d = p->dev;
    if (d == NULL || d->is_null) {
        return;
    }
    d->int_char = p->opts[OS9_SCF_INT];
    d->qut_char = p->opts[OS9_SCF_QUT];
    d->psc_char = p->opts[OS9_SCF_PSC];
    if (pid != 0u) {
        d->last_proc_pid = pid;
    }
}

static bool dev_rx_pop(os9_scf_dev_t *dev, uint8_t *out_ch) {
    if (dev->rx_count == 0u) {
        return false;
    }
    *out_ch = dev->rx_buf[dev->rx_tail];
    dev->rx_tail = (uint16_t)((dev->rx_tail + 1u) % OS9_SCF_RX_SIZE);
    dev->rx_count--;
    return true;
}

void os9_scf_dev_init(os9_scf_dev_t *dev, void (*tx_byte)(void *ctx, uint8_t ch),
                      void *tx_ctx, uint16_t cols, uint16_t rows, bool is_null) {
    memset(dev, 0, sizeof(*dev));
    dev->active  = true;
    dev->is_null = is_null;
    dev->tx_byte = tx_byte;
    dev->tx_ctx  = tx_ctx;
    dev->cols    = cols ? cols : 80u;
    dev->rows    = rows ? rows : 24u;

    uint8_t *o = dev->default_opts;
    o[OS9_SCF_DTP]  = OS9_DT_SCF;
    o[OS9_SCF_UPC]  = 0u;           /* mixed case                            */
    o[OS9_SCF_BSO]  = 1u;           /* BS, space, BS                         */
    o[OS9_SCF_DLO]  = 0u;           /* BS over deleted line                  */
    o[OS9_SCF_EKO]  = is_null ? 0u : 1u;
    o[OS9_SCF_ALF]  = 1u;           /* auto linefeed after CR                */
    o[OS9_SCF_NUL]  = 0u;
    o[OS9_SCF_PAU]  = 0u;           /* no end-of-page pause by default       */
    o[OS9_SCF_PAG]  = (uint8_t)(dev->rows > 255u ? 255u : dev->rows);
    o[OS9_SCF_BSP]  = OS9_C_BSP;    /* 0x08                                  */
    o[OS9_SCF_DEL]  = OS9_C_DEL;    /* 0x18 (Ctrl-X)                         */
    o[OS9_SCF_EOR]  = OS9_C_CR;     /* 0x0D                                  */
    o[OS9_SCF_EOF]  = OS9_C_EOF;    /* 0x1B (ESC)                            */
    o[OS9_SCF_RPR]  = OS9_C_RPRT;   /* 0x04 (Ctrl-D)                         */
    o[OS9_SCF_DUP]  = OS9_C_RPET;   /* 0x01 (Ctrl-A)                         */
    o[OS9_SCF_PSC]  = OS9_C_PAUS;   /* 0x17 (Ctrl-W)                         */
    o[OS9_SCF_INT]  = OS9_C_INTR;   /* 0x03 (Ctrl-C)                         */
    o[OS9_SCF_QUT]  = OS9_C_QUIT;   /* 0x05 (Ctrl-E)                         */
    o[OS9_SCF_BSE]  = OS9_C_BSP;    /* 0x08                                  */
    o[OS9_SCF_OVF]  = OS9_C_BELL;   /* 0x07                                  */
    o[OS9_SCF_PAR]  = 0u;
    o[OS9_SCF_BAU]  = 0u;
    o[OS9_SCF_XON]  = OS9_C_XON;
    o[OS9_SCF_XOFF] = OS9_C_XOFF;

    dev->int_char = o[OS9_SCF_INT];
    dev->qut_char = o[OS9_SCF_QUT];
    dev->psc_char = o[OS9_SCF_PSC];
    dev->paused   = false;
}

void os9_scf_set_size(os9_scf_dev_t *dev, uint16_t cols, uint16_t rows) {
    if (dev == NULL) return;
    dev->cols = (cols != 0u) ? cols : 64u;
    dev->rows = (rows != 0u) ? rows : 32u;
    dev->default_opts[OS9_SCF_PAG] = (uint8_t)(dev->rows > 255u ? 255u : dev->rows);
}

void os9_scf_set_kysns(os9_scf_dev_t *dev, uint8_t bits) {
    if (dev == NULL) return;
    dev->kysns_bits = bits;
}

bool os9_scf_push_rx(os9_scf_dev_t *dev, uint8_t ch, uint8_t *out_sig) {
    if (out_sig != NULL) {
        *out_sig = 0u;
    }
    if (dev == NULL || !dev->active || dev->is_null) {
        return false;
    }
    if (dev->int_char != 0u && ch == dev->int_char) {
        dev->paused           = false;
        dev->pause_consume    = false;
        dev->edit_in_progress = false;
        dev->edit_len         = 0u;
        if (out_sig != NULL) {
            *out_sig = OS9_S_INTRPT;
        }
        /* vtio.asm:847 queues the char into ReadBuf before signalling. */
        if (dev->rx_count < OS9_SCF_RX_SIZE) {
            dev->rx_buf[dev->rx_head] = ch;
            dev->rx_head = (uint16_t)((dev->rx_head + 1u) % OS9_SCF_RX_SIZE);
            dev->rx_count++;
        }
        return true;
    }
    if (dev->qut_char != 0u && ch == dev->qut_char) {
        dev->paused           = false;
        dev->pause_consume    = false;
        dev->edit_in_progress = false;
        dev->edit_len         = 0u;
        if (out_sig != NULL) {
            *out_sig = OS9_S_ABORT;
        }
        if (dev->rx_count < OS9_SCF_RX_SIZE) {
            dev->rx_buf[dev->rx_head] = ch;
            dev->rx_head = (uint16_t)((dev->rx_head + 1u) % OS9_SCF_RX_SIZE);
            dev->rx_count++;
        }
        return true;
    }
    if (dev->paused) {
        /* Any key resumes paused output (PD.PAU / V.PAUS). Only consume the
         * resume key when a writer actually blocked on the pause; raw readers
         * see both Ctrl-W and the following key (vtio.asm:847-857, M8). */
        bool consume       = dev->pause_consume;
        dev->paused        = false;
        dev->pause_consume = false;
        if (consume) {
            return true;
        }
    }
    if (dev->psc_char != 0u && ch == dev->psc_char) {
        dev->paused = true;
        /* Queue Ctrl-W into RX just like vtio.asm:847-857 so raw I$Read sees it. */
    }
    if (dev->rx_count >= OS9_SCF_RX_SIZE) {
        return false;
    }
    dev->rx_buf[dev->rx_head] = ch;
    dev->rx_head = (uint16_t)((dev->rx_head + 1u) % OS9_SCF_RX_SIZE);
    dev->rx_count++;
    return true;
}

void os9_scf_push_eof(os9_scf_dev_t *dev) {
    if (dev != NULL && dev->active && !dev->is_null) {
        dev->paused        = false;
        dev->pause_consume = false;
        dev->eof_pending   = true;
    }
}

void os9_scf_push_data(os9_scf_dev_t *dev, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len && dev->rx_count < OS9_SCF_RX_SIZE; i++) {
        dev->rx_buf[dev->rx_head] = data[i];
        dev->rx_head = (uint16_t)((dev->rx_head + 1u) % OS9_SCF_RX_SIZE);
        dev->rx_count++;
    }
}

void os9_scf_push_hangup(os9_scf_dev_t *dev) {
    os9_scf_push_eof(dev);
    dev->hung_up = true;
}

void os9_scf_reset(os9_scf_dev_t *dev) {
    dev->rx_head = dev->rx_tail = dev->rx_count = 0u;
    dev->eof_pending      = false;
    dev->hung_up          = false;
    dev->paused           = false;
    dev->pause_consume    = false;
    dev->edit_in_progress = false;
    dev->edit_len         = 0u;
    dev->last_len         = 0u;
    dev->last_proc_pid    = 0u;
    dev->ssig_pid         = 0u;
    dev->ssig_code        = 0u;
}

uint8_t os9_scf_open(os9_scf_dev_t *dev, uint8_t mode, os9_scf_path_t *out) {
    if (dev == NULL || !dev->active || out == NULL) {
        return OS9_E_NOTRDY;
    }
    if (dev->modes != 0u && (mode & dev->modes) != mode) {
        return OS9_E_BMODE; /* ioman.asm AttachCheckModes */
    }
    if (dev->is_busy != NULL && dev->is_busy(dev->drv_ctx)) {
        return OS9_E_DEVBSY;
    }
    memset(out, 0, sizeof(*out));
    out->dev        = dev;
    out->mode       = mode;
    memcpy(out->opts, dev->default_opts, OS9_PD_OPT_SIZE);
    out->lines_left = out->opts[OS9_SCF_PAG];
    return OS9_E_OK;
}

void os9_scf_close(os9_scf_path_t *p, uint8_t pid) {
    if (p == NULL || p->dev == NULL) {
        return;
    }
    if (p->dev->ssig_pid == pid) {
        p->dev->ssig_pid  = 0u;
        p->dev->ssig_code = 0u;
    }
    os9_scf_release(p->dev, pid);
}

void os9_scf_release(os9_scf_dev_t *dev, uint8_t pid) {
    if (dev != NULL && dev->busy_pid == pid) {
        dev->busy_pid = 0u;
    }
}

os9_scf_step_t os9_scf_read_step(os9_scf_path_t *p, os9_proc_t *proc,
                                 uint16_t buf_addr, uint16_t req,
                                 bool line_mode, uint16_t *io_done,
                                 uint8_t *out_err) {
    *out_err = OS9_E_OK;
    if (p == NULL || p->dev == NULL) {
        *out_err = OS9_E_BPNUM;
        return OS9_SCF_STEP_DONE;
    }
    os9_scf_dev_t *dev = p->dev;
    if (dev->is_null) {
        *out_err = OS9_E_EOF;
        return OS9_SCF_STEP_DONE;
    }
    if (req == 0u) {
        return OS9_SCF_STEP_DONE;
    }
    sync_dev_sig_chars(p, proc->pid);
    p->lines_left = p->opts[OS9_SCF_PAG];
    dev->paused   = false;

    if (!line_mode) {
        /* Raw I$Read (scf.asm:696-765). */
        uint8_t ch = 0u;
        while (*io_done < req) {
            if (!dev_rx_pop(dev, &ch)) {
                if (dev->eof_pending) {
                    if (*io_done == 0u) {
                        *out_err = dev->hung_up ? OS9_E_HANGUP : OS9_E_EOF;
                    }
                    return OS9_SCF_STEP_DONE;
                }
                return OS9_SCF_STEP_BLOCK;
            }
            if (*io_done == 0u && p->opts[OS9_SCF_EOF] != 0u &&
                ch == p->opts[OS9_SCF_EOF]) {
                *out_err = OS9_E_EOF;
                return OS9_SCF_STEP_DONE;
            }
            if (p->opts[OS9_SCF_EKO] != 0u) {
                if (ch == OS9_C_CR) {
                    dev_tx_cr(dev, p->opts);
                } else {
                    dev_tx_raw(dev, ch);
                }
            }
            if (!os9_vm_write8(&proc->vm, (uint16_t)(buf_addr + *io_done), ch)) {
                *out_err = OS9_E_READ;
                return OS9_SCF_STEP_DONE;
            }
            (*io_done)++;
            if (ch != 0u && ch == p->opts[OS9_SCF_EOR]) {
                return OS9_SCF_STEP_DONE;
            }
        }
        return OS9_SCF_STEP_DONE;
    }

    /* Cooked I$ReadLn (scf.asm:852-866, max 256 bytes per ReadLn). */
    uint16_t limit = (req > 256u) ? 256u : req;
    if (!dev->edit_in_progress) {
        dev->edit_in_progress = true;
        dev->edit_len         = 0u;
    }

    uint8_t ch = 0u;
    for (;;) {
        if (!dev_rx_pop(dev, &ch)) {
            if (dev->eof_pending) {
                dev->edit_in_progress = false;
                if (dev->edit_len == 0u) {
                    *out_err = dev->hung_up ? OS9_E_HANGUP : OS9_E_EOF;
                    return OS9_SCF_STEP_DONE;
                }
                /* Flush partial line on EOF. */
                for (uint16_t i = 0; i < dev->edit_len; i++) {
                    if (!os9_vm_write8(&proc->vm, (uint16_t)(buf_addr + i),
                                       dev->edit_buf[i])) {
                        *out_err = OS9_E_READ;
                        return OS9_SCF_STEP_DONE;
                    }
                }
                *io_done      = dev->edit_len;
                dev->edit_len = 0u;
                return OS9_SCF_STEP_DONE;
            }
            return OS9_SCF_STEP_BLOCK;
        }

        if (p->opts[OS9_SCF_UPC] != 0u) {
            ch = to_upper_ascii(ch);
        }

        /* EOF character at start of line. */
        if (dev->edit_len == 0u && p->opts[OS9_SCF_EOF] != 0u &&
            ch == p->opts[OS9_SCF_EOF]) {
            dev->edit_in_progress = false;
            *out_err = OS9_E_EOF;
            return OS9_SCF_STEP_DONE;
        }

        /* Backspace (also accept 0x7F DEL when BSP is 0x08). */
        if ((p->opts[OS9_SCF_BSP] != 0u && ch == p->opts[OS9_SCF_BSP]) ||
            (p->opts[OS9_SCF_BSP] == OS9_C_BSP && ch == 0x7Fu)) {
            if (dev->edit_len > 0u) {
                dev->edit_len--;
                dev_echo_bs(dev, p->opts);
            }
            continue;
        }

        /* Delete line (also PD.INT / PD.QUT ClearCurrentLine, scf.asm:1405-1406). */
        if ((p->opts[OS9_SCF_DEL] != 0u && ch == p->opts[OS9_SCF_DEL]) ||
            (p->opts[OS9_SCF_INT] != 0u && ch == p->opts[OS9_SCF_INT]) ||
            (p->opts[OS9_SCF_QUT] != 0u && ch == p->opts[OS9_SCF_QUT])) {
            if (dev->edit_len > 0u) {
                if (p->opts[OS9_SCF_DLO] != 0u) {
                    if (p->opts[OS9_SCF_EKO] != 0u) {
                        dev_tx_cr(dev, p->opts);
                    }
                } else {
                    while (dev->edit_len > 0u) {
                        dev->edit_len--;
                        dev_echo_bs(dev, p->opts);
                    }
                }
                dev->edit_len = 0u;
            }
            continue;
        }

        /* Reprint line. */
        if (p->opts[OS9_SCF_RPR] != 0u && ch == p->opts[OS9_SCF_RPR]) {
            if (p->opts[OS9_SCF_EKO] != 0u) {
                dev_tx_cr(dev, p->opts);
                for (uint16_t i = 0; i < dev->edit_len; i++) {
                    dev_echo_char(dev, p->opts, dev->edit_buf[i]);
                }
            }
            continue;
        }

        /* Duplicate previous line. */
        if (p->opts[OS9_SCF_DUP] != 0u && ch == p->opts[OS9_SCF_DUP]) {
            while (dev->edit_len < limit && dev->edit_len < dev->last_len) {
                uint8_t c = dev->last_line[dev->edit_len];
                if (c == p->opts[OS9_SCF_EOR]) {
                    break;
                }
                dev->edit_buf[dev->edit_len++] = c;
                dev_echo_char(dev, p->opts, c);
            }
            continue;
        }

        /* End of record (CR). */
        if (ch == p->opts[OS9_SCF_EOR]) {
            if (dev->edit_len < limit) {
                dev->edit_buf[dev->edit_len++] = ch;
            }
            dev_echo_char(dev, p->opts, ch);

            memcpy(dev->last_line, dev->edit_buf, dev->edit_len);
            dev->last_len = dev->edit_len;

            for (uint16_t i = 0; i < dev->edit_len; i++) {
                if (!os9_vm_write8(&proc->vm, (uint16_t)(buf_addr + i),
                                   dev->edit_buf[i])) {
                    dev->edit_in_progress = false;
                    dev->edit_len         = 0u;
                    *out_err = OS9_E_READ;
                    return OS9_SCF_STEP_DONE;
                }
            }
            *io_done              = dev->edit_len;
            dev->edit_len         = 0u;
            dev->edit_in_progress = false;
            return OS9_SCF_STEP_DONE;
        }

        /* Normal character. */
        if (dev->edit_len < limit) {
            dev->edit_buf[dev->edit_len++] = ch;
            dev_echo_char(dev, p->opts, ch);
            if (dev->edit_len >= limit) {
                memcpy(dev->last_line, dev->edit_buf, dev->edit_len);
                dev->last_len = dev->edit_len;
                for (uint16_t i = 0; i < dev->edit_len; i++) {
                    if (!os9_vm_write8(&proc->vm, (uint16_t)(buf_addr + i),
                                       dev->edit_buf[i])) {
                        dev->edit_in_progress = false;
                        dev->edit_len         = 0u;
                        *out_err = OS9_E_READ;
                        return OS9_SCF_STEP_DONE;
                    }
                }
                *io_done              = dev->edit_len;
                dev->edit_len         = 0u;
                dev->edit_in_progress = false;
                return OS9_SCF_STEP_DONE;
            }
        } else {
            if (p->opts[OS9_SCF_OVF] != 0u) {
                dev_tx_raw(dev, p->opts[OS9_SCF_OVF]);
            }
        }
    }
}

static os9_scf_step_t write_chars(os9_scf_path_t *p, os9_proc_t *proc,
                                  uint16_t buf_addr, uint16_t req,
                                  bool line_mode, uint16_t *io_done,
                                  uint8_t *out_err) {
    os9_scf_dev_t *dev = p->dev;
    if (req == 0u || *io_done >= req) {
        return OS9_SCF_STEP_DONE;
    }
    sync_dev_sig_chars(p, proc->pid);

    while (*io_done < req) {
        if (line_mode && dev->paused) {
            dev->pause_consume = true;
            return OS9_SCF_STEP_BLOCK;
        }
        if (dev->tx_ready != NULL && !dev->tx_ready(dev->tx_ctx)) {
            return OS9_SCF_STEP_BLOCK;
        }
        uint8_t ch = 0u;
        if (!os9_vm_read8(&proc->vm, (uint16_t)(buf_addr + *io_done), &ch)) {
            *out_err = OS9_E_WRITE;
            return OS9_SCF_STEP_DONE;
        }
        if (!line_mode) {
            /* Raw I$Write: emit verbatim (scf.asm:1091). */
            uint8_t err = dev_tx_raw_ex(dev, proc, ch);
            (*io_done)++;
            if (err != OS9_E_OK) {
                *out_err = err;
                return OS9_SCF_STEP_DONE;
            }
            continue;
        }

        /* Cooked I$WritLn (scf.asm:1093-1121). */
        uint8_t out_ch = ch;
        if (p->opts[OS9_SCF_UPC] != 0u) {
            out_ch = to_upper_ascii(out_ch);
        }
        uint8_t werr = OS9_E_OK;
        if (out_ch == OS9_C_LF || out_ch == OS9_C_CR) {
            /* End-of-page pause (PD.PAU / PD.PAG, scf.asm): block before
             * emitting the newline that would scroll the top line off-screen. */
            if (p->opts[OS9_SCF_PAU] != 0u && p->opts[OS9_SCF_PAG] > 0u) {
                if (p->lines_left <= 1u) {
                    p->lines_left      = p->opts[OS9_SCF_PAG];
                    dev->paused        = true;
                    dev->pause_consume = true;
                    return OS9_SCF_STEP_BLOCK;
                }
                p->lines_left--;
            }
            if (out_ch == OS9_C_LF) {
                if (p->opts[OS9_SCF_ALF] != 0u) {
                    dev_tx_cr(dev, p->opts);
                } else {
                    werr = dev_tx_raw_ex(dev, proc, OS9_C_CR);
                    if (werr == OS9_E_OK) werr = dev_tx_raw_ex(dev, proc, OS9_C_LF);
                }
            } else {
                dev_tx_cr(dev, p->opts);
            }
        } else {
            werr = dev_tx_raw_ex(dev, proc, out_ch);
        }
        (*io_done)++;
        if (werr != OS9_E_OK) {
            *out_err = werr;
            return OS9_SCF_STEP_DONE;
        }
        if (ch != 0u && ch == p->opts[OS9_SCF_EOR]) {
            break;
        }
    }
    return OS9_SCF_STEP_DONE;
}

os9_scf_step_t os9_scf_write_step(os9_scf_path_t *p, os9_proc_t *proc,
                                  uint16_t buf_addr, uint16_t req,
                                  bool line_mode, uint16_t *io_done,
                                  uint8_t *out_err) {
    *out_err = OS9_E_OK;
    if (p == NULL || p->dev == NULL) {
        *out_err = OS9_E_BPNUM;
        return OS9_SCF_STEP_DONE;
    }
    os9_scf_dev_t *dev = p->dev;
    if (dev->tx_done == NULL) {
        return write_chars(p, proc, buf_addr, req, line_mode, io_done, out_err);
    }

    if (dev->busy_pid != 0u && dev->busy_pid != proc->pid) {
        return OS9_SCF_STEP_BLOCK;
    }
    dev->busy_pid = proc->pid;

    /* All sent already, and only the device is waited for? A line ends short of
     * `req` at its end of record, so its last character says. */
    uint8_t last = 0u;
    bool    sent = line_mode && *io_done > 0u &&
                os9_vm_read8(&proc->vm, (uint16_t)(buf_addr + *io_done - 1u), &last) &&
                last != 0u && last == p->opts[OS9_SCF_EOR];
    if (!sent && write_chars(p, proc, buf_addr, req, line_mode, io_done, out_err) ==
                     OS9_SCF_STEP_BLOCK) {
        return OS9_SCF_STEP_BLOCK;
    }
    if (*out_err == OS9_E_OK && !dev->tx_done(dev->tx_ctx)) {
        return OS9_SCF_STEP_BLOCK;
    }
    dev->busy_pid = 0u;
    return OS9_SCF_STEP_DONE;
}

uint8_t os9_scf_write(os9_scf_path_t *p, os9_proc_t *proc,
                      uint16_t buf_addr, uint16_t req,
                      bool line_mode, uint16_t *out_put) {
    uint16_t done = 0u;
    uint8_t  err  = OS9_E_OK;
    (void)os9_scf_write_step(p, proc, buf_addr, req, line_mode, &done, &err);
    *out_put = done;
    return err;
}

uint8_t os9_scf_getstt(os9_scf_path_t *p, os9_proc_t *proc, uint8_t code) {
    if (p == NULL || p->dev == NULL) {
        return OS9_E_BPNUM;
    }
    os9_scf_dev_t *dev = p->dev;
    if (dev->modes != 0u && code != OS9_SS_OPT) {
        return OS9_E_UNKSVC;
    }

    switch (code) {
    case OS9_SS_OPT: {
        uint16_t dst = proc->vm.cpu.x;
        for (uint16_t i = 0; i < OS9_PD_OPT_SIZE; i++) {
            if (!os9_vm_write8(&proc->vm, (uint16_t)(dst + i), p->opts[i])) {
                return OS9_E_WRITE;
            }
        }
        return OS9_E_OK;
    }

    case OS9_SS_READY:
        if (dev->is_null || dev->rx_count == 0u) {
            return OS9_E_NOTRDY;
        }
        proc->vm.cpu.b = (uint8_t)(dev->rx_count > 255u ? 255u : dev->rx_count);
        return OS9_E_OK;

    case OS9_SS_EOF:
        if (dev->is_null || (dev->rx_count == 0u && dev->eof_pending)) {
            return OS9_E_EOF;
        }
        return OS9_E_OK;

    case OS9_SS_SCSIZ:
        if (dev->on_getstt != NULL) {
            uint8_t r = dev->on_getstt(dev->drv_ctx, proc, code);
            if (r != OS9_E_UNKSVC) return r;
        }
        /* Width in X, height in Y (dir.asm:111, defs/cocovtio.d). */
        proc->vm.cpu.x = dev->cols;
        proc->vm.cpu.y = dev->rows;
        return OS9_E_OK;

    case OS9_SS_COMST:
        proc->vm.cpu.b = 0u; /* DCD/DSR present (sc6551.asm:642-650) */
        proc->vm.cpu.y = (uint16_t)(((uint16_t)p->opts[OS9_SCF_PAR] << 8) |
                                    p->opts[OS9_SCF_BAU]);
        return OS9_E_OK;

    case OS9_SS_KYSNS:
        proc->vm.cpu.a = dev->kysns_bits;
        return OS9_E_OK;

    default:
        if (dev->on_getstt != NULL) {
            return dev->on_getstt(dev->drv_ctx, proc, code);
        }
        return OS9_E_UNKSVC;
    }
}

uint8_t os9_scf_setstt(os9_scf_path_t *p, os9_proc_t *proc, uint8_t code,
                       os9_kernel_t *k) {
    if (p == NULL || p->dev == NULL) {
        return OS9_E_BPNUM;
    }
    os9_scf_dev_t *dev = p->dev;
    if (dev->modes != 0u && code != OS9_SS_OPT) {
        return OS9_E_UNKSVC;
    }

    switch (code) {
    case OS9_SS_OPT: {
        uint16_t src = proc->vm.cpu.x;
        uint8_t  old_pau = p->opts[OS9_SCF_PAU];
        uint8_t  old_pag = p->opts[OS9_SCF_PAG];
        uint8_t  old_par = p->opts[OS9_SCF_PAR];
        uint8_t  old_bau = p->opts[OS9_SCF_BAU];
        for (uint16_t i = 0; i < OS9_SCF_OPTCNT; i++) {
            uint8_t b = 0u;
            if (!os9_vm_read8(&proc->vm, (uint16_t)(src + i), &b)) {
                return OS9_E_READ;
            }
            if (i == OS9_SCF_DTP) {
                continue; /* Preserve device type */
            }
            p->opts[i] = b;
        }
        if (p->opts[OS9_SCF_PAU] != old_pau || p->opts[OS9_SCF_PAG] != old_pag) {
            p->lines_left = p->opts[OS9_SCF_PAG];
        }
        if ((p->opts[OS9_SCF_PAR] != old_par || p->opts[OS9_SCF_BAU] != old_bau) &&
            dev->on_comst != NULL) {
            dev->on_comst(dev->drv_ctx, p->opts[OS9_SCF_PAR], p->opts[OS9_SCF_BAU]);
        }
        sync_dev_sig_chars(p, proc->pid);
        return OS9_E_OK;
    }

    case OS9_SS_SSIG:
        if (dev->is_null) {
            return OS9_E_NOTRDY;
        }
        if (dev->rx_count > 0u) {
            uint8_t sig = (uint8_t)(proc->vm.cpu.x & 0xFFu);
            if (os9_kernel_send_signal(k, proc->pid, sig) != OS9_E_USIGP) {
                return OS9_E_OK;
            } /* another is pending: armed, for os9_io_scf_wake */
        }
        if (dev->ssig_pid != 0u && dev->ssig_pid != proc->pid) {
            return OS9_E_NOTRDY;
        }
        dev->ssig_pid  = proc->pid;
        dev->ssig_code = (uint8_t)(proc->vm.cpu.x & 0xFFu);
        return OS9_E_OK;

    case OS9_SS_RELEA:
        if (dev->ssig_pid == proc->pid) {
            dev->ssig_pid  = 0u;
            dev->ssig_code = 0u;
        }
        if (dev->on_setstt != NULL) {
            (void)dev->on_setstt(dev->drv_ctx, proc, code, k);
        }
        return OS9_E_OK;

    case OS9_SS_COMST:
        p->opts[OS9_SCF_PAR] = (uint8_t)(proc->vm.cpu.y >> 8);
        p->opts[OS9_SCF_BAU] = (uint8_t)(proc->vm.cpu.y & 0xFFu);
        if (dev->on_comst != NULL) {
            dev->on_comst(dev->drv_ctx, p->opts[OS9_SCF_PAR], p->opts[OS9_SCF_BAU]);
        }
        return OS9_E_OK;

    case OS9_SS_KYSNS:
        dev->kysns_mode = (proc->vm.cpu.x != 0u);
        return OS9_E_OK;

    case OS9_SS_FILL: {
        /* Pre-load PD.BUF (last_line duplicate buffer) without queuing into
         * raw RX (scf.asm:575-617; used by Shell+ v2.2a command history). */
        uint16_t src   = proc->vm.cpu.x;
        bool     no_cr = (proc->vm.cpu.y & 0x8000u) != 0u;
        uint16_t count = (uint16_t)(proc->vm.cpu.y & 0xFFu);
        if (count > sizeof(dev->last_line)) {
            count = (uint16_t)sizeof(dev->last_line);
        }
        for (uint16_t i = 0; i < count; i++) {
            uint8_t b = 0u;
            if (!os9_vm_read8(&proc->vm, (uint16_t)(src + i), &b)) {
                return OS9_E_READ;
            }
            dev->last_line[i] = b;
        }
        if (!no_cr && count < sizeof(dev->last_line)) {
            dev->last_line[count++] = OS9_C_CR;
        }
        dev->last_len = count;
        return OS9_E_OK;
    }

    default:
        if (dev->on_setstt != NULL) {
            return dev->on_setstt(dev->drv_ctx, proc, code, k);
        }
        return OS9_E_UNKSVC;
    }
}

uint32_t os9_scf_baud_hz(uint8_t bau_byte) {
    static const uint32_t k_baud[11] = {
        110u, 300u, 600u, 1200u, 2400u, 4800u, 9600u, 19200u, 38400u, 57600u, 115200u
    };
    uint8_t idx = bau_byte & OS9_BAU_MASK;
    return (idx < 11u) ? k_baud[idx] : 115200u;
}

void os9_scf_decode_format(uint8_t par_byte, uint8_t bau_byte,
                           uint8_t *data_bits, uint8_t *stop_bits,
                           uint8_t *parity) {
    if (data_bits) *data_bits = ((bau_byte & OS9_BAU_WORD7) != 0u) ? 7u : 8u;
    if (stop_bits) *stop_bits = ((bau_byte & OS9_BAU_STOP2) != 0u) ? 2u : 1u;
    if (parity) {
        switch (par_byte & OS9_PAR_MASK) {
        case OS9_PAR_ODD:  *parity = 1u; break;
        case OS9_PAR_EVEN: *parity = 2u; break;
        default:           *parity = 0u; break;
        }
    }
}
