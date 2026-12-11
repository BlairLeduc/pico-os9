/* carrier_psram.c — PIO SPI + DMA driver for PicoCalc carrier 8 MB APS6404L.
 *
 * Uses pio1 (leaving pio0 free) and explicit DMA channels (claimed once at
 * init) with 16-byte bursts so CE# stays well below APS6404L's 8 us tCEM
 * limit and never crosses a 1 KB internal page boundary.
 */

#include "carrier_psram.h"

#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "hardware/timer.h"
#include "pico/stdlib.h"

#include "carrier_psram.pio.h"
#include "config.h"

/* APS6404L SPI commands. */
#define CMD_WRITE     0x02u
#define CMD_READ      0x03u
#define CMD_FAST_READ 0x0Bu
#define CMD_RESET_EN  0x66u
#define CMD_RESET     0x99u
#define CMD_READ_ID   0x9Fu

/* Max burst bytes per CS assertion: 16 bytes keeps CE# <= 6.7 us at 25 MHz
 * and divides 256-byte OS-9 sectors (and 1024-byte PSRAM pages) evenly. */
#define BURST_BYTES   16u

/* Safe clock for Reset and Read ID (0x9F max spec is 33 MHz). */
#define ID_SCK_HZ     20000000u

/* Explicit DMA channels (LCD owns ch 0; audio will own ch 1-2; PSRAM takes 3-4). */
#define PSRAM_DMA_TX  3u
#define PSRAM_DMA_RX  4u

static struct {
    bool               initialized;
    PIO                pio;
    uint               sm;
    uint               offset;
    bool               fudge;
    uint32_t           sck_hz;
    uint32_t           total_sectors;
    dma_channel_config tx_cfg;
    dma_channel_config rx_cfg;
} s_psram;

/* Static save buffer for non-destructive soft-reboot verification (never on stack). */
#define PSRAM_BOUNDARY_MAX 20u
static uint8_t  s_saved_secs[PSRAM_BOUNDARY_MAX][OS9_SECTOR_SIZE];
static uint32_t s_saved_lsns[PSRAM_BOUNDARY_MAX];

static void xfer_dma(const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t rx_len) {
    uint32_t stall_mask = 1u << (PIO_FDEBUG_TXSTALL_LSB + s_psram.sm);
    s_psram.pio->fdebug = stall_mask;

    if (rx_len > 0u) {
        dma_channel_configure(PSRAM_DMA_RX, &s_psram.rx_cfg,
                              rx, &s_psram.pio->rxf[s_psram.sm],
                              (uint32_t)rx_len, true);
    }
    dma_channel_configure(PSRAM_DMA_TX, &s_psram.tx_cfg,
                          &s_psram.pio->txf[s_psram.sm], tx,
                          (uint32_t)tx_len, true);

    dma_channel_wait_for_finish_blocking(PSRAM_DMA_TX);
    if (rx_len > 0u) {
        dma_channel_wait_for_finish_blocking(PSRAM_DMA_RX);
    }
    while ((s_psram.pio->fdebug & stall_mask) == 0u) {
        tight_loop_contents();
    }
}

static void unload_pio_program(void) {
    pio_sm_set_enabled(s_psram.pio, s_psram.sm, false);
    pio_remove_program(s_psram.pio,
                       s_psram.fudge ? &carrier_psram_fudge_program : &carrier_psram_std_program,
                       s_psram.offset);
}

static bool load_pio_program(uint32_t target_sck_hz, bool use_fudge) {
    uint32_t sys_hz = clock_get_hz(clk_sys);
    /* Each SPI bit takes 2 PIO cycles: SCK = sys_hz / (2 * clkdiv). */
    float clkdiv = (float)sys_hz / (2.0f * (float)target_sck_hz);
    if (clkdiv < 1.0f) clkdiv = 1.0f;
    if (clkdiv > 65535.0f) clkdiv = 65535.0f;

    const pio_program_t *prog = use_fudge ? &carrier_psram_fudge_program
                                          : &carrier_psram_std_program;
    if (!pio_can_add_program(s_psram.pio, prog)) return false;

    s_psram.offset = pio_add_program(s_psram.pio, prog);
    s_psram.fudge  = use_fudge;
    s_psram.sck_hz = (uint32_t)((float)sys_hz / (2.0f * clkdiv));

    /* At 300 MHz (3.33 ns sys_clk), keep PIO's 2-stage input synchronizer enabled
     * for high-speed fudge mode (+6.67 ns pipeline alignment); at 150 MHz bypass it. */
    bool sync_bypass = !(use_fudge && sys_hz >= 250000000u);
    carrier_psram_pio_init(s_psram.pio, s_psram.sm, s_psram.offset,
                           use_fudge, clkdiv, sync_bypass,
                           CARRIER_PSRAM_PIN_CS,
                           CARRIER_PSRAM_PIN_MOSI,
                           CARRIER_PSRAM_PIN_MISO);
    return true;
}

static void psram_reset(void) {
    static const uint8_t reset_en[3] = { 8u, 0u, CMD_RESET_EN };
    static const uint8_t reset_go[3] = { 8u, 0u, CMD_RESET };
    xfer_dma(reset_en, sizeof(reset_en), NULL, 0u);
    busy_wait_us_32(50);
    xfer_dma(reset_go, sizeof(reset_go), NULL, 0u);
    busy_wait_us_32(150);
}

static void psram_read_id(uint8_t id[8]) {
    static const uint8_t cmd[6] = { 32u, 64u, CMD_READ_ID, 0u, 0u, 0u };
    xfer_dma(cmd, sizeof(cmd), id, 8u);
}

static uint32_t decode_capacity(const uint8_t id[8]) {
    /* AP Memory APS6404L: id[0] = 0x0D (MF ID), id[1] = 0x5D (KGD).
     * EID[47:45] density in id[2] bits [7:5]: 000b = 16 Mbit (2 MB),
     * 001b = 32 Mbit (4 MB), 010b = 64 Mbit (8 MB, observed id[2]=0x53). */
    if (id[0] != 0x0Du || id[1] != 0x5Du) return 0u;
    uint8_t dens = (uint8_t)(id[2] >> 5);
    switch (dens) {
        case 0x00u: return 2u * 1024u * 1024u;
        case 0x01u: return 4u * 1024u * 1024u;
        case 0x02u: return 8u * 1024u * 1024u;
        default:    return OS9_CARRIER_PSRAM_BYTES;
    }
}

void carrier_psram_write(uint32_t addr, const uint8_t *src, size_t len) {
    uint8_t frame[6u + BURST_BYTES];
    while (len > 0u) {
        size_t chunk = (len > BURST_BYTES) ? BURST_BYTES : len;
        /* Never cross a 1024-byte APS6404L page boundary in one burst. */
        size_t to_page_end = 1024u - (addr & 1023u);
        if (chunk > to_page_end) chunk = to_page_end;

        frame[0] = (uint8_t)((4u + chunk) * 8u);
        frame[1] = 0u;
        frame[2] = CMD_WRITE;
        frame[3] = (uint8_t)(addr >> 16);
        frame[4] = (uint8_t)(addr >> 8);
        frame[5] = (uint8_t)addr;
        memcpy(frame + 6u, src, chunk);

        xfer_dma(frame, 6u + chunk, NULL, 0u);

        addr += (uint32_t)chunk;
        src  += chunk;
        len  -= chunk;
    }
}

void carrier_psram_read(uint32_t addr, uint8_t *dst, size_t len) {
    uint8_t cmd[7];
    while (len > 0u) {
        size_t chunk = (len > BURST_BYTES) ? BURST_BYTES : len;
        size_t to_page_end = 1024u - (addr & 1023u);
        if (chunk > to_page_end) chunk = to_page_end;

        if (s_psram.fudge) {
            cmd[0] = 40u;  /* 8 cmd + 24 addr + 8 dummy wait cycles */
            cmd[1] = (uint8_t)(chunk * 8u);
            cmd[2] = CMD_FAST_READ;
            cmd[3] = (uint8_t)(addr >> 16);
            cmd[4] = (uint8_t)(addr >> 8);
            cmd[5] = (uint8_t)addr;
            cmd[6] = 0u;
            xfer_dma(cmd, 7u, dst, chunk);
        } else {
            cmd[0] = 32u;  /* 8 cmd + 24 addr (standard Read 0x03, <= 33 MHz) */
            cmd[1] = (uint8_t)(chunk * 8u);
            cmd[2] = CMD_READ;
            cmd[3] = (uint8_t)(addr >> 16);
            cmd[4] = (uint8_t)(addr >> 8);
            cmd[5] = (uint8_t)addr;
            xfer_dma(cmd, 6u, dst, chunk);
        }

        addr += (uint32_t)chunk;
        dst  += chunk;
        len  -= chunk;
    }
}

void carrier_psram_read_sector(uint32_t lsn, uint8_t buf[256]) {
    carrier_psram_read(lsn * OS9_SECTOR_SIZE, buf, OS9_SECTOR_SIZE);
}

void carrier_psram_write_sector(uint32_t lsn, const uint8_t buf[256]) {
    carrier_psram_write(lsn * OS9_SECTOR_SIZE, buf, OS9_SECTOR_SIZE);
}

static uint32_t xs32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

static void fill_sector_pattern(uint8_t buf[256], uint32_t lsn, uint8_t inv) {
    uint32_t seed = (lsn * 0x9E3779B1u) ^ 0xA55A1234u;
    for (unsigned i = 0; i < 256u; i++) {
        buf[i] = (uint8_t)((xs32(&seed) ^ (i * 17u) ^ inv) & 0xFFu);
    }
}

bool carrier_psram_verify(carrier_psram_info_t *info) {
    if (!s_psram.initialized) return false;
    uint32_t total_bytes = info->bytes ? info->bytes : OS9_CARRIER_PSRAM_BYTES;
    uint32_t total_sectors = total_bytes / OS9_SECTOR_SIZE;

    uint8_t wbuf[256], rbuf[256];
    uint32_t bad = 0u;
    uint64_t t0 = time_us_64();

    /* 1. Address-line & boundary test: sector 0, every power-of-two sector,
     * and the final sector — two inverted passes to catch stuck bits & aliasing. */
    static const uint8_t k_inv[2] = { 0x00u, 0xFFu };
    for (unsigned pass = 0; pass < 2u; pass++) {
        uint8_t inv = k_inv[pass];
        fill_sector_pattern(wbuf, 0u, inv);
        carrier_psram_write_sector(0u, wbuf);
        for (uint32_t s = 1u; s < total_sectors; s <<= 1) {
            fill_sector_pattern(wbuf, s, inv);
            carrier_psram_write_sector(s, wbuf);
        }
        fill_sector_pattern(wbuf, total_sectors - 1u, inv);
        carrier_psram_write_sector(total_sectors - 1u, wbuf);

        /* Verify all written sectors after writing them all (detects aliasing). */
        fill_sector_pattern(wbuf, 0u, inv);
        carrier_psram_read_sector(0u, rbuf);
        for (unsigned i = 0; i < 256u; i++) if (rbuf[i] != wbuf[i]) bad++;

        for (uint32_t s = 1u; s < total_sectors; s <<= 1) {
            fill_sector_pattern(wbuf, s, inv);
            carrier_psram_read_sector(s, rbuf);
            for (unsigned i = 0; i < 256u; i++) if (rbuf[i] != wbuf[i]) bad++;
        }
        fill_sector_pattern(wbuf, total_sectors - 1u, inv);
        carrier_psram_read_sector(total_sectors - 1u, rbuf);
        for (unsigned i = 0; i < 256u; i++) if (rbuf[i] != wbuf[i]) bad++;
    }

    /* 2. Sequential 256-sector (64 KB) throughput & integrity bench. */
    const uint32_t bench_sectors = 256u;
    uint64_t tw0 = time_us_64();
    for (uint32_t s = 0; s < bench_sectors; s++) {
        fill_sector_pattern(wbuf, s + 0x1000u, 0x5Au);
        carrier_psram_write_sector(s, wbuf);
    }
    uint64_t tw = time_us_64() - tw0;

    uint64_t tr0 = time_us_64();
    for (uint32_t s = 0; s < bench_sectors; s++) {
        fill_sector_pattern(wbuf, s + 0x1000u, 0x5Au);
        carrier_psram_read_sector(s, rbuf);
        if (memcmp(rbuf, wbuf, 256u) != 0) {
            for (unsigned i = 0; i < 256u; i++) if (rbuf[i] != wbuf[i]) bad++;
        }
    }
    uint64_t tr = time_us_64() - tr0;

    info->sck_hz     = s_psram.sck_hz;
    info->fudge      = s_psram.fudge;
    info->bad        = bad;
    info->check_us   = (uint32_t)(time_us_64() - t0);
    info->write_kbps = tw ? (uint32_t)((bench_sectors * 256ull * 1000ull) / tw) : 0u;
    info->read_kbps  = tr ? (uint32_t)((bench_sectors * 256ull * 1000ull) / tr) : 0u;
    info->ok         = (bad == 0u);
    return info->ok;
}

bool carrier_psram_set_speed(uint32_t target_sck_hz, bool use_fudge,
                             uint32_t *actual_sck_hz) {
    if (!s_psram.initialized) return false;
    unload_pio_program();
    if (!load_pio_program(target_sck_hz, use_fudge)) return false;
    if (actual_sck_hz) *actual_sck_hz = s_psram.sck_hz;
    return true;
}

static bool carrier_psram_verify_nondestructive(carrier_psram_info_t *info) {
    if (!s_psram.initialized) return false;
    uint32_t total_bytes   = info->bytes ? info->bytes : OS9_CARRIER_PSRAM_BYTES;
    uint32_t total_sectors = total_bytes / OS9_SECTOR_SIZE;

    unsigned count = 0u;
    s_saved_lsns[count++] = 0u;
    for (uint32_t s = 1u; s < total_sectors && count + 1u < PSRAM_BOUNDARY_MAX; s <<= 1) {
        s_saved_lsns[count++] = s;
    }
    if (total_sectors > 1u && count < PSRAM_BOUNDARY_MAX) {
        s_saved_lsns[count++] = total_sectors - 1u;
    }

    uint64_t t0 = time_us_64();
    for (unsigned i = 0; i < count; i++) {
        carrier_psram_read_sector(s_saved_lsns[i], s_saved_secs[i]);
    }

    uint8_t  wbuf[256], rbuf[256];
    uint32_t bad = 0u;
    static const uint8_t k_inv[2] = { 0x00u, 0xFFu };
    for (unsigned pass = 0; pass < 2u; pass++) {
        uint8_t inv = k_inv[pass];
        for (unsigned i = 0; i < count; i++) {
            fill_sector_pattern(wbuf, s_saved_lsns[i], inv);
            carrier_psram_write_sector(s_saved_lsns[i], wbuf);
        }
        for (unsigned i = 0; i < count; i++) {
            fill_sector_pattern(wbuf, s_saved_lsns[i], inv);
            carrier_psram_read_sector(s_saved_lsns[i], rbuf);
            if (memcmp(rbuf, wbuf, 256u) != 0) {
                for (unsigned j = 0; j < 256u; j++) {
                    if (rbuf[j] != wbuf[j]) bad++;
                }
            }
        }
    }

    /* Restore original contents. */
    for (unsigned i = 0; i < count; i++) {
        carrier_psram_write_sector(s_saved_lsns[i], s_saved_secs[i]);
    }

    /* Non-destructive 64 KB sequential read speed check. */
    const uint32_t bench_sectors = 256u;
    uint64_t tr0 = time_us_64();
    for (uint32_t s = 0; s < bench_sectors; s++) {
        carrier_psram_read_sector(s, rbuf);
    }
    uint64_t tr = time_us_64() - tr0;

    info->sck_hz     = s_psram.sck_hz;
    info->fudge      = s_psram.fudge;
    info->bad        = bad;
    info->check_us   = (uint32_t)(time_us_64() - t0);
    info->write_kbps = 0u;
    info->read_kbps  = tr ? (uint32_t)((bench_sectors * 256ull * 1000ull) / tr) : 0u;
    info->ok         = (bad == 0u);
    return info->ok;
}

bool carrier_psram_init_ex(uint32_t target_sck_hz, bool use_fudge,
                           bool preserve_contents,
                           carrier_psram_info_t *info) {
    memset(info, 0, sizeof(*info));

    if (!s_psram.initialized) {
        s_psram.pio = pio1;
        s_psram.sm  = (uint)pio_claim_unused_sm(s_psram.pio, true);

        dma_channel_claim(PSRAM_DMA_TX);
        s_psram.tx_cfg = dma_channel_get_default_config(PSRAM_DMA_TX);
        channel_config_set_transfer_data_size(&s_psram.tx_cfg, DMA_SIZE_8);
        channel_config_set_read_increment(&s_psram.tx_cfg, true);
        channel_config_set_write_increment(&s_psram.tx_cfg, false);
        channel_config_set_dreq(&s_psram.tx_cfg, pio_get_dreq(s_psram.pio, s_psram.sm, true));

        dma_channel_claim(PSRAM_DMA_RX);
        s_psram.rx_cfg = dma_channel_get_default_config(PSRAM_DMA_RX);
        channel_config_set_transfer_data_size(&s_psram.rx_cfg, DMA_SIZE_8);
        channel_config_set_read_increment(&s_psram.rx_cfg, false);
        channel_config_set_write_increment(&s_psram.rx_cfg, true);
        channel_config_set_dreq(&s_psram.rx_cfg, pio_get_dreq(s_psram.pio, s_psram.sm, false));

        /* Start in standard Mode 0 at <= 20 MHz for Reset + Read ID (max 33 MHz). */
        if (!load_pio_program(ID_SCK_HZ, false)) return false;
        s_psram.initialized = true;
    } else {
        unload_pio_program();
        if (!load_pio_program(ID_SCK_HZ, false)) return false;
    }

    busy_wait_us_32(200);   /* APS6404L power-up tPU >= 150 us */
    if (!preserve_contents) {
        psram_reset();
    }
    psram_read_id(info->id);
    info->bytes = decode_capacity(info->id);
    if (preserve_contents && info->bytes == 0u) {
        psram_reset();
        psram_read_id(info->id);
        info->bytes = decode_capacity(info->id);
    }
    info->present = (info->bytes > 0u);
    if (!info->present) {
        return false;
    }

    /* Switch to requested operating speed/mode. */
    unload_pio_program();
    if (!load_pio_program(target_sck_hz, use_fudge)) return false;

    bool ok = preserve_contents ? carrier_psram_verify_nondestructive(info)
                                : carrier_psram_verify(info);
    if (!ok && use_fudge && target_sck_hz > 50000000u &&
        clock_get_hz(clk_sys) >= 250000000u) {
        /* At 300 MHz, 50 MHz uses an exact integer clkdiv=3.0 (no SCK jitter, L8). */
        unload_pio_program();
        if (load_pio_program(50000000u, true)) {
            ok = preserve_contents ? carrier_psram_verify_nondestructive(info)
                                   : carrier_psram_verify(info);
        }
    }
    if (!ok && use_fudge) {
        /* Automatic safe fallback to 25 MHz standard Read (0x03). */
        unload_pio_program();
        if (!load_pio_program(25000000u, false)) return false;
        ok = preserve_contents ? carrier_psram_verify_nondestructive(info)
                               : carrier_psram_verify(info);
    }
    s_psram.total_sectors = ok ? (info->bytes / OS9_SECTOR_SIZE) : 0u;
    return ok;
}

bool carrier_psram_init(uint32_t target_sck_hz, bool use_fudge,
                        carrier_psram_info_t *info) {
    return carrier_psram_init_ex(target_sck_hz, use_fudge, false, info);
}

static bool bdev_read_sector(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    (void)ctx;
    if (!s_psram.initialized || lsn >= s_psram.total_sectors) {
        return false;
    }
    carrier_psram_read_sector(lsn, buf);
    return true;
}

static bool bdev_write_sector(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    (void)ctx;
    if (!s_psram.initialized || lsn >= s_psram.total_sectors) {
        return false;
    }
    carrier_psram_write_sector(lsn, buf);
    return true;
}

bool carrier_psram_make_bdev(os9_block_dev_t *out, uint32_t total_bytes) {
    if (!s_psram.initialized || out == NULL || total_bytes < (8u * OS9_SECTOR_SIZE)) {
        return false;
    }
    s_psram.total_sectors = total_bytes / OS9_SECTOR_SIZE;
    out->ctx              = NULL;
    out->total_sectors    = s_psram.total_sectors;
    out->read_only        = false;
    out->read_sector      = bdev_read_sector;
    out->write_sector     = bdev_write_sector;
    out->flush            = NULL;
    return true;
}
