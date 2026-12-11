/* test_calendar.c — unit tests for portable civil date/time conversion. */

#include "calendar.h"
#include "test_util.h"

int main(void) {
    os9_calendar_t t0 = { 2000, 1, 1, 0, 0, 0 };
    CHECK(os9_calendar_valid(&t0), "2000-01-01 must be valid");
    CHECK(os9_calendar_to_secs(&t0) == 0, "epoch 2000-01-01 must be 0");

    /* Leap-year checks: 2000 (div 400 -> leap), 2024 (leap), 2026 (non-leap), 2100 (non-leap). */
    os9_calendar_t leap_ok  = { 2000, 2, 29, 12, 30, 45 };
    os9_calendar_t leap_ok2 = { 2024, 2, 29, 23, 59, 59 };
    os9_calendar_t leap_bad = { 2026, 2, 29, 0, 0, 0 };
    os9_calendar_t cent_bad = { 2100, 2, 29, 0, 0, 0 };
    CHECK(os9_calendar_valid(&leap_ok), "2000-02-29 is valid");
    CHECK(os9_calendar_valid(&leap_ok2), "2024-02-29 is valid");
    CHECK(!os9_calendar_valid(&leap_bad), "2026-02-29 is invalid");
    CHECK(!os9_calendar_valid(&cent_bad), "2100-02-29 is invalid");

    /* Round-trip across pre-2000 and post-2000 dates. */
    const os9_calendar_t cases[] = {
        { 1986, 10, 15,  9, 12, 33 },
        { 1999, 12, 31, 23, 59, 59 },
        { 2000,  2, 29, 12, 34, 56 },
        { 2026, 12, 10, 15, 45,  0 },
        { 2059, 12, 31, 23, 59, 59 },
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        CHECK(os9_calendar_valid(&cases[i]), "case %u valid", i);
        int64_t secs = os9_calendar_to_secs(&cases[i]);
        os9_calendar_t out;
        os9_calendar_from_secs(secs, &out);
        CHECK(out.year == cases[i].year && out.month == cases[i].month &&
              out.day == cases[i].day && out.hour == cases[i].hour &&
              out.minute == cases[i].minute && out.second == cases[i].second,
              "round-trip mismatch on case %u: got %04u-%02u-%02u %02u:%02u:%02u",
              i, out.year, out.month, out.day, out.hour, out.minute, out.second);
    }

    /* Adjacent day difference must be exactly 86400 seconds. */
    os9_calendar_t d1 = { 2024, 2, 28, 0, 0, 0 };
    os9_calendar_t d2 = { 2024, 3,  1, 0, 0, 0 };
    CHECK(os9_calendar_to_secs(&d2) - os9_calendar_to_secs(&d1) == 2 * 86400,
          "2024 leap Feb 28 -> Mar 1 must be 2 days");

    /* picocalc-shell UTC ms + signed timezone offset -> local Y2K secs & back. */
    {
        /* 2026-12-11 20:50:30 UTC in Unix ms, with EST (-300 min) -> 15:50:30 local. */
        os9_calendar_t utc = { 2026, 12, 11, 20, 50, 30 };
        int64_t utc_ms = (os9_calendar_to_secs(&utc) + OS9_UNIX_TO_Y2K_SECS) * 1000LL + 789LL;
        uint32_t local_y2k = 0u;
        CHECK(os9_calendar_unix_ms_to_y2k_local(utc_ms, -300, &local_y2k),
              "EST conversion must succeed");
        os9_calendar_t loc;
        os9_calendar_from_secs((int64_t)local_y2k, &loc);
        CHECK(loc.year == 2026 && loc.month == 12 && loc.day == 11 &&
              loc.hour == 15 && loc.minute == 50 && loc.second == 30,
              "EST local mismatch: %04u-%02u-%02u %02u:%02u:%02u",
              loc.year, loc.month, loc.day, loc.hour, loc.minute, loc.second);
        CHECK(os9_calendar_y2k_local_to_unix_ms(local_y2k, -300) == (utc_ms / 1000LL) * 1000LL,
              "EST round-trip back to UTC ms failed");

        /* Positive half-hour offset crossing midnight & month boundary:
         * 2024-02-28 21:00:00 UTC + 05:30 (+330 min) -> 2024-02-29 02:30:00 local (leap day!). */
        os9_calendar_t utc2 = { 2024, 2, 28, 21, 0, 0 };
        int64_t utc2_ms = (os9_calendar_to_secs(&utc2) + OS9_UNIX_TO_Y2K_SECS) * 1000LL;
        CHECK(os9_calendar_unix_ms_to_y2k_local(utc2_ms, 330, &local_y2k),
              "IST leap-day rollover must succeed");
        os9_calendar_from_secs((int64_t)local_y2k, &loc);
        CHECK(loc.year == 2024 && loc.month == 2 && loc.day == 29 &&
              loc.hour == 2 && loc.minute == 30 && loc.second == 0,
              "IST local mismatch: %04u-%02u-%02u %02u:%02u:%02u",
              loc.year, loc.month, loc.day, loc.hour, loc.minute, loc.second);
        CHECK(os9_calendar_y2k_local_to_unix_ms(local_y2k, 330) == utc2_ms,
              "IST round-trip back to UTC ms failed");

        /* Negative offset crossing backwards across New Year:
         * 2026-01-01 02:00:00 UTC - 05:00 -> 2025-12-31 21:00:00 local. */
        os9_calendar_t utc3 = { 2026, 1, 1, 2, 0, 0 };
        int64_t utc3_ms = (os9_calendar_to_secs(&utc3) + OS9_UNIX_TO_Y2K_SECS) * 1000LL;
        CHECK(os9_calendar_unix_ms_to_y2k_local(utc3_ms, -300, &local_y2k),
              "New Year backward rollover must succeed");
        os9_calendar_from_secs((int64_t)local_y2k, &loc);
        CHECK(loc.year == 2025 && loc.month == 12 && loc.day == 31 &&
              loc.hour == 21 && loc.minute == 0 && loc.second == 0,
              "New Year backward local mismatch");

        /* Out-of-range offsets & pre-2000 timestamps rejected cleanly. */
        CHECK(!os9_calendar_unix_ms_to_y2k_local(utc_ms, -900, &local_y2k), "reject tz < -14h");
        CHECK(!os9_calendar_unix_ms_to_y2k_local(utc_ms,  900, &local_y2k), "reject tz > +14h");
        CHECK(!os9_calendar_unix_ms_to_y2k_local(0, 0, &local_y2k), "reject 1970 (< 2000)");
    }

    TEST_DONE();
}
