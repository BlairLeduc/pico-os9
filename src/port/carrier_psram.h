/* carrier_psram.h — ClockworkPi PicoCalc carrier board 8 MB SPI PSRAM (/r0).
 *
 * APS6404L on CS=GP20, SCK=GP21, MOSI=GP2, MISO=GP3 via PIO SPI + DMA
 * (design.md §3.2, §5.3, §8 #1).
 */
#ifndef PICO_OS9_CARRIER_PSRAM_H
#define PICO_OS9_CARRIER_PSRAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fm_rbf.h"

#define CARRIER_PSRAM_PIN_CS   20u
#define CARRIER_PSRAM_PIN_SCK  21u
#define CARRIER_PSRAM_PIN_MOSI 2u
#define CARRIER_PSRAM_PIN_MISO 3u

typedef struct {
    bool     present;       /* MF ID == 0x0D and KGD == 0x5D               */
    bool     ok;            /* round-trip verification passed              */
    uint8_t  id[8];         /* raw 8-byte Read ID (0x9F) response          */
    uint32_t bytes;         /* detected capacity in bytes (expected 8 MB)  */
    uint32_t sck_hz;        /* operating SCK frequency in Hz               */
    bool     fudge;         /* true if high-speed fudge PIO program active */
    uint32_t bad;           /* mismatched bytes in verification            */
    uint32_t check_us;      /* verification elapsed microseconds           */
    uint32_t write_kbps;    /* measured sequential 256 B sector write KB/s */
    uint32_t read_kbps;     /* measured sequential 256 B sector read KB/s  */
} carrier_psram_info_t;

/* Initialize PIO SPI on pio1, reset APS6404L, read chip ID at safe speed,
 * switch to requested operating mode, and run a destructive round-trip +
 * sector throughput check across the full 8 MB address space. */
bool carrier_psram_init(uint32_t target_sck_hz, bool use_fudge,
                        carrier_psram_info_t *info);

/* Extended init for /r0: when `preserve_contents` is true (e.g. soft reboot),
 * verifies address lines non-destructively (saving & restoring boundary
 * sectors) so an existing /r0 RAM disk can survive Ctrl+Alt+Del. Automatically
 * falls back from high-speed fudge mode to 25 MHz standard Read (0x03) if
 * verification detects any mismatch. */
bool carrier_psram_init_ex(uint32_t target_sck_hz, bool use_fudge,
                           bool preserve_contents,
                           carrier_psram_info_t *info);

/* Build an os9_block_dev_t backed by the carrier PSRAM for /r0 (Core 0). */
bool carrier_psram_make_bdev(os9_block_dev_t *out, uint32_t total_bytes);

/* Reconfigure operating speed/program (e.g., to benchmark multiple speeds in M0). */
bool carrier_psram_set_speed(uint32_t target_sck_hz, bool use_fudge,
                             uint32_t *actual_sck_hz);

/* Run a round-trip pattern check + 256-byte sector throughput bench at the
 * currently configured speed. Destroys PSRAM contents. */
bool carrier_psram_verify(carrier_psram_info_t *info);

/* Read/write arbitrary byte ranges (internally chunked to 16-byte bursts to
 * respect APS6404L tCEM <= 8 us and 1 KB page boundaries). */
void carrier_psram_read(uint32_t addr, uint8_t *dst, size_t len);
void carrier_psram_write(uint32_t addr, const uint8_t *src, size_t len);

/* OS-9 256-byte logical sector helpers for /r0. */
void carrier_psram_read_sector(uint32_t lsn, uint8_t buf[256]);
void carrier_psram_write_sector(uint32_t lsn, const uint8_t buf[256]);

#endif /* PICO_OS9_CARRIER_PSRAM_H */
