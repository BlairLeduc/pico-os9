/* ssp_util.h — a speaker for /ssp's tests, and NitrOS-9's shell on a disk in
 * memory with /ssp beside it. */
#ifndef PICO_OS9_SSP_UTIL_H
#define PICO_OS9_SSP_UTIL_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os9_io.h"
#include "os9_kernel.h"
#include "os9_ssp.h"

/* ---- a speaker ------------------------------------------------------------ */

typedef struct {
    int16_t  pcm[1u << 20];   /* all it was sent: 104 s   */
    uint32_t sent, played;
    unsigned ends;
} speaker_t;

static speaker_t g_spk;

static uint32_t spk_room(void *c) { speaker_t *s = c; return OS9_SPEECH_RING - (s->sent - s->played); }
static void spk_push(void *c, const int16_t *pcm, uint32_t n) {
    speaker_t *s = c;
    for (uint32_t i = 0; i < n && s->sent < sizeof(s->pcm) / sizeof(s->pcm[0]); i++) s->pcm[s->sent++] = pcm[i];
}
static void spk_end(void *c) { ((speaker_t *)c)->ends++; }
static bool spk_pending(void *c) { speaker_t *s = c; return s->sent != s->played; }

/* A sixtieth of a second of it. */
static void spk_tick(speaker_t *s) {
    uint32_t n = s->sent - s->played;
    s->played += n < SSC_SAMPLE_HZ / OS9_TPS ? n : SSC_SAMPLE_HZ / OS9_TPS;
}

/* ---- the system ----------------------------------------------------------- */

#define RIG_BLOCKS 256u

typedef struct {
    uint8_t       ram[RIG_BLOCKS * OS9_BLOCK_SIZE];
    os9_kernel_t  k;
    os9_io_t      io;
    os9_scf_dev_t term, ssp_dev;
    os9_ssp_t     ssp;
    os9_rbf_vol_t vol;
    uint8_t      *disk;
    uint32_t      sectors;
    char          out[65536];
    size_t        out_len;
    unsigned      ticks;
} rig_t;

static rig_t g_rig;

static bool rig_read(void *c, uint32_t lsn, uint8_t b[OS9_SECTOR_SIZE]) {
    rig_t *r = c;
    if (lsn >= r->sectors) return false;
    memcpy(b, r->disk + (size_t)lsn * OS9_SECTOR_SIZE, OS9_SECTOR_SIZE);
    return true;
}
static bool rig_write(void *c, uint32_t lsn, const uint8_t b[OS9_SECTOR_SIZE]) {
    rig_t *r = c;
    if (lsn >= r->sectors) return false;
    memcpy(r->disk + (size_t)lsn * OS9_SECTOR_SIZE, b, OS9_SECTOR_SIZE);
    return true;
}
static void rig_tx(void *c, uint8_t ch) {
    rig_t *r = c;
    if (ch != 0u && r->out_len + 1u < sizeof(r->out)) r->out[r->out_len++] = (char)ch;
}

/* A kernel with /term and /ssp, the cartridge's ROMs given. */
static void __attribute__((unused)) rig_init(rig_t *r, os9_vm_cpu_mode_t cpu, const uint8_t *pic, const uint8_t *al2) {
    free(r->disk);
    memset(r, 0, sizeof(*r));
    memset(&g_spk, 0, sizeof(g_spk));
    os9_kernel_init(&r->k, r->ram, RIG_BLOCKS, cpu);
    os9_mem_mark_not_ram(&r->k.mem, RIG_BLOCKS - 1u);
    os9_time_t now = { .year = 126, .month = 12, .day = 22, .hour = 18 };
    os9_kernel_set_time(&r->k, &now);
    os9_io_init(&r->io);
    os9_io_attach_kernel(&r->io, &r->k);
    os9_scf_dev_init(&r->term, rig_tx, r, 80u, 24u, false);
    (void)os9_io_register_scf(&r->io, "term", &r->term);
    os9_ssp_out_t out = { &g_spk, spk_room, spk_push, spk_end, spk_pending };
    os9_ssp_init(&r->ssp, pic, al2, &out, &r->ssp_dev);
    (void)os9_io_register_scf(&r->io, "ssp", &r->ssp_dev);
}

/* The board's loop once round. */
static bool rig_step(rig_t *r) {
    static unsigned n;
    bool ran = os9_kernel_step(&r->k, 4096u);
    os9_ssp_pump(&r->ssp);
    os9_io_scf_pump_tx(&r->io, &r->k, &r->ssp_dev);
    if (!ran || (++n & 15u) == 0u) {
        os9_kernel_tick(&r->k);
        spk_tick(&g_spk);
        r->ticks++;
    }
    return ran;
}

/* The shell from `img` in roms/, or false without it. */
static bool __attribute__((unused)) rig_shell(rig_t *r, const char *img) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", PICO_OS9_ROMS_DIR, img);
    FILE *f = fopen(path, "rb");
    if (f == NULL) return false;
    static uint8_t buf[2880u * OS9_SECTOR_SIZE];
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    r->sectors = (uint32_t)(n / OS9_SECTOR_SIZE);
    r->disk    = malloc(n);
    if (r->disk == NULL) return false;
    memcpy(r->disk, buf, n);
    os9_block_dev_t bd = { .ctx = r, .total_sectors = r->sectors,
                           .read_sector = rig_read, .write_sector = rig_write };
    uint8_t err = OS9_E_OK;
    int     mod = OS9_MOD_INVALID;
    if (os9_rbf_mount(&r->vol, &r->io.rbf_cache, 0u, 0u, &bd) != OS9_E_OK) return false;
    (void)os9_io_register_rbf(&r->io, "h0", &r->vol, true);
    (void)os9_io_install_dev_descriptors(&r->io, &r->k);
    if (os9_io_load_module_file(&r->io, &r->k, "/h0/cmds/shell", &mod) != OS9_E_OK) return false;
    uint8_t pid = os9_kernel_spawn(&r->k, "Shell", 0u, 0u, "\r", 1u, &err);
    return pid != 0u && os9_io_init_proc(&r->io, &r->k, pid, "/term", "/h0", "/h0/cmds") == OS9_E_OK;
}

/* Until the shell waits for a line; whether it came to that. */
static bool __attribute__((unused)) rig_prompt(rig_t *r) {
    for (unsigned i = 0; i < 400000u; i++) {
        if (!rig_step(r) && os9_io_scf_has_waiter(&r->io, &r->term)) return true;
    }
    return false;
}

static void __attribute__((unused)) rig_type(rig_t *r, const char *line) {
    r->out_len = 0u;
    memset(r->out, 0, sizeof(r->out));
    for (; *line; line++) os9_io_scf_feed(&r->io, &r->k, &r->term, (uint8_t)*line);
}

static bool __attribute__((unused)) rig_cmd(rig_t *r, const char *line) {
    rig_type(r, line);
    return rig_prompt(r);
}

#endif /* PICO_OS9_SSP_UTIL_H */
