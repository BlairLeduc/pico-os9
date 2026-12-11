/* log.c — Core 0 -> Core 1 UART log ring (carried from pico-coco3). */

#include "log.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>

#include "hardware/sync.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"

#include "config.h"

#define LOG_RING OS9_LOG_RING
_Static_assert((LOG_RING & (LOG_RING - 1u)) == 0, "OS9_LOG_RING must be a power of two");

#if PICO_OS9_UART
static char              s_ring[LOG_RING];
static volatile uint32_t s_head;     /* Core 0 only */
static volatile uint32_t s_tail;     /* Core 1 only */
static bool              s_mid_line; /* Core 1 only */
#endif
static volatile unsigned s_dropped;
static volatile bool     s_paused;

void log_set_paused(bool paused) {
    s_paused = paused;
    __dmb();
}

bool log_is_paused(void) {
    return s_paused;
}

void log_printf(const char *fmt, ...) {
#if !PICO_OS9_UART
    (void)fmt;
    return;
#else
    char line[OS9_LOG_LINE];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((unsigned)n >= sizeof(line)) n = (int)(sizeof(line) - 1u);

    unsigned need = (unsigned)n;
    for (int i = 0; i < n; i++) need += (line[i] == '\n') ? 1u : 0u;

    uint32_t head = s_head;
    if (LOG_RING - (head - s_tail) < need) {
        s_dropped++;
        return;
    }
    for (int i = 0; i < n; i++) {
        if (line[i] == '\n') s_ring[head++ & (LOG_RING - 1u)] = '\r';
        s_ring[head++ & (LOG_RING - 1u)] = line[i];
    }
    __dmb();
    s_head = head;
#endif
}

void log_pump(void) {
#if !PICO_OS9_UART
    return;
#else
    if (s_paused) {
        /* /t1 owns UART0: discard debug lines cleanly so ring never stalls. */
        s_tail = s_head;
        s_mid_line = false;
        return;
    }
    uint32_t tail = s_tail;
    uint32_t head = s_head;
    if (tail == head) return;
    __dmb();
    while (tail != head && uart_is_writable(uart_default)) {
        char c = s_ring[tail++ & (LOG_RING - 1u)];
        uart_putc_raw(uart_default, c);
        s_mid_line = (c != '\n');
    }
    __dmb();
    s_tail = tail;
#endif
}

void log_core1(const char *fmt, ...) {
#if !PICO_OS9_UART
    (void)fmt;
#else
    if (s_paused) return;
    while (s_mid_line && s_tail != s_head) log_pump();
    if (s_paused) return;
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
#endif
}

unsigned log_dropped(void) {
    return s_dropped;
}
