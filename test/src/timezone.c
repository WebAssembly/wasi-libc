
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int check_utc_default(const char *description)
{
    time_t instant = 0;
    struct tm local;
    char formatted[64] = { 0 };

    if (localtime_r(&instant, &local) == NULL) {
        fprintf(stderr, "%s: localtime_r failed\n", description);
        return 1;
    }

    if (local.tm_year != 70 ||
        local.tm_mon != 0 ||
        local.tm_mday != 1 ||
        local.tm_hour != 0 ||
        local.tm_min != 0 ||
        local.tm_isdst != 0 ||
        (long)local.tm_gmtoff != 0) {
        fprintf(stderr,
            "%s: expected UTC, got %04d-%02d-%02d %02d:%02d "
            "offset=%ld DST=%d\n",
            description,
            local.tm_year + 1900,
            local.tm_mon + 1,
            local.tm_mday,
            local.tm_hour,
            local.tm_min,
            (long)local.tm_gmtoff,
            local.tm_isdst);
        return 1;
    }

    if (tzname[0] == NULL ||
        tzname[1] == NULL ||
        strcmp(tzname[0], "UTC") != 0 ||
        strcmp(tzname[1], "UTC") != 0 ||
        timezone != 0 ||
        daylight != 0) {
        fprintf(stderr,
            "%s: incorrect public UTC timezone state\n",
            description);
        return 1;
    }

    if (strftime(formatted, sizeof formatted, "%z %Z", &local) == 0 ||
        strcmp(formatted, "+0000 UTC") != 0) {
        fprintf(stderr,
            "%s: incorrect timezone formatting: '%s'\n",
            description, formatted);
        return 1;
    }

    struct tm roundtrip = local;
    if (mktime(&roundtrip) != instant) {
        fprintf(stderr, "%s: mktime roundtrip failed\n", description);
        return 1;
    }

    return 0;
}

static int check_invalid_timezone(const char *tz)
{
    if (setenv("TZ", tz, 1) != 0) {
        perror("setenv");
        return 1;
    }

    tzset();

    if (check_utc_default(tz))
        return 1;

    if (timezone != 0 || daylight != 0 ||
        tzname[0] == NULL || strcmp(tzname[0], "UTC") != 0) {
        fprintf(stderr,
            "Invalid TZ did not fall back to UTC: %s\n", tz);
        return 1;
    }

    return 0;
}

static int check_timezone(
    const char *tz,
    int year,
    int month,
    int day,
    int hour,
    int minute,
    long offset,
    const char *formatted_offset,
    const char *expected_name
) {
    if (setenv("TZ", tz, 1) != 0) {
        perror("setenv");
        return 1;
    }

    tzset();

    if (tzname[0] == NULL ||
	tzname[1] == NULL ||
	strcmp(tzname[0], expected_name) != 0 ||
	strcmp(tzname[1], expected_name) != 0 ||
	timezone != -offset ||
	daylight != 0) {
	fprintf(stderr,
		"Wrong public timezone state for TZ=%s: "
		"tzname={%s,%s}, timezone=%ld, daylight=%d\n",
		tz,
		tzname[0] ? tzname[0] : "(null)",
		tzname[1] ? tzname[1] : "(null)",
		timezone, daylight);
	return 1;
    }

    time_t instant = 0;
    struct tm local;

    if (localtime_r(&instant, &local) == NULL) {
        fprintf(stderr, "localtime_r failed for TZ=%s\n", tz);
        return 1;
    }

    if (local.tm_year != year - 1900 ||
        local.tm_mon != month - 1 ||
        local.tm_mday != day ||
        local.tm_hour != hour ||
        local.tm_min != minute ||
        local.tm_isdst != 0) {
        fprintf(stderr,
            "Wrong local time for TZ=%s: "
            "%04d-%02d-%02d %02d:%02d DST=%d\n",
            tz,
            local.tm_year + 1900,
            local.tm_mon + 1,
            local.tm_mday,
            local.tm_hour,
            local.tm_min,
            local.tm_isdst);
        return 1;
    }

    if ((long)local.tm_gmtoff != offset) {
        fprintf(stderr,
            "Wrong UTC offset for TZ=%s: got %ld, expected %ld\n",
            tz, (long)local.tm_gmtoff, offset);
        return 1;
    }

    char formatted[64] = { 0 };

    if (strftime(formatted, sizeof formatted, "%z %Z", &local) == 0) {
        fprintf(stderr, "strftime failed for TZ=%s\n", tz);
        return 1;
    }

    char expected[32];
    snprintf(expected, sizeof expected, "%s %s", formatted_offset, expected_name);

    if (strcmp(formatted, expected) != 0) {
        fprintf(stderr,
            "Wrong strftime result for TZ=%s: got '%s', expected '%s'\n",
            tz, formatted, expected);
        return 1;
    }

    struct tm roundtrip = local;
    time_t converted = mktime(&roundtrip);

    if (converted != instant) {
        fprintf(stderr,
            "mktime roundtrip failed for TZ=%s: got %lld, expected 0\n",
            tz, (long long)converted);
        return 1;
    }

    return 0;
}


static int check_dst_instant(
    time_t instant,
    int year,
    int month,
    int day,
    int hour,
    int minute,
    int second,
    int isdst,
    long offset,
    const char *expected_format
) {
    struct tm local;
    char formatted[64] = { 0 };

    if (localtime_r(&instant, &local) == NULL) {
        fprintf(stderr, "localtime_r failed at %lld\n",
                (long long)instant);
        return 1;
    }

    if (local.tm_year != year - 1900 ||
        local.tm_mon != month - 1 ||
        local.tm_mday != day ||
        local.tm_hour != hour ||
        local.tm_min != minute ||
        local.tm_sec != second ||
        local.tm_isdst != isdst ||
        (long)local.tm_gmtoff != offset) {
        fprintf(stderr,
            "DST transition mismatch at %lld: "
            "%04d-%02d-%02d %02d:%02d:%02d "
            "DST=%d offset=%ld\n",
            (long long)instant,
            local.tm_year + 1900,
            local.tm_mon + 1,
            local.tm_mday,
            local.tm_hour,
            local.tm_min,
            local.tm_sec,
            local.tm_isdst,
            (long)local.tm_gmtoff);
        return 1;
    }

    if (strftime(formatted, sizeof formatted,
                 "%z %Z", &local) == 0 ||
        strcmp(formatted, expected_format) != 0) {
        fprintf(stderr,
            "Wrong DST formatting: got '%s', expected '%s'\n",
            formatted, expected_format);
        return 1;
    }

    struct tm roundtrip = local;

    if (mktime(&roundtrip) != instant) {
        fprintf(stderr,
            "DST mktime roundtrip failed at %lld\n",
            (long long)instant);
        return 1;
    }

    return 0;
}


static int check_public_timezone_interfaces(void)
{
    struct tm parsed;
    char *end;

    if (tzname[0] == NULL ||
        tzname[1] == NULL ||
        strcmp(tzname[0], "EST") != 0 ||
        strcmp(tzname[1], "EDT") != 0 ||
        timezone != 18000 ||
        daylight != 1) {
        fprintf(stderr,
            "Incorrect public timezone variables: "
            "tzname={%s,%s}, timezone=%ld, daylight=%d\n",
            tzname[0] ? tzname[0] : "(null)",
            tzname[1] ? tzname[1] : "(null)",
            timezone, daylight);
        return 1;
    }

    memset(&parsed, 0, sizeof parsed);
    parsed.tm_isdst = -1;

    end = strptime("EST", "%Z", &parsed);

    if (end == NULL || *end != '\0' || parsed.tm_isdst != 0) {
        fprintf(stderr, "strptime failed to recognise EST\n");
        return 1;
    }

    memset(&parsed, 0, sizeof parsed);
    parsed.tm_isdst = -1;

    end = strptime("EDT", "%Z", &parsed);

    if (end == NULL || *end != '\0' || parsed.tm_isdst != 1) {
        fprintf(stderr, "strptime failed to recognise EDT\n");
        return 1;
    }

    return 0;
}


int main(void)
{
    if (check_timezone(
            "UTC", 1970, 1, 1, 0, 0, 0, "+0000", "UTC"))
        return 1;

    if (check_timezone(
            "UTC-5:30", 1970, 1, 1, 5, 30, 19800, "+0530", "UTC"))
        return 1;

    if (check_timezone(
            "UTC-5:3", 1970, 1, 1, 5, 3, 18180, "+0503", "UTC"))
        return 1;

    if (check_timezone(
            "UTC+4", 1969, 12, 31, 20, 0, -14400, "-0400", "UTC"))
        return 1;

    /*
     * POSIX quoted timezone abbreviation.
     * <+05> is the abbreviation; -5 means five hours east of UTC.
     */
    if (check_timezone(
            "<+05>-5", 1970, 1, 1, 5, 0, 18000, "+0500", "+05"))
        return 1;


    /* Changing TZ must reconfigure the timezone. */
    if (check_timezone(
            "UTC-5:30", 1970, 1, 1, 5, 30, 19800, "+0530", "UTC"))
        return 1;

    /*
     * US Eastern timezone:
     * Standard UTC-05:00
     * Daylight UTC-04:00
     *
     * Second Sunday in March, 02:00:
     * clocks advance from 01:59:59 to 03:00:00.
     *
     * First Sunday in November, 02:00:
     * clocks return from 01:59:59 to 01:00:00.
     */
    if (setenv(
            "TZ",
            "EST5EDT,M3.2.0/2,M11.1.0/2",
            1) != 0) {
        perror("setenv");
        return 1;
    }

    tzset();

    if (check_public_timezone_interfaces())
        return 1;

    /* Immediately before spring transition. */
    if (check_dst_instant(
            1710053999,
            2024, 3, 10, 1, 59, 59,
            0, -18000, "-0500 EST"))
        return 1;

    /* Immediately after spring transition. */
    if (check_dst_instant(
            1710054000,
            2024, 3, 10, 3, 0, 0,
            1, -14400, "-0400 EDT"))
        return 1;

    /* Immediately before autumn transition. */
    if (check_dst_instant(
            1730613599,
            2024, 11, 3, 1, 59, 59,
            1, -14400, "-0400 EDT"))
        return 1;

    /* Immediately after autumn transition. */
    if (check_dst_instant(
            1730613600,
            2024, 11, 3, 1, 0, 0,
            0, -18000, "-0500 EST"))
        return 1;


    /*
     * POSIX extended transition times:
     *
     * Start: -2 hours means 22:00 on the preceding day.
     * End:   26 hours means 02:00 on the following day.
     */
    if (setenv(
            "TZ",
            "EST5EDT,M3.2.0/-2,M11.1.0/26",
            1) != 0) {
        perror("setenv");
        return 1;
    }

    tzset();

    /* Immediately before the early spring transition. */
    if (check_dst_instant(
            1710039599,
            2024, 3, 9, 21, 59, 59,
            0, -18000, "-0500 EST"))
        return 1;

    /* Immediately after the early spring transition. */
    if (check_dst_instant(
            1710039600,
            2024, 3, 9, 23, 0, 0,
            1, -14400, "-0400 EDT"))
        return 1;

    /* Immediately before the delayed autumn transition. */
    if (check_dst_instant(
            1730699999,
            2024, 11, 4, 1, 59, 59,
            1, -14400, "-0400 EDT"))
        return 1;

    /* Immediately after the delayed autumn transition. */
    if (check_dst_instant(
            1730700000,
            2024, 11, 4, 1, 0, 0,
            0, -18000, "-0500 EST"))
        return 1;


    /*
     * Extended transition times can move a transition into the
     * previous calendar year.
     *
     * The first Sunday of January 1999 is January 3:
     * -167 hours places the start at December 27, 1998, 01:00 EST.
     * -48 hours places the end at January 1, 1999, 00:00 EDT.
     */
    if (setenv(
            "TZ",
            "EST5EDT,M1.1.0/-167,M1.1.0/-48",
            1) != 0) {
        perror("setenv");
        return 1;
    }

    tzset();

    /* Immediately before the December 1998 start transition. */
    if (check_dst_instant(
            914738399,
            1998, 12, 27, 0, 59, 59,
            0, -18000, "-0500 EST"))
        return 1;

    /* Immediately after the December 1998 start transition. */
    if (check_dst_instant(
            914738400,
            1998, 12, 27, 2, 0, 0,
            1, -14400, "-0400 EDT"))
        return 1;

    /* Immediately before the January 1999 end transition. */
    if (check_dst_instant(
            915163199,
            1998, 12, 31, 23, 59, 59,
            1, -14400, "-0400 EDT"))
        return 1;

    /* Immediately after the January 1999 end transition. */
    if (check_dst_instant(
            915163200,
            1998, 12, 31, 23, 0, 0,
            0, -18000, "-0500 EST"))
        return 1;

    /*
     * Positive extended transition times can move an event into the
     * following calendar year. December 27, 1998 at 00:00 plus
     * 167 hours is January 2, 1999 at 23:00 standard time.
     */
    if (setenv(
            "TZ",
            "EST5EDT,M12.5.0/167,M3.2.0/2",
            1) != 0) {
        perror("setenv");
        return 1;
    }

    tzset();

    if (check_dst_instant(
            915335999,
            1999, 1, 2, 22, 59, 59,
            0, -18000, "-0500 EST"))
        return 1;

    if (check_dst_instant(
            915336000,
            1999, 1, 3, 0, 0, 0,
            1, -14400, "-0400 EDT"))
        return 1;

    /*
     * When DST rules are omitted, WASI uses its implementation-defined
     * default: the current U.S. transition dates.
     */
    if (setenv("TZ", "EST5EDT", 1) != 0) {
        perror("setenv");
        return 1;
    }

    tzset();

    if (check_public_timezone_interfaces())
        return 1;

    if (check_dst_instant(
            1710053999,
            2024, 3, 10, 1, 59, 59,
            0, -18000, "-0500 EST"))
        return 1;

    if (check_dst_instant(
            1710054000,
            2024, 3, 10, 3, 0, 0,
            1, -14400, "-0400 EDT"))
        return 1;

    if (check_dst_instant(
            1730613599,
            2024, 11, 3, 1, 59, 59,
            1, -14400, "-0400 EDT"))
        return 1;

    if (check_dst_instant(
            1730613600,
            2024, 11, 3, 1, 0, 0,
            0, -18000, "-0500 EST"))
        return 1;

    /*
     * M.m.w rules must also work before the Unix epoch. In 1969,
     * March 1 and November 1 were Saturdays; these rules select the
     * second Saturday in March and first Saturday in November.
     */
    if (setenv("TZ", "EST5EDT,M3.2.6/2,M11.1.6/2", 1) != 0) {
        perror("setenv");
        return 1;
    }

    tzset();

    if (check_dst_instant(
            -25808401,
            1969, 3, 8, 1, 59, 59,
            0, -18000, "-0500 EST"))
        return 1;

    if (check_dst_instant(
            -25808400,
            1969, 3, 8, 3, 0, 0,
            1, -14400, "-0400 EDT"))
        return 1;

    if (check_dst_instant(
            -5248801,
            1969, 11, 1, 1, 59, 59,
            1, -14400, "-0400 EDT"))
        return 1;

    if (check_dst_instant(
            -5248800,
            1969, 11, 1, 1, 0, 0,
            0, -18000, "-0500 EST"))
        return 1;

    /*
     * Invalid POSIX TZ specifications must fall back to UTC.
     */
    static const char *invalid_timezones[] = {
        "AB0",                              /* Short standard name */
        "EST",                              /* Missing standard offset */
        "EST25",                            /* Invalid offset hour */
        "EST5:60",                          /* Invalid offset minute */
        "EST5:",                             /* Missing offset minute */
        "EST5ED",                           /* Short DST name */
        "EST5<EDT",                          /* Missing closing bracket */
        "EST5EDT,M13.2.0,M11.1.0",          /* Invalid month */
        "EST5EDT,M3.6.0,M11.1.0",           /* Invalid week */
        "EST5EDT,M3.2.7,M11.1.0",           /* Invalid weekday */
        "EST5EDT,M3.2.0",                   /* Missing end rule */
        "EST5EDT,M3.2.0,M11.1.0junk",       /* Trailing characters */
        "EST5EDT!",                          /* Trailing characters */
        "EST5EDT,M3.2.0/168,M11.1.0",       /* Transition hour too large */
        "EST5EDT,M3.2.0/2:60,M11.1.0",       /* Invalid transition minute */
        "<A B>-5",                          /* Invalid quoted abbreviation */
    };

    size_t i;

    for (i = 0;
         i < sizeof invalid_timezones / sizeof invalid_timezones[0];
         i++) {
        if (check_invalid_timezone(invalid_timezones[i]))
            return 1;
    }



    /* Unset TZ: WASI must retain its UTC default. */
    if (unsetenv("TZ") != 0) {
        perror("unsetenv");
        return 1;
    }

    tzset();

    if (check_utc_default("unset TZ"))
        return 1;

    /* Empty TZ must also select UTC. */
    if (setenv("TZ", "", 1) != 0) {
        perror("setenv");
        return 1;
    }

    tzset();

    if (check_utc_default("empty TZ"))
        return 1;

    puts("Timezone tests passed");
    return 0;
}
