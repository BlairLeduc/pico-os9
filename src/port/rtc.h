/* rtc.h — DS3231 RTC on i2c0 (GP4/GP5, addr 0x68) and FatFs get_fattime().
 *
 * Enabled whenever PICO_OS9_DS3231=1 (default; disabled when UART1 debug log
 * claims GP4/GP5). Owned by Core 1.
 */
#ifndef PICO_OS9_RTC_H
#define PICO_OS9_RTC_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    RTC_NONE   = 0,
    RTC_DS3231 = 1,
    RTC_SOFT   = 2,
    RTC_SHELL  = 3, /* picocalc-shell AON timer + POWMAN TZ offset */
} rtc_source_t;

typedef struct {
    volatile uint32_t     secs;          /* local seconds since 2000-01-01 00:00:00 */
    volatile uint64_t     pub_us;        /* time_us_64() when `secs` was published  */
    volatile uint32_t     pub_seq;       /* seqlock: even = stable, odd = updating  */
    volatile int16_t      tz_offset_min; /* signed minutes from UTC                 */
    volatile rtc_source_t source;
    volatile uint32_t     reads;
    volatile uint32_t     writes;
    volatile uint32_t     errors;
} host_clock_t;

extern host_clock_t g_clock;

#define RTC_FAT_UNSET ((uint32_t)(2026u - 1980u) << 25 | 1u << 21 | 1u << 16)

/* Initialize clock: prefers picocalc-shell time + TZ; falls back to DS3231
 * (applying `fallback_tz_min` minutes from UTC to convert DS3231 UTC -> local). */
rtc_source_t rtc_init(int16_t fallback_tz_min);
void         rtc_poll(void);

/* Core 0 safe read: extrapolates `g_clock.secs` forward using `time_us_64()`
 * so resync after any stall never falls behind even before `rtc_poll()` runs. */
uint32_t     rtc_now_secs(void);

/* Request DS3231/clock write from Core 0 (F$STime); serviced by Core 1. */
void         rtc_request_set_secs(uint32_t secs);
bool         rtc_core1_service_set(void);

#endif /* PICO_OS9_RTC_H */
