/* host_main.c — Host interactive & scripted CLI runner for pico-os9 (M3).
 *
 * Mounts OS-9 RBF disk images (.dsk / .vhd) on /h0 (default /dd) and optional
 * /d0../d3, connects host stdin/stdout to /term, loads /h0/cmds/shell (or a
 * custom module), and runs the native ARM/host OS-9 Level 2 kernel.
 *
 * Usage:
 *   pico-os9-host [--6809|--6309] [--ro] [--h0 <img.dsk>] [--d0 <img.dsk> ...]
 *                 [--shell <path>] [--ram-blocks N] [--ssp <dir>] [--wav <file>]
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "host_pcf.h"
#include "os9_audio.h"
#include "os9_io.h"
#include "os9_kernel.h"
#include "os9_ssp.h"

typedef struct {
    uint8_t *data;
    uint32_t sectors;
} host_ramdisk_t;

static bool ramdisk_read_sector(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    host_ramdisk_t *rd = (host_ramdisk_t *)ctx;
    if (rd->data == NULL || lsn >= rd->sectors) {
        return false;
    }
    memcpy(buf, &rd->data[(size_t)lsn * OS9_SECTOR_SIZE], OS9_SECTOR_SIZE);
    return true;
}

static bool ramdisk_write_sector(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    host_ramdisk_t *rd = (host_ramdisk_t *)ctx;
    if (rd->data == NULL || lsn >= rd->sectors) {
        return false;
    }
    memcpy(&rd->data[(size_t)lsn * OS9_SECTOR_SIZE], buf, OS9_SECTOR_SIZE);
    return true;
}

typedef struct {
    FILE    *fp;
    uint32_t total_sectors;
    bool     read_only;
} host_img_t;

static bool img_read_sector(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    host_img_t *img = (host_img_t *)ctx;
    if (img->fp == NULL || lsn >= img->total_sectors) {
        return false;
    }
    if (fseek(img->fp, (long)((uint64_t)lsn * OS9_SECTOR_SIZE), SEEK_SET) != 0) {
        return false;
    }
    return fread(buf, 1, OS9_SECTOR_SIZE, img->fp) == OS9_SECTOR_SIZE;
}

static bool img_write_sector(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    host_img_t *img = (host_img_t *)ctx;
    if (img->fp == NULL || img->read_only || lsn >= img->total_sectors) {
        return false;
    }
    if (fseek(img->fp, (long)((uint64_t)lsn * OS9_SECTOR_SIZE), SEEK_SET) != 0) {
        return false;
    }
    return fwrite(buf, 1, OS9_SECTOR_SIZE, img->fp) == OS9_SECTOR_SIZE;
}

static void img_flush(void *ctx) {
    host_img_t *img = (host_img_t *)ctx;
    if (img->fp != NULL) {
        fflush(img->fp);
    }
}

static bool open_disk_image(const char *path, bool read_only, host_img_t *out) {
    memset(out, 0, sizeof(*out));
    out->read_only = read_only;
    out->fp = fopen(path, read_only ? "rb" : "r+b");
    if (out->fp == NULL && !read_only) {
        out->fp        = fopen(path, "rb");
        out->read_only = true;
    }
    if (out->fp == NULL) {
        return false;
    }
    if (fseek(out->fp, 0, SEEK_END) != 0) {
        fclose(out->fp);
        out->fp = NULL;
        return false;
    }
    long sz = ftell(out->fp);
    if (sz < (long)(4u * OS9_SECTOR_SIZE)) {
        fclose(out->fp);
        out->fp = NULL;
        return false;
    }
    out->total_sectors = (uint32_t)(sz / (long)OS9_SECTOR_SIZE);
    return true;
}

static void host_tx_byte(void *ctx, uint8_t ch) {
    (void)ctx;
    if (ch == 0u) {
        return; /* Ignore NUL padding emitted by Shell+ / VTIO */
    }
    (void)putchar((int)ch);
    if (ch == '\n' || ch == '\r') {
        fflush(stdout);
    }
}

static struct termios g_orig_tios;
static bool           g_raw_tty = false;

static void restore_tty(void) {
    if (g_raw_tty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_orig_tios);
        g_raw_tty = false;
    }
}

static void enable_raw_tty(void) {
    if (!isatty(STDIN_FILENO)) {
        return;
    }
    if (tcgetattr(STDIN_FILENO, &g_orig_tios) != 0) {
        return;
    }
    struct termios raw = g_orig_tios;
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO | ISIG);
    raw.c_iflag &= (tcflag_t)~(ICRNL | IXON);
    raw.c_cc[VMIN]  = 0;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0) {
        g_raw_tty = true;
        atexit(restore_tty);
    }
}

static void init_wall_time(os9_kernel_t *k) {
    time_t     now = time(NULL);
    struct tm *tm  = localtime(&now);
    if (tm != NULL) {
        os9_time_t t;
        memset(&t, 0, sizeof(t));
        t.year  = (uint8_t)(tm->tm_year & 0xFF);
        t.month = (uint8_t)(tm->tm_mon + 1);
        t.day   = (uint8_t)tm->tm_mday;
        t.hour  = (uint8_t)tm->tm_hour;
        t.min   = (uint8_t)tm->tm_min;
        t.sec   = (uint8_t)tm->tm_sec;
        os9_kernel_set_time(k, &t);
    }
}

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s --h0 <disk.dsk> [--d0..--d3 <disk.dsk>] [--r0] [--sd <dir>]\n"
            "          [--dd <h0|d0..d3|r0|sd>] [--no-startup] [--6809|--6309] [--ro]\n"
            "          [--shell </dd/cmds/shell>] [--ram-blocks N]\n"
            "          [--ssp <dir with the Speech/Sound Cartridge's ROMs>] [--wav <what is heard>]\n",
            prog);
}

static uint8_t host_spawn_shell(os9_io_t *io, os9_kernel_t *k,
                                const char *shell_path, const char *mod_name,
                                const char *param) {
    uint8_t  err  = OS9_E_OK;
    uint16_t plen = (uint16_t)strlen(param);
    uint8_t  pid  = os9_kernel_spawn(k, mod_name, 0u, 0u, param, plen, &err);
    if (pid == 0u && err == OS9_E_MNF) {
        if (os9_io_load_module_file(io, k, shell_path, NULL) == OS9_E_OK) {
            pid = os9_kernel_spawn(k, mod_name, 0u, 0u, param, plen, &err);
        }
    }
    if (pid == 0u) {
        fprintf(stderr, "pico-os9-host: failed to spawn %s: OS-9 error #%u\n",
                mod_name, (unsigned)err);
        return 0u;
    }
    /* Set up paths 0..2 on /term, CWD=/dd, CXD=/dd/cmds (fallback to /dd). */
    err = os9_io_init_proc(io, k, pid, "/term", "/dd", "/dd/cmds");
    if (err != OS9_E_OK) {
        err = os9_io_init_proc(io, k, pid, "/term", "/dd", "/dd");
    }
    if (err != OS9_E_OK) {
        fprintf(stderr, "pico-os9-host: os9_io_init_proc failed: error #%u\n",
                (unsigned)err);
        return 0u;
    }
    return pid;
}

/* ---- /ssp and what is heard (--ssp, --wav) ------------------------------- */

#define HOST_RATE 36621u /* the PicoCalc's */

static os9_audio_synth_t g_synth;
static os9_ssp_t         g_ssp;
static os9_scf_dev_t     g_ssp_dev;
static bool              g_ssp_on;
static FILE             *g_wav;
static uint32_t          g_wav_frames;

static uint32_t sp_room(void *ctx) { (void)ctx; return os9_audio_speech_room(&g_synth); }
static void sp_push(void *ctx, const int16_t *pcm, uint32_t n) {
    (void)ctx;
    os9_audio_speech_push(&g_synth, pcm, n);
}
static void sp_end(void *ctx) { (void)ctx; os9_audio_speech_end(&g_synth); }
static bool sp_pending(void *ctx) { (void)ctx; return os9_audio_speech_pending(&g_synth); }

static void on_bell(void *ctx) { (void)ctx; (void)os9_audio_push_bell(&g_synth); }
static void on_tone(void *ctx, uint8_t vol, uint8_t dur, uint16_t pitch) {
    (void)ctx;
    (void)os9_audio_push_tone(&g_synth, vol, dur, pitch);
}

static bool read_rom(const char *dir, const char *name, uint8_t *buf, size_t len) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (f == NULL) return false;
    bool ok = fread(buf, 1, len, f) == len && fgetc(f) == EOF;
    fclose(f);
    return ok;
}

static bool host_ssp_init(const char *dir) {
    static uint8_t pic[TMS7000_ROM_SIZE], al2[SP0256_ROM_SIZE];
    if (!read_rom(dir, OS9_SSP_PIC_NAME, pic, sizeof(pic)) || !os9_ssp_is_pic(pic, sizeof(pic)) ||
        !read_rom(dir, OS9_SSP_AL2_NAME, al2, sizeof(al2)) || !os9_ssp_is_al2(al2, sizeof(al2))) {
        return false;
    }
    os9_ssp_out_t out = { NULL, sp_room, sp_push, sp_end, sp_pending };
    os9_audio_speech_rate(&g_synth, SSC_SAMPLE_HZ);
    os9_ssp_init(&g_ssp, pic, al2, &out, &g_ssp_dev);
    g_ssp_on = true;
    return true;
}

static void wav_header(void) {
    uint8_t  h[44] = "RIFF....WAVEfmt \x10\0\0\0\1\0\1\0........\2\0\x10\0data";
    uint32_t v[4]  = { 36u + g_wav_frames * 2u, HOST_RATE, HOST_RATE * 2u, g_wav_frames * 2u };
    static const uint8_t at[4] = { 4u, 24u, 28u, 40u };
    for (unsigned i = 0; i < 4u; i++) {
        for (unsigned b = 0; b < 4u; b++) h[at[i] + b] = (uint8_t)(v[i] >> (8u * b));
    }
    (void)fseek(g_wav, 0, SEEK_SET);
    (void)fwrite(h, 1, sizeof(h), g_wav);
}

/* A sixtieth of a second: the system's clock, and as much sound. */
static void host_tick(os9_kernel_t *k, os9_io_t *io) {
    static int16_t pcm[HOST_RATE / OS9_TPS];
    os9_kernel_tick(k);
    if (g_ssp_on) {
        for (unsigned i = 0; i < 8u; i++) os9_ssp_pump(&g_ssp); /* 40 ms at most */
    }
    os9_audio_render_i16(&g_synth, pcm, sizeof(pcm) / sizeof(pcm[0]));
    if (g_ssp_on) os9_io_scf_pump_tx(io, k, &g_ssp_dev);
    if (g_wav != NULL) {
        for (size_t i = 0; i < sizeof(pcm) / sizeof(pcm[0]); i++) {
            (void)fputc(pcm[i] & 0xFF, g_wav);
            (void)fputc((pcm[i] >> 8) & 0xFF, g_wav);
        }
        g_wav_frames += (uint32_t)(sizeof(pcm) / sizeof(pcm[0]));
    }
}

int main(int argc, char **argv) {
    const char *h0_path    = NULL;
    const char *d_paths[4] = { NULL, NULL, NULL, NULL };
    const char *sd_dir     = NULL;
    const char *dd_target  = "h0";
    const char *shell_path = "/dd/cmds/shell";
    const char *ssp_dir    = NULL;
    const char *wav_path   = NULL;
    bool        enable_r0  = false;
    bool        read_only  = false;
    bool        run_startup = true;
    uint16_t    ram_blocks = 256u; /* 2 MB default on host (up to 1024 = 8 MB) */
    os9_vm_cpu_mode_t cpu_mode = OS9_VM_CPU_6309_NAT;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--6809") == 0) {
            cpu_mode = OS9_VM_CPU_6809;
        } else if (strcmp(argv[i], "--6309") == 0) {
            cpu_mode = OS9_VM_CPU_6309_NAT;
        } else if (strcmp(argv[i], "--ro") == 0) {
            read_only = true;
        } else if (strcmp(argv[i], "--no-startup") == 0) {
            run_startup = false;
        } else if (strcmp(argv[i], "--r0") == 0) {
            enable_r0 = true;
        } else if (strcmp(argv[i], "--dd") == 0 && i + 1 < argc) {
            dd_target = argv[++i];
        } else if (strcmp(argv[i], "--sd") == 0 && i + 1 < argc) {
            sd_dir = argv[++i];
        } else if (strcmp(argv[i], "--h0") == 0 && i + 1 < argc) {
            h0_path = argv[++i];
        } else if (strcmp(argv[i], "--d0") == 0 && i + 1 < argc) {
            d_paths[0] = argv[++i];
        } else if (strcmp(argv[i], "--d1") == 0 && i + 1 < argc) {
            d_paths[1] = argv[++i];
        } else if (strcmp(argv[i], "--d2") == 0 && i + 1 < argc) {
            d_paths[2] = argv[++i];
        } else if (strcmp(argv[i], "--d3") == 0 && i + 1 < argc) {
            d_paths[3] = argv[++i];
        } else if (strcmp(argv[i], "--shell") == 0 && i + 1 < argc) {
            shell_path = argv[++i];
        } else if (strcmp(argv[i], "--ssp") == 0 && i + 1 < argc) {
            ssp_dir = argv[++i];
        } else if (strcmp(argv[i], "--wav") == 0 && i + 1 < argc) {
            wav_path = argv[++i];
        } else if (strcmp(argv[i], "--ram-blocks") == 0 && i + 1 < argc) {
            unsigned long n = strtoul(argv[++i], NULL, 10);
            if (n < 16ul || n > OS9_MAX_BLOCKS) {
                fprintf(stderr, "pico-os9-host: --ram-blocks must be 16..%u\n",
                        (unsigned)OS9_MAX_BLOCKS);
                return 2;
            }
            ram_blocks = (uint16_t)n;
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    if (h0_path == NULL) {
        usage(argv[0]);
        return 2;
    }

    uint8_t *ram = calloc((size_t)ram_blocks, OS9_BLOCK_SIZE);
    os9_kernel_t  *k  = calloc(1, sizeof(*k));
    os9_io_t      *io = calloc(1, sizeof(*io));
    os9_win_mgr_t *wm = calloc(1, sizeof(*wm));
    if (ram == NULL || k == NULL || io == NULL || wm == NULL) {
        fprintf(stderr, "pico-os9-host: out of host memory\n");
        return 1;
    }

    os9_kernel_init(k, ram, ram_blocks, cpu_mode);
    /* Reserve top block as NotRAM (like CoCo 3 $FF I/O block) so NitrOS-9 3.3.0
     * mfree terminates the final free run cleanly. */
    os9_mem_mark_not_ram(&k->mem, (uint16_t)(ram_blocks - 1u));
    init_wall_time(k);
    os9_io_init(io);
    os9_io_attach_kernel(io, k);

    os9_win_mgr_init(wm, &k->mem, k, OS9_STY_TXT_80);
    wm->wins[0].raw_tx = host_tx_byte;
    (void)os9_io_register_win_mgr(io, wm);
    os9_scf_dev_t *term_dev = &wm->wins[0].scf;

    os9_audio_init(&g_synth, HOST_RATE);
    os9_win_mgr_set_bell(wm, on_bell, NULL);
    os9_win_mgr_set_tone(wm, on_tone, NULL);
    os9_kernel_set_bell_cb(k, on_bell, NULL);
    if (ssp_dir != NULL) {
        if (!host_ssp_init(ssp_dir)) {
            fprintf(stderr, "pico-os9-host: %s and %s, as released, are not both in %s\n",
                    OS9_SSP_PIC_NAME, OS9_SSP_AL2_NAME, ssp_dir);
            return 1;
        }
        (void)os9_io_register_scf(io, "ssp", &g_ssp_dev);
    }
    if (wav_path != NULL) {
        g_wav = fopen(wav_path, "wb");
        if (g_wav == NULL) {
            fprintf(stderr, "pico-os9-host: cannot write %s: %s\n", wav_path, strerror(errno));
            return 1;
        }
        wav_header();
    }

    host_img_t    imgs[5];
    os9_rbf_vol_t vols[5];
    memset(imgs, 0, sizeof(imgs));
    memset(vols, 0, sizeof(vols));

    if (!open_disk_image(h0_path, read_only, &imgs[0])) {
        fprintf(stderr, "pico-os9-host: failed to open %s: %s\n",
                h0_path, strerror(errno));
        return 1;
    }
    os9_block_dev_t bdev0 = {
        .ctx           = &imgs[0],
        .total_sectors = imgs[0].total_sectors,
        .read_only     = imgs[0].read_only,
        .read_sector   = img_read_sector,
        .write_sector  = img_write_sector,
        .flush         = img_flush,
    };
    uint8_t err = os9_rbf_mount(&vols[0], &io->rbf_cache, 0u, 0u, &bdev0);
    if (err != OS9_E_OK) {
        fprintf(stderr, "pico-os9-host: failed to mount /h0 (%s): OS-9 error #%u\n",
                h0_path, (unsigned)err);
        return 1;
    }
    os9_io_register_rbf(io, "h0", &vols[0], true);

    static const char *const d_names[4] = { "d0", "d1", "d2", "d3" };
    for (int i = 0; i < 4; i++) {
        if (d_paths[i] == NULL) {
            continue;
        }
        if (!open_disk_image(d_paths[i], read_only, &imgs[i + 1])) {
            fprintf(stderr, "pico-os9-host: failed to open %s: %s\n",
                    d_paths[i], strerror(errno));
            return 1;
        }
        os9_block_dev_t bd = {
            .ctx           = &imgs[i + 1],
            .total_sectors = imgs[i + 1].total_sectors,
            .read_only     = imgs[i + 1].read_only,
            .read_sector   = img_read_sector,
            .write_sector  = img_write_sector,
            .flush         = img_flush,
        };
        (void)os9_rbf_mount(&vols[i + 1], &io->rbf_cache,
                            (uint8_t)(i + 1), (uint8_t)i, &bd);
        os9_io_register_rbf(io, d_names[i], &vols[i + 1], false);
    }

    /* Optional 8 MB /r0 RAM disk (matches PicoCalc carrier PSRAM). */
    host_ramdisk_t r0_img = { 0 };
    os9_rbf_vol_t  r0_vol;
    memset(&r0_vol, 0, sizeof(r0_vol));
    if (enable_r0) {
        r0_img.sectors = OS9_CARRIER_PSRAM_SECTORS;
        r0_img.data    = calloc(r0_img.sectors, OS9_SECTOR_SIZE);
        if (r0_img.data == NULL) {
            fprintf(stderr, "pico-os9-host: out of memory for /r0\n");
            return 1;
        }
        os9_block_dev_t r0_bdev = {
            .ctx           = &r0_img,
            .total_sectors = r0_img.sectors,
            .read_only     = false,
            .read_sector   = ramdisk_read_sector,
            .write_sector  = ramdisk_write_sector,
            .flush         = NULL,
        };
        err = os9_rbf_format(&r0_vol, &io->rbf_cache, 5u, 0u, &r0_bdev,
                             1u, "RAMDISK", &k->time);
        if (err != OS9_E_OK) {
            fprintf(stderr, "pico-os9-host: failed to format /r0: err #%u\n", (unsigned)err);
            return 1;
        }
        os9_io_register_rbf(io, "r0", &r0_vol, false);
    }

    /* Optional /sd native host directory via DT.PCF. */
    host_pcf_ctx_t *sd_ctx = NULL;
    os9_pcf_vol_t  *sd_vol = NULL;
    if (sd_dir != NULL) {
        sd_ctx = calloc(1, sizeof(*sd_ctx));
        sd_vol = calloc(1, sizeof(*sd_vol));
        os9_hostfs_ops_t ops;
        if (sd_ctx == NULL || sd_vol == NULL ||
            !host_pcf_init(sd_ctx, sd_dir, read_only, &ops) ||
            os9_pcf_mount(sd_vol, &ops) != OS9_E_OK) {
            fprintf(stderr, "pico-os9-host: failed to mount /sd (%s)\n", sd_dir);
            return 1;
        }
        os9_io_register_pcf(io, "sd", sd_vol);
    }

    if (!os9_io_set_default_dd_by_name(io, dd_target)) {
        fprintf(stderr, "pico-os9-host: failed to bind /dd to /%s\n", dd_target);
        return 1;
    }
    (void)os9_io_install_dev_descriptors(io, k);

    int shell_mod = OS9_MOD_INVALID;
    err = os9_io_load_module_file(io, k, shell_path, &shell_mod);
    if (err != OS9_E_OK) {
        fprintf(stderr, "pico-os9-host: failed to load %s: OS-9 error #%u\n",
                shell_path, (unsigned)err);
        return 1;
    }

    const os9_mod_entry_t *me = &k->moddir.entries[shell_mod];
    char mod_name[OS9_MOD_NAME_MAX + 1u];
    memcpy(mod_name, me->name, me->name_len);
    mod_name[me->name_len] = '\0';

    uint8_t startup_pid = 0u;
    if (run_startup && os9_io_file_exists(io, "/dd/startup")) {
        startup_pid = host_spawn_shell(io, k, shell_path, mod_name, "startup\r");
        if (startup_pid == 0u) {
            return 1;
        }
    } else {
        if (host_spawn_shell(io, k, shell_path, mod_name, "\r") == 0u) {
            return 1;
        }
    }

    enable_raw_tty();

    bool     stdin_eof      = false;
    uint32_t step_count     = 0u;
    uint32_t last_fault_seq = 0u;

    while (os9_kernel_active_procs(k) > 0u) {
        /* Poll stdin without blocking when processes are runnable, or wait
         * briefly when all processes are blocked on I/O or sleeping. */
        bool ran = os9_kernel_step(k, 4096u);
        if (k->last_fault_seq != last_fault_seq) {
            last_fault_seq = k->last_fault_seq;
            fprintf(stderr,
                    "[pico-os9-host] FAULT #%lu pid=%u mod=%s+$%04X reason=%u PC=$%04X addr=$%04X S=$%04X U=$%04X\n",
                    (unsigned long)last_fault_seq,
                    (unsigned)k->last_fault_pid,
                    k->last_fault_mod[0] ? k->last_fault_mod : "?",
                    (unsigned)((uint16_t)(k->last_fault_pc - k->last_fault_mod_base)),
                    (unsigned)k->last_fault_reason,
                    (unsigned)k->last_fault_pc,
                    (unsigned)k->last_fault_addr,
                    (unsigned)k->last_fault_s,
                    (unsigned)k->last_fault_u);
        }
        if (ran) {
            step_count++;
            if ((step_count & 15u) == 0u) {
                host_tick(k, io);
            }
        }
        if (startup_pid != 0u && os9_kernel_find_proc(k, startup_pid) == NULL) {
            startup_pid = 0u;
            if (host_spawn_shell(io, k, shell_path, mod_name, "\r") == 0u) {
                break;
            }
        }

        if (!stdin_eof) {
            size_t rx_cap  = sizeof(term_dev->rx_buf);
            size_t rx_free = (term_dev->rx_count + 1u < rx_cap)
                                 ? (rx_cap - 1u - term_dev->rx_count)
                                 : 0u;
            if (rx_free == 0u) {
                if (!ran) {
                    host_tick(k, io);
                }
            } else {
                struct pollfd pfd;
                pfd.fd      = STDIN_FILENO;
                pfd.events  = POLLIN;
                pfd.revents = 0;
                int timeout_ms = ran ? 0 : 16;
                int pr = poll(&pfd, 1, timeout_ms);
                if (pr > 0 && (pfd.revents & (POLLIN | POLLHUP))) {
                    uint8_t buf[64];
                    size_t  want = (rx_free < sizeof(buf)) ? rx_free : sizeof(buf);
                    ssize_t n    = read(STDIN_FILENO, buf, want);
                    if (n > 0) {
                        for (ssize_t j = 0; j < n; j++) {
                            uint8_t ch = buf[j];
                            if (ch == '\n') {
                                ch = '\r';
                            }
                            os9_io_scf_feed(io, k, term_dev, ch);
                        }
                    } else if (n == 0) {
                        stdin_eof = true;
                        os9_io_scf_feed_eof(io, k, term_dev);
                    }
                } else if (!ran) {
                    host_tick(k, io);
                }
            }
        } else if (!ran) {
            host_tick(k, io);
        }
        fflush(stdout);
    }

    restore_tty();
    if (g_wav != NULL) {
        wav_header();
        (void)fclose(g_wav);
    }
    if (sd_vol != NULL) {
        os9_pcf_unmount(sd_vol);
        free(sd_vol);
    }
    if (sd_ctx != NULL) {
        host_pcf_shutdown(sd_ctx);
        free(sd_ctx);
    }
    if (enable_r0) {
        os9_rbf_unmount(&r0_vol);
        free(r0_img.data);
    }
    for (int i = 0; i < 5; i++) {
        os9_rbf_unmount(&vols[i]);
        if (imgs[i].fp != NULL) {
            fclose(imgs[i].fp);
        }
    }
    int rc = (int)k->last_root_exit_status;
    free(wm);
    free(io);
    free(k);
    free(ram);
    return rc;
}
