#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int check_utc_default(const char *description) {
  time_t instant = 0;
  struct tm local;
  char formatted[64] = {0};

  if (localtime_r(&instant, &local) == NULL) {
    fprintf(stderr, "%s: localtime_r failed\n", description);
    return 1;
  }

  if (local.tm_year != 70 || local.tm_mon != 0 || local.tm_mday != 1 ||
      local.tm_hour != 0 || local.tm_min != 0 || local.tm_isdst != 0 ||
      (long)local.tm_gmtoff != 0) {
    fprintf(stderr,
            "%s: expected UTC, got %04d-%02d-%02d %02d:%02d "
            "offset=%ld DST=%d\n",
            description, local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
            local.tm_hour, local.tm_min, (long)local.tm_gmtoff, local.tm_isdst);
    return 1;
  }

  if (tzname[0] == NULL || tzname[1] == NULL || strcmp(tzname[0], "UTC") != 0 ||
      strcmp(tzname[1], "") != 0 || timezone != 0 || daylight != 0) {
    fprintf(stderr,
            "%s: incorrect public UTC timezone state: "
            "tzname={%s,%s}, timezone=%ld, daylight=%d\n",
            description, tzname[0] ? tzname[0] : "(null)",
            tzname[1] ? tzname[1] : "(null)", timezone, daylight);
    return 1;
  }

  if (strftime(formatted, sizeof formatted, "%z %Z", &local) == 0 ||
      strcmp(formatted, "+0000 UTC") != 0) {
    fprintf(stderr, "%s: incorrect timezone formatting: '%s'\n", description,
            formatted);
    return 1;
  }

  struct tm roundtrip = local;
  if (mktime(&roundtrip) != instant) {
    fprintf(stderr, "%s: mktime roundtrip failed\n", description);
    return 1;
  }

  return 0;
}

static int check_fallback_to_utc(const char *tz) {
  if (setenv("TZ", tz, 1) != 0) {
    perror("setenv");
    return 1;
  }

  tzset();
  return check_utc_default(tz);
}

static int check_fixed_timezone(const char *tz, int year, int month, int day,
                                int hour, int minute, long offset,
                                const char *formatted_offset,
                                const char *expected_name) {
  if (setenv("TZ", tz, 1) != 0) {
    perror("setenv");
    return 1;
  }

  tzset();

  if (tzname[0] == NULL || tzname[1] == NULL ||
      strcmp(tzname[0], expected_name) != 0 || strcmp(tzname[1], "") != 0 ||
      timezone != -offset || daylight != 0) {
    fprintf(stderr,
            "Wrong public timezone state for TZ=%s: "
            "tzname={%s,%s}, timezone=%ld, daylight=%d\n",
            tz, tzname[0] ? tzname[0] : "(null)",
            tzname[1] ? tzname[1] : "(null)", timezone, daylight);
    return 1;
  }

  time_t instant = 0;
  struct tm local;

  if (localtime_r(&instant, &local) == NULL) {
    fprintf(stderr, "localtime_r failed for TZ=%s\n", tz);
    return 1;
  }

  if (local.tm_year != year - 1900 || local.tm_mon != month - 1 ||
      local.tm_mday != day || local.tm_hour != hour || local.tm_min != minute ||
      local.tm_isdst != 0 || (long)local.tm_gmtoff != offset) {
    fprintf(stderr,
            "Wrong local time for TZ=%s: "
            "%04d-%02d-%02d %02d:%02d offset=%ld DST=%d\n",
            tz, local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
            local.tm_hour, local.tm_min, (long)local.tm_gmtoff, local.tm_isdst);
    return 1;
  }

  char formatted[64] = {0};
  if (strftime(formatted, sizeof formatted, "%z %Z", &local) == 0) {
    fprintf(stderr, "strftime failed for TZ=%s\n", tz);
    return 1;
  }

  char expected[32];
  snprintf(expected, sizeof expected, "%s %s", formatted_offset, expected_name);
  if (strcmp(formatted, expected) != 0) {
    fprintf(stderr,
            "Wrong strftime result for TZ=%s: got '%s', expected '%s'\n", tz,
            formatted, expected);
    return 1;
  }

  struct tm roundtrip = local;
  time_t converted = mktime(&roundtrip);
  if (converted != instant) {
    fprintf(stderr, "mktime roundtrip failed for TZ=%s: got %lld, expected 0\n",
            tz, (long long)converted);
    return 1;
  }

  return 0;
}

static int check_dst_instant(time_t instant, int year, int month, int day,
                             int hour, int minute, int second, int isdst,
                             long offset, const char *expected_format) {
  struct tm local;
  char formatted[64] = {0};

  if (localtime_r(&instant, &local) == NULL) {
    fprintf(stderr, "localtime_r failed at %lld\n", (long long)instant);
    return 1;
  }

  if (local.tm_year != year - 1900 || local.tm_mon != month - 1 ||
      local.tm_mday != day || local.tm_hour != hour || local.tm_min != minute ||
      local.tm_sec != second || local.tm_isdst != isdst ||
      (long)local.tm_gmtoff != offset) {
    fprintf(stderr,
            "DST transition mismatch at %lld: "
            "%04d-%02d-%02d %02d:%02d:%02d DST=%d offset=%ld\n",
            (long long)instant, local.tm_year + 1900, local.tm_mon + 1,
            local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec,
            local.tm_isdst, (long)local.tm_gmtoff);
    return 1;
  }

  if (strftime(formatted, sizeof formatted, "%z %Z", &local) == 0 ||
      strcmp(formatted, expected_format) != 0) {
    fprintf(stderr, "Wrong DST formatting: got '%s', expected '%s'\n",
            formatted, expected_format);
    return 1;
  }

  struct tm roundtrip = local;
  if (mktime(&roundtrip) != instant) {
    fprintf(stderr, "DST mktime roundtrip failed at %lld\n",
            (long long)instant);
    return 1;
  }

  return 0;
}

static int check_public_timezone_interfaces(void) {
  struct tm parsed;
  char *end;

  if (tzname[0] == NULL || tzname[1] == NULL || strcmp(tzname[0], "EST") != 0 ||
      strcmp(tzname[1], "EDT") != 0 || timezone != 18000 || daylight != 1) {
    fprintf(stderr,
            "Incorrect public timezone variables: "
            "tzname={%s,%s}, timezone=%ld, daylight=%d\n",
            tzname[0] ? tzname[0] : "(null)", tzname[1] ? tzname[1] : "(null)",
            timezone, daylight);
    return 1;
  }

  memset(&parsed, 0, sizeof parsed);
  parsed.tm_isdst = -1;
  end = strptime("EST", "%Z", &parsed);
  if (end == NULL || *end != '\0' || parsed.tm_isdst != 0) {
    fprintf(stderr, "strptime failed to recognize EST\n");
    return 1;
  }

  memset(&parsed, 0, sizeof parsed);
  parsed.tm_isdst = -1;
  end = strptime("EDT", "%Z", &parsed);
  if (end == NULL || *end != '\0' || parsed.tm_isdst != 1) {
    fprintf(stderr, "strptime failed to recognize EDT\n");
    return 1;
  }

  return 0;
}

int main(void) {
  /* Fixed-offset POSIX TZ strings. */
  if (check_fixed_timezone("UTC", 1970, 1, 1, 0, 0, 0, "+0000", "UTC"))
    return 1;
  if (check_fixed_timezone("GMT", 1970, 1, 1, 0, 0, 0, "+0000", "GMT"))
    return 1;
  if (check_fixed_timezone("UTC-5:30", 1970, 1, 1, 5, 30, 19800, "+0530",
                           "UTC"))
    return 1;
  if (check_fixed_timezone("UTC+4", 1969, 12, 31, 20, 0, -14400, "-0400",
                           "UTC"))
    return 1;
  if (check_fixed_timezone("<+0530>-5:30", 1970, 1, 1, 5, 30, 19800, "+0530",
                           "+0530"))
    return 1;

  /* Northern-hemisphere DST (long TZ string also exercises old_tz growth). */
  if (setenv("TZ", "EST5EDT,M3.2.0/02:00:00,M11.1.0/02:00:00", 1) != 0) {
    perror("setenv");
    return 1;
  }
  tzset();

  if (check_public_timezone_interfaces())
    return 1;

  if (check_dst_instant(1710053999, 2024, 3, 10, 1, 59, 59, 0, -18000,
                        "-0500 EST"))
    return 1;
  if (check_dst_instant(1710054000, 2024, 3, 10, 3, 0, 0, 1, -14400,
                        "-0400 EDT"))
    return 1;
  if (check_dst_instant(1730613599, 2024, 11, 3, 1, 59, 59, 1, -14400,
                        "-0400 EDT"))
    return 1;
  if (check_dst_instant(1730613600, 2024, 11, 3, 1, 0, 0, 0, -18000,
                        "-0500 EST"))
    return 1;

  /* Southern-hemisphere DST. */
  if (setenv("TZ", "AEST-10AEDT,M10.1.0/2,M4.1.0/3", 1) != 0) {
    perror("setenv");
    return 1;
  }
  tzset();

  if (tzname[0] == NULL || tzname[1] == NULL ||
      strcmp(tzname[0], "AEST") != 0 || strcmp(tzname[1], "AEDT") != 0 ||
      timezone != -36000 || daylight != 1) {
    fprintf(stderr, "Incorrect southern-hemisphere timezone state\n");
    return 1;
  }
  if (check_dst_instant(1712419199, 2024, 4, 7, 2, 59, 59, 1, 39600,
                        "+1100 AEDT"))
    return 1;
  if (check_dst_instant(1712419200, 2024, 4, 7, 2, 0, 0, 0, 36000,
                        "+1000 AEST"))
    return 1;
  if (check_dst_instant(1728143999, 2024, 10, 6, 1, 59, 59, 0, 36000,
                        "+1000 AEST"))
    return 1;
  if (check_dst_instant(1728144000, 2024, 10, 6, 3, 0, 0, 1, 39600,
                        "+1100 AEDT"))
    return 1;

  /* Extended transition times within the same calendar year. */
  if (setenv("TZ", "EST5EDT,M3.2.0/-2,M11.1.0/26", 1) != 0) {
    perror("setenv");
    return 1;
  }
  tzset();

  if (check_dst_instant(1710039599, 2024, 3, 9, 21, 59, 59, 0, -18000,
                        "-0500 EST"))
    return 1;
  if (check_dst_instant(1710039600, 2024, 3, 9, 23, 0, 0, 1, -14400,
                        "-0400 EDT"))
    return 1;
  if (check_dst_instant(1730699999, 2024, 11, 4, 1, 59, 59, 1, -14400,
                        "-0400 EDT"))
    return 1;
  if (check_dst_instant(1730700000, 2024, 11, 4, 1, 0, 0, 0, -18000,
                        "-0500 EST"))
    return 1;

  /* Non-POSIX / TZif names skip filesystem probes and fall back to UTC. */
  static const char *fallback_timezones[] = {
      "Asia/Kolkata",
      "/etc/localtime",
      ":America/New_York",
      "EST",
  };
  for (size_t i = 0;
       i < sizeof fallback_timezones / sizeof fallback_timezones[0]; i++) {
    if (check_fallback_to_utc(fallback_timezones[i]))
      return 1;
  }

  /* Unset TZ retains the UTC default. */
  if (unsetenv("TZ") != 0) {
    perror("unsetenv");
    return 1;
  }
  tzset();
  if (check_utc_default("unset TZ"))
    return 1;

  /* Empty TZ also selects UTC. */
  if (setenv("TZ", "", 1) != 0) {
    perror("setenv");
    return 1;
  }
  tzset();
  if (check_utc_default("empty TZ"))
    return 1;

  /* strftime("%Z") preserves caller-supplied tm_zone. */
  struct tm custom = {
      .tm_year = 124,
      .tm_mon = 0,
      .tm_mday = 1,
      .tm_isdst = 0,
      .tm_zone = "CUSTOM",
  };
  char buf[32] = {0};
  if (strftime(buf, sizeof buf, "%Z", &custom) == 0 ||
      strcmp(buf, "CUSTOM") != 0) {
    fprintf(stderr, "strftime %%Z did not preserve custom tm_zone: '%s'\n",
            buf);
    return 1;
  }

  puts("Timezone tests passed");
  return 0;
}
