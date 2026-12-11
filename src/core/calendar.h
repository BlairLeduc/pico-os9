/* calendar.h — portable civil date/time conversion (seconds since 2000-01-01).
 *
 * Used by both the PicoCalc DS3231 RTC / FatFs timestamp layer and the OS-9
 * F$Time / F$STime kernel calls. Pure C11, no SDK dependencies.
 */
#ifndef PICO_OS9_CALENDAR_H
#define PICO_OS9_CALENDAR_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t year;
    uint8_t  month;   /* 1..12 */
    uint8_t  day;     /* 1..31 */
    uint8_t  hour;    /* 0..23 */
    uint8_t  minute;  /* 0..59 */
    uint8_t  second;  /* 0..59 */
} os9_calendar_t;

/* Seconds between Unix epoch (1970-01-01) and Y2K epoch (2000-01-01). */
#define OS9_UNIX_TO_Y2K_SECS  946684800LL

/* Seconds from 2000-01-01 00:00:00 (negative before 2000) and back. */
int64_t os9_calendar_to_secs(const os9_calendar_t *t);
void    os9_calendar_from_secs(int64_t secs, os9_calendar_t *t);

/* Convert UTC milliseconds since 1970-01-01 + signed timezone offset in
 * minutes (`picocalc_shell_time()`) into local seconds since 2000-01-01.
 * Returns false if out of supported range (years 2000..2136 or |offset| > 14h). */
bool    os9_calendar_unix_ms_to_y2k_local(int64_t utc_ms, int offset_min,
                                          uint32_t *out_y2k_secs);

/* Inverse: local seconds since 2000-01-01 + signed timezone offset in minutes
 * -> UTC milliseconds since 1970-01-01 (`picocalc_shell_set_time()`). */
int64_t os9_calendar_y2k_local_to_unix_ms(uint32_t local_y2k_secs,
                                          int offset_min);

/* True if the calendar date and time exist (including leap years). */
bool    os9_calendar_valid(const os9_calendar_t *t);

#endif /* PICO_OS9_CALENDAR_H */
