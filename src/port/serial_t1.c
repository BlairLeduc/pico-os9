/* serial_t1.c — PicoCalc USB-C CH340C UART0 as OS-9 SCF /t1 (design.md §3.2, M7). */

#include "serial_t1.h"

#include <stdbool.h>
#include <stdint.h>

#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "hardware/uart.h"
#include "pico/platform.h"

#include "log.h"
#include "os9_defs.h"

#define T1_UART          uart0
#define T1_PIN_TX        0u
#define T1_PIN_RX        1u
#define T1_DEFAULT_BAUD  115200u

#define T1_RX_RING       512u
#define T1_TX_RING       1024u
#define T1_TX_HEADROOM   16u /* min free bytes before tx_ready reports true */
_Static_assert((T1_RX_RING & (T1_RX_RING - 1u)) == 0, "T1_RX_RING power of 2");
_Static_assert((T1_TX_RING & (T1_TX_RING - 1u)) == 0, "T1_TX_RING power of 2");

/* PL011 UARTDR error bits: FE (bit 8), PE (bit 9), BE (bit 10). */
#define T1_DR_ERR_MASK   0x0700u

/* RX ring: UART0_IRQ (Core 0) -> Core 0 pump_serial_t1(). */
static uint8_t           s_rx_ring[T1_RX_RING];
static volatile uint32_t s_rx_head;
static volatile uint32_t s_rx_tail;
static volatile uint32_t s_rx_ovf;
static volatile uint32_t s_rx_err;

/* TX ring: Core 0 SCF write -> Core 1 serial_t1_core1_poll(). */
static uint8_t           s_tx_ring[T1_TX_RING];
static volatile uint32_t s_tx_head;
static volatile uint32_t s_tx_tail;
static volatile uint32_t s_tx_drops;

/* Open reference count & sequence-numbered SS.ComSt mailbox (Core 0 -> Core 1). */
static volatile uint32_t s_open_refs;
static volatile uint32_t s_comst_req_seq;
static uint32_t          s_comst_done_seq;
static volatile uint8_t  s_comst_par;
static volatile uint8_t  s_comst_bau;
static bool              s_uart_custom_cfg;
static volatile uint32_t s_cur_baud = T1_DEFAULT_BAUD;

static void __not_in_flash_func(t1_uart0_irq)(void) {
    while (uart_is_readable(T1_UART)) {
        uint32_t dr = uart_get_hw(T1_UART)->dr;
        if ((dr & T1_DR_ERR_MASK) != 0u) {
            s_rx_err++;
            continue;
        }
        /* Discard bytes arriving while no OS-9 path has /t1 open (L9). */
        if (s_open_refs == 0u) {
            continue;
        }
        uint32_t h   = s_rx_head;
        uint32_t nxt = h + 1u;
        if ((uint32_t)(nxt - s_rx_tail) <= T1_RX_RING) {
            s_rx_ring[h & (T1_RX_RING - 1u)] = (uint8_t)(dr & 0xFFu);
            __dmb();
            s_rx_head = nxt;
        } else {
            s_rx_ovf++;
        }
    }
}

static bool t1_tx_ready(void *ctx) {
    (void)ctx;
    uint32_t used = (uint32_t)(s_tx_head - s_tx_tail);
    return (used <= (T1_TX_RING - T1_TX_HEADROOM));
}

static void t1_tx_byte(void *ctx, uint8_t ch) {
    (void)ctx;
    /* Never spin-wait Core 0 (H1): back-pressure is handled via t1_tx_ready()
     * + OS9_PROC_WAIT_IO. If somehow full (e.g. raw echo), count drop safely. */
    uint32_t h = s_tx_head;
    if ((uint32_t)(h - s_tx_tail) >= T1_TX_RING) {
        s_tx_drops++;
        return;
    }
    s_tx_ring[h & (T1_TX_RING - 1u)] = ch;
    __dmb();
    s_tx_head = h + 1u;
}

static void t1_on_open(void *ctx) {
    (void)ctx;
    /* Core 1 solely owns log_set_paused() and polls serial_t1_core1_poll()
     * before log_pump(), eliminating open/unpause races (M1). */
    s_open_refs++;
    __dmb();
}

static void t1_on_close(void *ctx) {
    (void)ctx;
    if (s_open_refs > 0u) {
        s_open_refs--;
        __dmb();
    }
}

static void t1_on_comst(void *ctx, uint8_t par, uint8_t bau) {
    (void)ctx;
    s_comst_par = par;
    s_comst_bau = bau;
    __dmb();
    s_comst_req_seq++;
}

void serial_t1_init(os9_scf_dev_t *dev) {
    s_rx_head         = 0u;
    s_rx_tail         = 0u;
    s_rx_ovf          = 0u;
    s_rx_err          = 0u;
    s_tx_head         = 0u;
    s_tx_tail         = 0u;
    s_tx_drops        = 0u;
    s_open_refs       = 0u;
    s_comst_req_seq   = 0u;
    s_comst_done_seq  = 0u;
    s_uart_custom_cfg = false;
    s_cur_baud        = T1_DEFAULT_BAUD;

#if !(PICO_OS9_UART && PICO_DEFAULT_UART == 0)
    /* Initialize UART0 explicitly whenever stdio did not initialize it (M2:
     * covers both PICO_OS9_DEBUG_UART1=ON and PICO_OS9_UART=OFF). */
    uart_init(T1_UART, T1_DEFAULT_BAUD);
    gpio_set_function(T1_PIN_TX, GPIO_FUNC_UART);
    gpio_set_function(T1_PIN_RX, GPIO_FUNC_UART);
    uart_set_format(T1_UART, 8u, 1u, UART_PARITY_NONE);
    uart_set_fifo_enabled(T1_UART, true);
#endif

    os9_scf_dev_init(dev, t1_tx_byte, NULL, 80u, 24u, false);
    dev->tx_ready                  = t1_tx_ready;
    dev->default_opts[OS9_SCF_PAR] = OS9_PAR_NONE;
    dev->default_opts[OS9_SCF_BAU] = OS9_BAU_115200;
    dev->drv_ctx   = dev;
    dev->on_open   = t1_on_open;
    dev->on_close  = t1_on_close;
    dev->on_comst  = t1_on_comst;
}

void serial_t1_enable_rx_irq(void) {
    /* Drain any pre-boot line noise from UART0 RX FIFO before arming IRQ. */
    while (uart_is_readable(T1_UART)) {
        (void)uart_getc(T1_UART);
    }
    irq_set_exclusive_handler(UART0_IRQ, t1_uart0_irq);
    irq_set_priority(UART0_IRQ, 0x80u); /* Normal priority: audio DMA_IRQ_0 is 0x40 */
    irq_set_enabled(UART0_IRQ, true);
    uart_set_irq_enables(T1_UART, true, false); /* RX + RX-timeout IRQ only */
}

bool serial_t1_pop_rx(uint8_t *out_ch) {
    uint32_t t = s_rx_tail;
    uint32_t h = s_rx_head;
    if (t == h) {
        return false;
    }
    __dmb();
    *out_ch = s_rx_ring[t & (T1_RX_RING - 1u)];
    __dmb();
    s_rx_tail = t + 1u;
    return true;
}

static inline bool t1_uart_tx_idle(void) {
    return (uart_get_hw(T1_UART)->fr & UART_UARTFR_BUSY_BITS) == 0u;
}

bool serial_t1_core1_poll(void) {
    bool did = false;

#if PICO_OS9_UART && (PICO_DEFAULT_UART == 0)
    /* Core 1 solely owns log_set_paused(): pause debug log immediately if
     * /t1 is open or still has TX bytes queued (M1). */
    bool want_active = (s_open_refs > 0u) || (s_tx_tail != s_tx_head);
    if (want_active && !log_is_paused()) {
        log_set_paused(true);
    }
#endif

    /* 1. Drain Core 0 -> UART0 TX ring non-blockingly. */
    uint32_t t = s_tx_tail;
    uint32_t h = s_tx_head;
    if (t != h) {
        __dmb();
        while (t != h && uart_is_writable(T1_UART)) {
            uart_putc_raw(T1_UART, (char)s_tx_ring[t & (T1_TX_RING - 1u)]);
            t++;
            did = true;
        }
        __dmb();
        s_tx_tail = t;
    }

    /* 2. Apply pending SS.ComSt baud/format change non-blockingly once TX idle (M3, L4). */
    uint32_t req_seq = s_comst_req_seq;
    if (req_seq != s_comst_done_seq && s_tx_tail == s_tx_head &&
        t1_uart_tx_idle()) {
        __dmb();
        uint8_t par = s_comst_par;
        uint8_t bau = s_comst_bau;
        s_comst_done_seq = req_seq;

        uint32_t baud = os9_scf_baud_hz(bau);
        uint8_t  data_bits = 8u, stop_bits = 1u, parity_code = 0u;
        os9_scf_decode_format(par, bau, &data_bits, &stop_bits, &parity_code);
        uart_parity_t up = UART_PARITY_NONE;
        if (parity_code == 1u) up = UART_PARITY_ODD;
        else if (parity_code == 2u) up = UART_PARITY_EVEN;

        s_cur_baud = uart_set_baudrate(T1_UART, baud);
        uart_set_format(T1_UART, data_bits, stop_bits, up);
        s_uart_custom_cfg = (baud != T1_DEFAULT_BAUD) ||
                            (data_bits != 8u) || (stop_bits != 1u) ||
                            (up != UART_PARITY_NONE);
        did = true;
    }

#if PICO_OS9_UART && (PICO_DEFAULT_UART == 0)
    /* 3. Resume UART0 debug logging non-blockingly once /t1 closed & UART idle,
     *    restoring 115200 8-N-1 if /t1 had changed baud/format (M1, M3). */
    if (log_is_paused() && s_open_refs == 0u && s_tx_tail == s_tx_head &&
        t1_uart_tx_idle()) {
        if (s_uart_custom_cfg) {
            s_cur_baud = uart_set_baudrate(T1_UART, T1_DEFAULT_BAUD);
            uart_set_format(T1_UART, 8u, 1u, UART_PARITY_NONE);
            s_uart_custom_cfg = false;
        }
        /* Re-verify Core 0 did not reopen /t1 during format restore. */
        __dmb();
        if (s_open_refs == 0u && s_tx_tail == s_tx_head) {
            log_set_paused(false);
        }
    }
#endif

    return did;
}

uint32_t serial_t1_rx_overflow(void)  { return s_rx_ovf; }
uint32_t serial_t1_rx_errors(void)    { return s_rx_err; }
uint32_t serial_t1_tx_drops(void)     { return s_tx_drops; }
uint32_t serial_t1_baud_current(void) { return s_cur_baud; }
