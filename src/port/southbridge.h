/* southbridge.h — PicoCalc STM32 keyboard/power MCU on i2c1 (HW §6).
 *
 * Address 0x1F, 10 kHz. Owned exclusively by Core 1 (thread context only).
 */
#ifndef PICO_OS9_SOUTHBRIDGE_H
#define PICO_OS9_SOUTHBRIDGE_H

#include <stdint.h>

#define SB_REG_VER  0x01u   /* [0, version]                                 */
#define SB_REG_KEY  0x04u   /* [FIFO depth | caps bit 5 | num bit 6, 0]     */
#define SB_REG_BKL  0x05u   /* [reg, LCD backlight] — steps of 16, 16..240  */
#define SB_REG_RST  0x08u   /* READ resets MCU — refused by sb_read         */
#define SB_REG_FIF  0x09u   /* [state, key], [0,0] when empty               */
#define SB_REG_BK2  0x0Au   /* [reg, keyboard backlight]                    */
#define SB_REG_BAT  0x0Bu   /* [reg, percent | bit 7 charging]              */

#define SB_WRITE    0x80u

typedef enum {
    SB_OK      = 0,
    SB_BUSY    = -1,
    SB_NACK    = -2,
    SB_TIMEOUT = -3,
    SB_REFUSED = -4,
} sb_status_t;

uint32_t    sb_init(void);
sb_status_t sb_read(uint8_t reg, uint8_t reply[2]);
sb_status_t sb_write(uint8_t reg, uint8_t value, uint8_t reply[2]);
uint32_t    sb_error_count(void);

#endif /* PICO_OS9_SOUTHBRIDGE_H */
