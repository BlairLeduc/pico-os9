/* log.h — lock-free Core 0 -> Core 1 UART log ring (EL §2.3, AGENTS.md).
 *
 * Core 0 never calls printf once the kernel runs: it formats into this SPSC
 * ring and Core 1 drains it to the UART FIFO without stalling Core 0.
 */
#ifndef PICO_OS9_LOG_H
#define PICO_OS9_LOG_H

#include <stdbool.h>

void     log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void     log_pump(void);
void     log_core1(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
unsigned log_dropped(void);
void     log_set_paused(bool paused);
bool     log_is_paused(void);

#endif /* PICO_OS9_LOG_H */
