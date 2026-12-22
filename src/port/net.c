/* net.c — the Plus 2 W's radio and lwIP, on Core 1 (design.md §7 M11). */
#include "net.h"

#include <stdio.h>
#include <string.h>

net_status_t g_net;

void net_describe(char *out, size_t cap) {
    static const char *const text[] = {
        [NET_BAD_INI]  = "wifi.ini is wrong (see the log)",
        [NET_NO_RADIO] = "the radio did not start",
        [NET_JOINING]  = "joining",
        [NET_NO_IP]    = "joined, no address yet",
        [NET_NOT_FOUND] = "network not found",
        [NET_BAD_PASS] = "wrong password",
        [NET_FAILED]   = "could not join",
        [NET_LOST]     = "connection lost",
    };
    uint32_t st = g_net.state, ip = g_net.ip;
    if (st == NET_OFF) {
        snprintf(out, cap, "%s", "");
    } else if (st == NET_UP) {
        snprintf(out, cap, "Wi-Fi: %u.%u.%u.%u %lddBm", (unsigned)(ip & 0xFFu),
                 (unsigned)((ip >> 8) & 0xFFu), (unsigned)((ip >> 16) & 0xFFu),
                 (unsigned)(ip >> 24), (long)g_net.rssi);
    } else {
        snprintf(out, cap, "Wi-Fi: %s", text[st]);
    }
}

#if PICO_OS9_WIFI

#include "hardware/clocks.h"
#include "hardware/timer.h"
#include "pico/async_context_poll.h"
#include "pico/cyw43_arch.h"
#include "pico/cyw43_driver.h"

#include "log.h"
#include "os9_wifi.h"
#include "sd_blk.h"

#define RADIO_BUS_HZ   37500000u /* the SDK's own at 150 MHz: PIO at twice this */
#define CHECK_US       250000u
#define RSSI_US        10000000u
#define JOIN_LIMIT_US  30000000u /* to an address, or start again */
#define RETRY_MIN_US   5000000u
#define RETRY_MAX_US   60000000u

static os9_wifi_cfg_t s_cfg;
static bool           s_on;       /* the radio runs */
static bool           s_trying;   /* a join is under way, or worked */
static uint64_t       s_next_check, s_next_rssi, s_join_start, s_retry_at;
static uint32_t       s_retry_us;

/* ---- The SDK's polled context, less its sleeps -------------------------
 *
 * It waits in sleep_until() and a semaphore's timeout, whose alarms fire on Core 0
 * (HW §9.7). The driver waits only while it starts the radio or asks it something. */

static async_context_poll_t s_ctx;
static async_context_type_t s_ctx_type;

static void ctx_wait_until(async_context_t *self, absolute_time_t until) {
    (void)self;
    busy_wait_until(until);
}

static void ctx_wait_for_work_until(async_context_t *self, absolute_time_t until) {
    absolute_time_t end = absolute_time_min(self->next_time, until);
    while (!sem_try_acquire(&((async_context_poll_t *)self)->sem) && !time_reached(end)) {
        tight_loop_contents();
    }
}

/* ---- Load, for measuring (-DPICO_OS9_NET_TEST=ON) ----------------------
 *
 * Port 9 discards what it is sent, and port 19 sends as fast as it can. */

#if PICO_OS9_NET_TEST
#include "lwip/tcp.h"

static uint8_t s_junk[TCP_MSS];

static void test_send(struct tcp_pcb *pcb) {
    while (tcp_sndbuf(pcb) >= sizeof(s_junk) &&
           tcp_write(pcb, s_junk, sizeof(s_junk), 0u) == ERR_OK) {
        g_net.test_tx += sizeof(s_junk);
    }
    (void)tcp_output(pcb);
}

static err_t test_sent(void *arg, struct tcp_pcb *pcb, u16_t len) {
    (void)arg; (void)len;
    test_send(pcb);
    return ERR_OK;
}

static err_t test_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg; (void)err;
    if (p == NULL) {
        tcp_sent(pcb, NULL);
        if (tcp_close(pcb) != ERR_OK) {
            tcp_abort(pcb);
            return ERR_ABRT;
        }
        return ERR_OK;
    }
    g_net.test_rx += p->tot_len;
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static err_t test_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    if (err != ERR_OK || pcb == NULL) return ERR_VAL;
    tcp_recv(pcb, test_recv);
    if (arg != NULL) {
        tcp_sent(pcb, test_sent);
        test_send(pcb);
    }
    return ERR_OK;
}

static void test_listen(void) {
    static const u16_t ports[] = { 9u, 19u };
    for (unsigned i = 0; i < 2u; i++) {
        struct tcp_pcb *pcb = tcp_new();
        if (pcb == NULL || tcp_bind(pcb, IP_ANY_TYPE, ports[i]) != ERR_OK) continue;
        pcb = tcp_listen(pcb);
        tcp_arg(pcb, i == 1u ? s_junk : NULL);
        tcp_accept(pcb, test_accept);
    }
    log_core1("net: TEST BUILD: port 9 discards, port 19 sends\n");
}
#endif

/* ---- Joining ----------------------------------------------------------- */

static void set_state(net_state_t st) {
    if (g_net.state == (uint32_t)st) return;
    g_net.state = (uint32_t)st;
    char line[64];
    net_describe(line, sizeof(line));
    if (st == NET_UP) log_core1("net: %s, joined in %lu ms\n", line, (unsigned long)g_net.join_ms);
    else              log_core1("net: %s\n", line);
}

static void join(uint64_t now) {
    static const uint32_t auth[] = {
        [OS9_WIFI_OPEN] = CYW43_AUTH_OPEN,
        [OS9_WIFI_WPA2] = CYW43_AUTH_WPA2_AES_PSK,
        [OS9_WIFI_WPA3] = CYW43_AUTH_WPA3_WPA2_AES_PSK,
    };
    s_join_start = now;
    s_trying     = true;
    g_net.joins++;
    set_state(NET_JOINING);
    (void)cyw43_arch_wifi_connect_async(s_cfg.ssid, s_cfg.pass[0] != '\0' ? s_cfg.pass : NULL,
                                        auth[s_cfg.auth]);
}

static void retry_later(net_state_t why, uint64_t now) {
    s_trying   = false;
    s_retry_at = now + s_retry_us;
    s_retry_us = (s_retry_us * 2u > RETRY_MAX_US) ? RETRY_MAX_US : s_retry_us * 2u;
    g_net.ip   = 0u;
    set_state(why);
}

/* True if it asked the radio for something, and so waited for its answer. */
static bool check_link(uint64_t now) {
    if (!s_trying) {
        if (now < s_retry_at) return false;
        join(now);
        return true;
    }
    int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    if (link == CYW43_LINK_UP) {
        if (g_net.state != NET_UP) {
            g_net.ip      = ip4_addr_get_u32(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA]));
            g_net.join_ms = (uint32_t)((now - s_join_start) / 1000u);
            s_retry_us    = RETRY_MIN_US;
            s_next_rssi   = now;
        }
        bool asked = false;
        if (now >= s_next_rssi) {
            int32_t rssi = 0;
            s_next_rssi  = now + RSSI_US;
            if (cyw43_wifi_get_rssi(&cyw43_state, &rssi) == 0) g_net.rssi = rssi;
            asked = true;
        }
        set_state(NET_UP);
        return asked;
    }
    if (g_net.state == NET_UP)            retry_later(NET_LOST, now);
    else if (link == CYW43_LINK_NONET)    retry_later(NET_NOT_FOUND, now);
    else if (link == CYW43_LINK_BADAUTH)  retry_later(NET_BAD_PASS, now);
    else if (link == CYW43_LINK_FAIL || link == CYW43_LINK_DOWN ||
             now - s_join_start > JOIN_LIMIT_US) {
        (void)cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
        retry_later(NET_FAILED, now);
        return true;
    } else {
        set_state(link == CYW43_LINK_NOIP ? NET_NO_IP : NET_JOINING);
    }
    return false;
}

/* ---- Core 1 ------------------------------------------------------------- */

static bool read_ini(void) {
    /* A disk image is at least 1024 bytes, so `mount /d0 /os9/wifi.ini` cannot
     * read a file that fits here. */
    static char text[1024];
    uint32_t    len = 0u;
    int         got = sd_blk_core1_read_text(OS9_WIFI_INI, text, sizeof(text) - 1u, &len);
    const char *err = (got < 0) ? "it is over 1023 bytes"
                    : (got > 0) ? os9_wifi_parse(&s_cfg, text, len) : NULL;
    memset(text, 0, sizeof(text));
#if PICO_OS9_NET_TEST
    if (got == 0) { /* start the radio all the same, and look for what is not there */
        snprintf(s_cfg.ssid, sizeof(s_cfg.ssid), "pico-os9 test");
        return true;
    }
#endif
    if (got == 0) {
        log_core1("  wi-fi        : off (no %s)\n", OS9_WIFI_INI);
        return false;
    }
    if (err != NULL) {
        log_core1("  wi-fi        : off: %s: %s\n", OS9_WIFI_INI, err);
        g_net.state = NET_BAD_INI;
        return false;
    }
    return true;
}

void net_core1_init(void) {
    if (!read_ini()) return;

    uint32_t t0  = time_us_32();
    uint32_t div = clock_get_hz(clk_sys) / 2u; /* of the PIO's 2 cycles a bit, in 1/256ths */
    div          = (uint32_t)(((uint64_t)div * 256u + RADIO_BUS_HZ - 1u) / RADIO_BUS_HZ);
    cyw43_set_pio_clkdiv_int_frac8(div >> 8, (uint8_t)(div & 0xFFu));

    (void)async_context_poll_init_with_defaults(&s_ctx);
    s_ctx_type                     = *s_ctx.core.type;
    s_ctx_type.wait_until          = ctx_wait_until;
    s_ctx_type.wait_for_work_until = ctx_wait_for_work_until;
    s_ctx.core.type                = &s_ctx_type;
    cyw43_arch_set_async_context(&s_ctx.core);

    uint32_t country = (s_cfg.country[0] != '\0')
                           ? CYW43_COUNTRY(s_cfg.country[0], s_cfg.country[1], 0)
                           : CYW43_COUNTRY_WORLDWIDE;
    bool ok = cyw43_arch_init_with_country(country) == 0;
    if (ok) {
        cyw43_arch_enable_sta_mode(); /* powers it and loads its firmware; says nothing */
        ok = (cyw43_state.itf_state & (1u << CYW43_ITF_STA)) != 0u;
    }
    g_net.start_us = time_us_32() - t0;
    if (!ok) {
        g_net.state = NET_NO_RADIO;
        log_core1("  wi-fi        : FAIL: the radio did not start (%lu us)\n",
                  (unsigned long)g_net.start_us);
        return;
    }
    log_core1("  wi-fi        : on, %lu us, bus %lu kHz\n", (unsigned long)g_net.start_us,
              (unsigned long)((uint64_t)clock_get_hz(clk_sys) * 128u / div / 1000u));
#if PICO_OS9_NET_TEST
    test_listen();
#endif
    s_on        = true;
    s_retry_us  = RETRY_MIN_US;
    g_net.state = NET_JOINING;
}

bool net_core1_poll(void) {
    if (!s_on) return false;
    uint32_t t0     = time_us_32();
    bool     worked = sem_available(&s_ctx.sem) > 0 || time_reached(s_ctx.core.next_time);
    if (worked) {
        (void)sem_try_acquire(&s_ctx.sem);
        cyw43_arch_poll();
        uint32_t us = time_us_32() - t0;
        if (us > g_net.poll_us) g_net.poll_us = us;
    }
    uint64_t now = time_us_64();
    if (now >= s_next_check) {
        s_next_check = now + CHECK_US;
        if (check_link(now)) {
            uint32_t us = (uint32_t)(time_us_64() - now);
            if (us > g_net.ctl_us) g_net.ctl_us = us;
        }
    }
    return worked;
}

#endif /* PICO_OS9_WIFI */
