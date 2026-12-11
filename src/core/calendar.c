/* calendar.c — Howard Hinnant's civil-date algorithm (carried from pico-coco3). */

#include "calendar.h"

#include <stddef.h>

static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2u;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m > 2u ? (int64_t)m - 3 : (int64_t)m + 9) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 730425;   /* 0000-03-01 to 2000-01-01 */
}

int64_t os9_calendar_to_secs(const os9_calendar_t *t) {
    return days_from_civil(t->year, t->month, t->day) * 86400 +
           (int64_t)t->hour * 3600 + (int64_t)t->minute * 60 + (int64_t)t->second;
}

void os9_calendar_from_secs(int64_t secs, os9_calendar_t *t) {
    int64_t days = secs >= 0 ? secs / 86400 : -((-secs + 86399) / 86400);
    int64_t rem  = secs - days * 86400;
    int64_t z    = days + 730425;
    int64_t era  = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe  = z - era * 146097;
    int64_t yoe  = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy  = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp   = (5 * doy + 2) / 153;
    int64_t d    = doy - (153 * mp + 2) / 5 + 1;
    int64_t m    = mp < 10 ? mp + 3 : mp - 9;
    t->year   = (uint16_t)(yoe + era * 400 + (m <= 2));
    t->month  = (uint8_t)m;
    t->day    = (uint8_t)d;
    t->hour   = (uint8_t)(rem / 3600);
    t->minute = (uint8_t)((rem / 60) % 60);
    t->second = (uint8_t)(rem % 60);
}

bool os9_calendar_valid(const os9_calendar_t *t) {
    static const uint8_t k_days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (t->month < 1u || t->month > 12u || t->hour > 23u || t->minute > 59u || t->second > 59u)
        return false;
    unsigned y = t->year;
    bool leap = (y % 4u == 0u && y % 100u != 0u) || (y % 400u == 0u);
    unsigned last = k_days[t->month - 1u] + ((t->month == 2u && leap) ? 1u : 0u);
    return t->day >= 1u && t->day <= last;
}

bool os9_calendar_unix_ms_to_y2k_local(int64_t utc_ms, int offset_min,
                                       uint32_t *out_y2k_secs) {
    if (out_y2k_secs == NULL || utc_ms < 0 ||
        offset_min < -840 || offset_min > 840) {
        return false;
    }
    int64_t local_y2k = (utc_ms / 1000LL) + ((int64_t)offset_min * 60LL) -
                        OS9_UNIX_TO_Y2K_SECS;
    if (local_y2k < 0 || local_y2k > (int64_t)UINT32_MAX) {
        return false;
    }
    *out_y2k_secs = (uint32_t)local_y2k;
    return true;
}

int64_t os9_calendar_y2k_local_to_unix_ms(uint32_t local_y2k_secs,
                                          int offset_min) {
    int64_t utc_secs = (int64_t)local_y2k_secs + OS9_UNIX_TO_Y2K_SECS -
                       ((int64_t)offset_min * 60LL);
    return utc_secs * 1000LL;
}
