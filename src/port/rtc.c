/* rtc.c — DS3231 RTC on i2c0 GP4/GP5 (carried from pico-coco3). */

#include "rtc.h"

#include <stdbool.h>

#include "hardware/sync.h"
#include "pico/stdlib.h"
#include "calendar.h"
#include "ff.h"
#include "picocalc_shell.h"

#if PICO_OS9_DS3231
#include "hardware/gpio.h"
#include "hardware/i2c.h"

#define RTC_I2C        i2c0
#define RTC_PIN_SDA    4
#define RTC_PIN_SCL    5
#define RTC_ADDR       0x68u
#define RTC_HZ         100000u
#define RTC_TIMEOUT_US 5000u
#endif

#define RTC_EVERY_US   60000000u

host_clock_t g_clock;

static uint32_t          s_base;
static uint64_t          s_base_us;
static volatile uint32_t s_set_req_seq;
static uint32_t          s_set_done_seq;
static volatile uint32_t s_set_secs;

#if PICO_OS9_DS3231
static uint64_t s_next_us;

static unsigned unbcd(uint8_t b) {
    return (unsigned)((b >> 4) * 10u + (b & 0x0Fu));
}

static uint8_t to_bcd(unsigned v) {
    return (uint8_t)(((v / 10u) << 4) | (v % 10u));
}

static bool write_ds3231(uint32_t secs) {
    os9_calendar_t t;
    os9_calendar_from_secs((int64_t)secs, &t);
    if (t.year < 2000u || t.year > 2099u || !os9_calendar_valid(&t)) {
        return false;
    }
    /* Day-of-week: 2000-01-01 was Saturday = 7 in DS3231 Sun=1..Sat=7 convention. */
    unsigned days = (unsigned)(secs / 86400u);
    uint8_t  dow  = (uint8_t)(((days + 6u) % 7u) + 1u);
    uint8_t  yr   = (uint8_t)(t.year % 100u);

    uint8_t buf[8] = {
        0x00u,
        to_bcd(t.second),
        to_bcd(t.minute),
        to_bcd(t.hour), /* 24-hour mode (bit 6 = 0) */
        dow,
        to_bcd(t.day),
        to_bcd(t.month),
        to_bcd(yr),
    };
    if (i2c_write_timeout_us(RTC_I2C, RTC_ADDR, buf, sizeof(buf), false, RTC_TIMEOUT_US) != (int)sizeof(buf)) {
        g_clock.errors++;
        return false;
    }
    /* Clear Oscillator Stop Flag (OSF, reg 0x0F bit 7) if set. */
    uint8_t sreg = 0x0Fu, sval = 0u;
    if (i2c_write_timeout_us(RTC_I2C, RTC_ADDR, &sreg, 1, true, RTC_TIMEOUT_US) == 1 &&
        i2c_read_timeout_us(RTC_I2C, RTC_ADDR, &sval, 1, false, RTC_TIMEOUT_US) == 1 &&
        (sval & 0x80u) != 0u) {
        uint8_t clr[2] = { 0x0Fu, (uint8_t)(sval & 0x7Fu) };
        (void)i2c_write_timeout_us(RTC_I2C, RTC_ADDR, clr, 2, false, RTC_TIMEOUT_US);
    }
    g_clock.writes++;
    return true;
}

static bool read_ds3231(uint32_t *secs) {
    uint8_t reg = 0, r[7];
    if (i2c_write_timeout_us(RTC_I2C, RTC_ADDR, &reg, 1, true, RTC_TIMEOUT_US) != 1 ||
        i2c_read_timeout_us(RTC_I2C, RTC_ADDR, r, 7, false, RTC_TIMEOUT_US) != 7) {
        g_clock.errors++;
        return false;
    }
    unsigned h;
    if (r[2] & 0x40u) {
        h = (unbcd(r[2] & 0x1Fu) % 12u) + ((r[2] & 0x20u) ? 12u : 0u);
    } else {
        h = unbcd(r[2] & 0x3Fu);
    }
    os9_calendar_t t = {
        .year   = (uint16_t)(2000u + unbcd(r[6]) + ((r[5] & 0x80u) ? 100u : 0u)),
        .month  = (uint8_t)unbcd(r[5] & 0x1Fu),
        .day    = (uint8_t)unbcd(r[4] & 0x3Fu),
        .hour   = (uint8_t)h,
        .minute = (uint8_t)unbcd(r[1] & 0x7Fu),
        .second = (uint8_t)unbcd(r[0] & 0x7Fu),
    };
    if (t.year < 2000u || t.year > 2099u || !os9_calendar_valid(&t)) {
        g_clock.errors++;
        return false;
    }
    g_clock.reads++;
    *secs = (uint32_t)os9_calendar_to_secs(&t);
    return true;
}
#endif

static bool read_shell_time(uint32_t *local_secs, int *offset_min) {
#ifdef PICOCALC_SHELL_HAS_TIME
    int64_t utc_ms = 0;
    int     tz_min = 0;
    if (!picocalc_shell_time(&utc_ms, &tz_min)) {
        return false;
    }
    if (!os9_calendar_unix_ms_to_y2k_local(utc_ms, tz_min, local_secs)) {
        return false;
    }
    if (offset_min != NULL) {
        *offset_min = tz_min;
    }
    return true;
#else
    (void)local_secs;
    (void)offset_min;
    return false;
#endif
}

static void publish(uint64_t now) {
    uint32_t secs = s_base + (uint32_t)((now - s_base_us) / 1000000u);
    g_clock.pub_seq++;
    __dmb();
    g_clock.secs   = secs;
    g_clock.pub_us = now;
    __dmb();
    g_clock.pub_seq++;
}

uint32_t rtc_now_secs(void) {
    uint32_t secs   = 0u;
    uint64_t pub_us = 0u;
    for (;;) {
        uint32_t s1 = g_clock.pub_seq;
        if ((s1 & 1u) != 0u) continue;
        __dmb();
        secs   = g_clock.secs;
        pub_us = g_clock.pub_us;
        __dmb();
        if (g_clock.pub_seq == s1) break;
    }
    if (secs == 0u) return 0u;
    uint64_t now = time_us_64();
    if (now > pub_us) {
        secs += (uint32_t)((now - pub_us) / 1000000u);
    }
    return secs;
}

#if PICO_OS9_DS3231
static uint32_t apply_tz_utc_to_local(uint32_t utc_y2k_secs, int16_t tz_min) {
    int64_t loc = (int64_t)utc_y2k_secs + ((int64_t)tz_min * 60LL);
    if (loc < 0) return 0u;
    if (loc > (int64_t)UINT32_MAX) return UINT32_MAX;
    return (uint32_t)loc;
}
#endif

rtc_source_t rtc_init(int16_t fallback_tz_min) {
    if (fallback_tz_min < -840 || fallback_tz_min > 840) {
        fallback_tz_min = 0;
    }
    s_base                = 0u;
    s_base_us             = time_us_64();
    g_clock.source        = RTC_NONE;
    g_clock.tz_offset_min = fallback_tz_min; /* Preserve fallback even if first DS3231 read fails (L2). */

#if PICO_OS9_DS3231
    s_next_us = s_base_us + RTC_EVERY_US;
    i2c_init(RTC_I2C, RTC_HZ);
    gpio_set_function(RTC_PIN_SDA, GPIO_FUNC_I2C);
    gpio_set_function(RTC_PIN_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(RTC_PIN_SDA);
    gpio_pull_up(RTC_PIN_SCL);
#endif

    /* 1. Prefer picocalc-shell time (RP2350 AON timer + POWMAN TZ offset). */
    uint32_t secs = 0u;
    int      tz_min = 0;
    if (read_shell_time(&secs, &tz_min)) {
        s_base                = secs;
        s_base_us             = time_us_64();
        g_clock.tz_offset_min = (int16_t)tz_min;
        g_clock.source        = RTC_SHELL;
        g_clock.reads++;
    }
#if PICO_OS9_DS3231
    /* 2. Fall back to DS3231 UTC RTC on i2c0, applying os9.ini tz_offset. */
    else if (read_ds3231(&secs)) {
        g_clock.tz_offset_min = fallback_tz_min;
        s_base                = apply_tz_utc_to_local(secs, fallback_tz_min);
        s_base_us             = time_us_64();
        g_clock.source        = RTC_DS3231;
    }
#endif
    publish(time_us_64());
    return g_clock.source;
}

void rtc_poll(void) {
    uint64_t now = time_us_64();
    if (g_clock.source == RTC_SHELL) {
        uint32_t secs = 0u;
        int      tz_min = 0;
        if (read_shell_time(&secs, &tz_min)) {
            s_base                = secs;
            s_base_us             = time_us_64();
            g_clock.tz_offset_min = (int16_t)tz_min;
            now                   = s_base_us;
        }
    }
#if PICO_OS9_DS3231
    else if (g_clock.source == RTC_DS3231 && now >= s_next_us) {
        s_next_us = now + RTC_EVERY_US;
        uint32_t utc_secs;
        if (read_ds3231(&utc_secs)) {
            s_base    = apply_tz_utc_to_local(utc_secs, g_clock.tz_offset_min);
            s_base_us = time_us_64();
            now       = s_base_us;
        }
    }
#endif
    publish(now);
}

void rtc_request_set_secs(uint32_t secs) {
    s_set_secs = secs;
    __dmb();
    s_set_req_seq++;
}

bool rtc_core1_service_set(void) {
    uint32_t req = s_set_req_seq;
    if (req == s_set_done_seq) {
        return false;
    }
    __dmb();
    uint32_t secs = s_set_secs;
    s_set_done_seq = req;

    uint64_t now = time_us_64();
    s_base       = secs;
    s_base_us    = now;
    publish(now);

    if (g_clock.source == RTC_SHELL) {
        int64_t utc_ms = os9_calendar_y2k_local_to_unix_ms(secs, (int)g_clock.tz_offset_min);
#ifdef PICOCALC_SHELL_HAS_TIME
        if (utc_ms >= 0) {
            picocalc_shell_set_time(utc_ms);
        }
#endif
#if PICO_OS9_DS3231
        int64_t utc_y2k = (utc_ms / 1000LL) - OS9_UNIX_TO_Y2K_SECS;
        if (utc_y2k >= 0 && utc_y2k <= (int64_t)UINT32_MAX) {
            (void)write_ds3231((uint32_t)utc_y2k);
        }
#endif
        return true;
    }

#if PICO_OS9_DS3231
    {
        /* Keep DS3231 in UTC using active tz_offset_min (0 if unset). */
        int64_t utc_y2k = (int64_t)secs - ((int64_t)g_clock.tz_offset_min * 60LL);
        if (utc_y2k >= 0 && utc_y2k <= (int64_t)UINT32_MAX &&
            write_ds3231((uint32_t)utc_y2k)) {
            g_clock.source = RTC_DS3231;
            s_next_us = now + RTC_EVERY_US;
            return true;
        }
    }
#endif
    /* Fall back to software clock so rtc_poll() does not revert setime (L2). */
    g_clock.source = RTC_SOFT;
    return true;
}

DWORD get_fattime(void) {
    if (g_clock.source == RTC_NONE) return RTC_FAT_UNSET;
    uint32_t secs = s_base + (uint32_t)((time_us_64() - s_base_us) / 1000000u);
    os9_calendar_t t;
    os9_calendar_from_secs((int64_t)secs, &t);
    if (t.year < 1980u) return RTC_FAT_UNSET;
    return ((DWORD)(t.year - 1980u) << 25) | ((DWORD)t.month << 21) |
           ((DWORD)t.day << 16) | ((DWORD)t.hour << 11) |
           ((DWORD)t.minute << 5) | (DWORD)(t.second / 2u);
}
