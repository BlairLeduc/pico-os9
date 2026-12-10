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

    TEST_DONE();
}
