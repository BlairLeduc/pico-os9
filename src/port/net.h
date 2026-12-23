/* net.h — the Plus 2 W's radio and lwIP, on Core 1 (design.md §7 M11).
 *
 * Built only for a board with a radio (PICO_OS9_WIFI); without, or with no
 * /os9/wifi.ini, the radio is never powered.
 */
#ifndef PICO_OS9_NET_H
#define PICO_OS9_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os9_net.h"

typedef enum {
    NET_OFF = 0,   /* no wifi.ini, or this build has no Wi-Fi */
    NET_BAD_INI,   /* wifi.ini is there and says nothing usable */
    NET_NO_RADIO,  /* it did not start */
    NET_JOINING,
    NET_NO_IP,     /* joined, waiting for DHCP */
    NET_UP,
    NET_NOT_FOUND, /* these four: between tries */
    NET_BAD_PASS,
    NET_FAILED,
    NET_LOST,
} net_state_t;

/* Written by Core 1; Core 0 reads it a field at a time. */
typedef struct {
    volatile uint32_t state;    /* net_state_t */
    volatile uint32_t ip;       /* as lwIP has it: the first number in the low byte */
    volatile int32_t  rssi;     /* dBm */
    volatile uint32_t start_us; /* powering the radio and loading its firmware */
    volatile uint32_t join_ms;  /* the last join, from its start to an address */
    volatile uint32_t joins;
    volatile uint32_t poll_us;  /* longest net_core1_poll in this heartbeat */
    volatile uint32_t ctl_us;   /* longest that asked the radio to join, or how strong */
    volatile uint32_t open;     /* /N channels in use */
    volatile uint32_t calls;    /* callers taken, in all */
    volatile uint32_t tcp_rx;   /* their bytes */
    volatile uint32_t tcp_tx;
    volatile uint32_t test_rx;  /* PICO_OS9_NET_TEST's bytes */
    volatile uint32_t test_tx;
} net_status_t;

extern net_status_t g_net;

#if PICO_OS9_WIFI
void net_core1_init(void); /* reads wifi.ini: after the card is mounted */
bool net_core1_poll(void); /* true if there was something to do */

os9_net_ops_t net_ops(void); /* Core 0's side of /N's channels, for os9_net_init */
#else
static inline void net_core1_init(void) {}
static inline bool net_core1_poll(void) { return false; }
#endif

/* One line for a person: "Wi-Fi: 192.168.1.20 -52dBm". Empty if this is NET_OFF. */
void net_describe(char *out, size_t cap);

#endif /* PICO_OS9_NET_H */
