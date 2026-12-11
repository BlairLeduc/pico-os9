/* serial_t1.h — PicoCalc USB-C CH340C UART0 exposed as OS-9 SCF /t1 (M7).
 *
 * RX is interrupt-driven via UART0_IRQ (in SRAM, normal priority 0x80 below
 * audio 0x40) into a 512-byte SPSC ring so zero bytes are lost at 115200 baud
 * even during full-screen LCD DMA blits.
 *
 * TX uses a 1024-byte Core 0 -> Core 1 SPSC ring drained non-blockingly by
 * Core 1 alongside log_pump(). Back-pressure uses SCF tx_ready + OS-9
 * OS9_PROC_WAIT_IO so Core 0 never stalls at low baud rates. Core 1 solely
 * owns log_set_paused(), restoring 115200 8-N-1 before resuming UART0 logs.
 */
#ifndef PICO_OS9_SERIAL_T1_H
#define PICO_OS9_SERIAL_T1_H

#include <stdbool.h>
#include <stdint.h>

#include "fm_scf.h"

/* Configure UART0 (if not already initialized by stdio) and bind `dev` as /t1.
 * Call serial_t1_enable_rx_irq() separately once Core 0 enters the OS-9 loop. */
void serial_t1_init(os9_scf_dev_t *dev);

/* Enable UART0 RX interrupt on Core 0 (call once Core 0 enters OS-9 loop). */
void serial_t1_enable_rx_irq(void);

/* Pop one received byte on Core 0 (returns false if empty). */
bool serial_t1_pop_rx(uint8_t *out_ch);

/* Core 1 poll: drains TX ring to UART0, manages UART0 log pause/resume, and
 * applies pending SS.ComSt changes non-blockingly. Returns true if active. */
bool serial_t1_core1_poll(void);

/* Telemetry counters. */
uint32_t serial_t1_rx_overflow(void);
uint32_t serial_t1_rx_errors(void);
uint32_t serial_t1_tx_drops(void);
uint32_t serial_t1_baud_current(void);

#endif /* PICO_OS9_SERIAL_T1_H */
