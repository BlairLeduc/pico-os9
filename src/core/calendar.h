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

/* Seconds from 2000-01-01 00:00:00 (negative before 2000) and back. */
int64_t os9_calendar_to_secs(const os9_calendar_t *t);
void    os9_calendar_from_secs(int64_t secs, os9_calendar_t *t);

/* True if the calendar date and time exist (including leap years). */
bool    os9_calendar_valid(const os9_calendar_t *t);

#endif /* PICO_OS9_CALENDAR_H */
