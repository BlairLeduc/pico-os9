/* sd.h — SD card in SPI mode on spi0 (HW §7.1). Single-owner (Core 1). */
#ifndef PICO_OS9_SD_H
#define PICO_OS9_SD_H

#include <stdbool.h>
#include <stdint.h>

#define SD_BLOCK 512u

typedef enum {
    SD_OK       = 0,
    SD_NO_CARD  = -1,
    SD_NO_REPLY = -2,
    SD_REJECTED = -3,
    SD_UNUSABLE = -4,
} sd_status_t;

bool        sd_present(void);
sd_status_t sd_init(uint32_t *hz, bool *high_capacity);
uint32_t    sd_reapply_baud(void);
sd_status_t sd_read(uint32_t block, uint8_t *buf);
sd_status_t sd_write(uint32_t block, const uint8_t *buf);

#endif /* PICO_OS9_SD_H */
