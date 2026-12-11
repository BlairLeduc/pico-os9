/* serial_t1.h — PicoCalc USB-C CH340C UART0 exposed as OS-9 SCF /t1 (M7).
 *
 * RX is interrupt-driven via UART0_IRQ (in SRAM, normal priority 0x80 below
 * audio 0x40) into a 512-byte SPSC ring so zero bytes are lost at 115200 baud
 * even during full-screen LCD DMA blits.
 *
 * TX uses a 1024-byte Core 0 -> Core 1 SPSC ring drained by Core 1 alongside
 * log_pump(). When PICO_DEFAULT_UART==0 (default), opening /t1 automatically
 * pauses debug log output on UART0 until all /t1 paths close and TX drains.
 */
#ifndef PICO_OS9_SERIAL_T1_H
#define PICO_OS9_SERIAL_T1_H

#include <stdbool.h>
#include <stdint.h>

#include "fm_scf.h"

/* Initialize UART0 RX IRQ and configure `dev` as OS-9 /t1 (80x24, 115200 8N1).
 * Call on Core 0 after stdio_init_all() and before launching Core 1 (or right
 * after boot log completes). */
void serial_t1_init(os9_scf_dev_t *dev);

/* Enable UART0 RX interrupt on Core 0 (call once Core 0 enters OS-9 loop). */
void serial_t1_enable_rx_irq(void);

/* Pop one received byte on Core 0 (returns false if empty). */
bool serial_t1_pop_rx(uint8_t *out_ch);

/* Core 1 poll: drains TX ring to UART0 and applies pending SS.ComSt changes.
 * Returns true if any work was performed. */
bool serial_t1_core1_poll(void);

/* True when /t1 has open OS-9 paths or pending TX bytes (used to gate log_pump). */
bool serial_t1_is_active(void);

/* Telemetry counters. */
uint32_t serial_t1_rx_overflow(void);
uint32_t serial_t1_baud_current(void);

#endif /* PICO_OS9_SERIAL_T1_H */
