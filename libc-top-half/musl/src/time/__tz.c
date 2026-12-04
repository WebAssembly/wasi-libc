#include "time_impl.h"
#include <stdint.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#ifdef __wasilibc_unmodified_upstream // timezone data
#include <sys/mman.h>
#endif
#include <ctype.h>
#include "libc.h"
#include "lock.h"
#include "fork_impl.h"

#define malloc __libc_malloc
#define calloc undef
#define realloc undef
#define free undef

#ifdef __wasilibc_unmodified_upstream // timezone data
long  __timezone = 0;
int   __daylight = 0;
char *__tzname[2] = { 0, 0 };

weak_alias(__timezone, timezone);
weak_alias(__daylight, daylight);
weak_alias(__tzname, tzname);

static char std_name[TZNAME_MAX+1];
static char dst_name[TZNAME_MAX+1];
#endif

#ifdef __wasilibc_unmodified_upstream // timezone data
static int dst_off;
static int r0[5], r1[5];

static const unsigned char *zi, *trans, *index, *types, *abbrevs, *abbrevs_end;
static size_t map_size;

static char old_tz_buf[32];
static char *old_tz = old_tz_buf;
static size_t old_tz_size = sizeof old_tz_buf;

static volatile int lock[1];
volatile int *const __timezone_lockptr = lock;

static int getint(const char **p)
{
	unsigned x;
	for (x=0; **p-'0'<10U; (*p)++) x = **p-'0' + 10*x;
	return x;
}

static int getoff(const char **p)
{
	int neg = 0;
	if (**p == '-') {
		++*p;
		neg = 1;
	} else if (**p == '+') {
		++*p;
	}
	int off = 3600*getint(p);
	if (**p == ':') {
		++*p;
		off += 60*getint(p);
		if (**p == ':') {
			++*p;
			off += getint(p);
		}
	}
	return neg ? -off : off;
}

static void getrule(const char **p, int rule[5])
{
	int r = rule[0] = **p;

	if (r!='M') {
		if (r=='J') ++*p;
		else rule[0] = 0;
		rule[1] = getint(p);
	} else {
		++*p; rule[1] = getint(p);
		++*p; rule[2] = getint(p);
		++*p; rule[3] = getint(p);
	}

	if (**p=='/') {
		++*p;
		rule[4] = getoff(p);
	} else {
		rule[4] = 7200;
	}
}

static void getname(char *d, const char **p)
{
	int i;
	if (**p == '<') {
		++*p;
		for (i=0; (*p)[i] && (*p)[i]!='>'; i++)
			if (i<TZNAME_MAX) d[i] = (*p)[i];
		if ((*p)[i]) ++*p;
	} else {
		for (i=0; ((*p)[i]|32)-'a'<26U; i++)
			if (i<TZNAME_MAX) d[i] = (*p)[i];
	}
	*p += i;
	d[i<TZNAME_MAX?i:TZNAME_MAX] = 0;
}

#define VEC(...) ((const unsigned char[]){__VA_ARGS__})

static uint32_t zi_read32(const unsigned char *z)
{
	return (unsigned)z[0]<<24 | z[1]<<16 | z[2]<<8 | z[3];
}

static size_t zi_dotprod(const unsigned char *z, const unsigned char *v, size_t n)
{
	size_t y;
	uint32_t x;
	for (y=0; n; n--, z+=4, v++) {
		x = zi_read32(z);
		y += x * *v;
	}
	return y;
}

static void do_tzset()
{
	char buf[NAME_MAX+25], *pathname=buf+24;
	const char *try, *s, *p;
	const unsigned char *map = 0;
	size_t i;
	static const char search[] =
		"/usr/share/zoneinfo/\0/share/zoneinfo/\0/etc/zoneinfo/\0";

	s = getenv("TZ");
	if (!s) s = "/etc/localtime";
	if (!*s) s = __utc;

	if (old_tz && !strcmp(s, old_tz)) return;

	for (i=0; i<5; i++) r0[i] = r1[i] = 0;

	if (zi) __munmap((void *)zi, map_size);

	/* Cache the old value of TZ to check if it has changed. Avoid
	 * free so as not to pull it into static programs. Growth
	 * strategy makes it so free would have minimal benefit anyway. */
	i = strlen(s);
	if (i > PATH_MAX+1) s = __utc, i = 3;
	if (i >= old_tz_size) {
		old_tz_size *= 2;
		if (i >= old_tz_size) old_tz_size = i+1;
		if (old_tz_size > PATH_MAX+2) old_tz_size = PATH_MAX+2;
		old_tz = malloc(old_tz_size);
	}
	if (old_tz) memcpy(old_tz, s, i+1);

	int posix_form = 0;
	if (*s != ':') {
		p = s;
		char dummy_name[TZNAME_MAX+1];
		getname(dummy_name, &p);
		if (p!=s && (*p == '+' || *p == '-' || isdigit(*p)
		             || !strcmp(dummy_name, "UTC")
		             || !strcmp(dummy_name, "GMT")))
			posix_form = 1;
	}

	/* Non-suid can use an absolute tzfile pathname or a relative
	 * pathame beginning with "."; in secure mode, only the
	 * standard path will be searched. */
	if (!posix_form) {
		if (*s == ':') s++;
		if (*s == '/' || *s == '.') {
			if (!libc.secure || !strcmp(s, "/etc/localtime"))
				map = __map_file(s, &map_size);
		} else {
			size_t l = strlen(s);
			if (l <= NAME_MAX && !strchr(s, '.')) {
				memcpy(pathname, s, l+1);
				pathname[l] = 0;
				for (try=search; !map && *try; try+=l+1) {
					l = strlen(try);
					memcpy(pathname-l, try, l);
					map = __map_file(pathname-l, &map_size);
				}
			}
		}
		if (!map) s = __utc;
	}
	if (map && (map_size < 44 || memcmp(map, "TZif", 4))) {
		__munmap((void *)map, map_size);
		map = 0;
		s = __utc;
	}

	zi = map;
	if (map) {
		int scale = 2;
		if (map[4]) {
			size_t skip = zi_dotprod(zi+20, VEC(1,1,8,5,6,1), 6);
			trans = zi+skip+44+44;
			scale++;
		} else {
			trans = zi+44;
		}
		index = trans + (zi_read32(trans-12) << scale);
		types = index + zi_read32(trans-12);
		abbrevs = types + 6*zi_read32(trans-8);
		abbrevs_end = abbrevs + zi_read32(trans-4);
		if (zi[map_size-1] == '\n') {
			for (s = (const char *)zi+map_size-2; *s!='\n'; s--);
			s++;
		} else {
			const unsigned char *p;
			__tzname[0] = __tzname[1] = 0;
			__daylight = __timezone = dst_off = 0;
			for (p=types; p<abbrevs; p+=6) {
				if (!p[4] && !__tzname[0]) {
					__tzname[0] = (char *)abbrevs + p[5];
					__timezone = -zi_read32(p);
				}
				if (p[4] && !__tzname[1]) {
					__tzname[1] = (char *)abbrevs + p[5];
					dst_off = -zi_read32(p);
					__daylight = 1;
				}
			}
			if (!__tzname[0]) __tzname[0] = __tzname[1];
			if (!__tzname[0]) __tzname[0] = (char *)__utc;
			if (!__daylight) {
				__tzname[1] = __tzname[0];
				dst_off = __timezone;
			}
			return;
		}
	}

	if (!s) s = __utc;
	getname(std_name, &s);
	__tzname[0] = std_name;
	__timezone = getoff(&s);
	getname(dst_name, &s);
	__tzname[1] = dst_name;
	if (dst_name[0]) {
		__daylight = 1;
		if (*s == '+' || *s=='-' || *s-'0'<10U)
			dst_off = getoff(&s);
		else
			dst_off = __timezone - 3600;
	} else {
		__daylight = 0;
		dst_off = __timezone;
	}

	if (*s == ',') s++, getrule(&s, r0);
	if (*s == ',') s++, getrule(&s, r1);
}

/* Search zoneinfo rules to find the one that applies to the given time,
 * and determine alternate opposite-DST-status rule that may be needed. */

static size_t scan_trans(long long t, int local, size_t *alt)
{
	int scale = 3 - (trans == zi+44);
	uint64_t x;
	int off = 0;

	size_t a = 0, n = (index-trans)>>scale, m;

	if (!n) {
		if (alt) *alt = 0;
		return 0;
	}

	/* Binary search for 'most-recent rule before t'. */
	while (n > 1) {
		m = a + n/2;
		x = zi_read32(trans + (m<<scale));
		if (scale == 3) x = x<<32 | zi_read32(trans + (m<<scale) + 4);
		else x = (int32_t)x;
		if (local) off = (int32_t)zi_read32(types + 6 * index[m-1]);
		if (t - off < (int64_t)x) {
			n /= 2;
		} else {
			a = m;
			n -= n/2;
		}
	}

	/* First and last entry are special. First means to use lowest-index
	 * non-DST type. Last means to apply POSIX-style rule if available. */
	n = (index-trans)>>scale;
	if (a == n-1) return -1;
	if (a == 0) {
		x = zi_read32(trans);
		if (scale == 3) x = x<<32 | zi_read32(trans + 4);
		else x = (int32_t)x;
		/* Find the lowest non-DST type, or 0 if none. */
		size_t j = 0;
		for (size_t i=abbrevs-types; i; i-=6) {
			if (!types[i-6+4]) j = i-6;
		}
		if (local) off = (int32_t)zi_read32(types + j);
		/* If t is before first transition, use the above-found type
		 * and the index-zero (after transition) type as the alt. */
		if (t - off < (int64_t)x) {
			if (alt) *alt = index[0];
			return j/6;
		}
	}

	/* Try to find a neighboring opposite-DST-status rule. */
	if (alt) {
		if (a && types[6*index[a-1]+4] != types[6*index[a]+4])
			*alt = index[a-1];
		else if (a+1<n && types[6*index[a+1]+4] != types[6*index[a]+4])
			*alt = index[a+1];
		else
			*alt = index[a];
	}

	return index[a];
}

static int days_in_month(int m, int is_leap)
{
	if (m==2) return 28+is_leap;
	else return 30+((0xad5>>(m-1))&1);
}

/* Convert a POSIX DST rule plus year to seconds since epoch. */

static long long rule_to_secs(const int *rule, int year)
{
	int is_leap;
	long long t = __year_to_secs(year, &is_leap);
	int x, m, n, d;
	if (rule[0]!='M') {
		x = rule[1];
		if (rule[0]=='J' && (x < 60 || !is_leap)) x--;
		t += 86400 * x;
	} else {
		m = rule[1];
		n = rule[2];
		d = rule[3];
		t += __month_to_secs(m-1, is_leap);
		int wday = (int)((t + 4*86400) % (7*86400)) / 86400;
		int days = d - wday;
		if (days < 0) days += 7;
		if (n == 5 && days+28 >= days_in_month(m, is_leap)) n = 4;
		t += 86400 * (days + 7*(n-1));
	}
	t += rule[4];
	return t;
}

/* Determine the time zone in effect for a given time in seconds since the
 * epoch. It can be given in local or universal time. The results will
 * indicate whether DST is in effect at the queried time, and will give both
 * the GMT offset for the active zone/DST rule and the opposite DST. This
 * enables a caller to efficiently adjust for the case where an explicit
 * DST specification mismatches what would be in effect at the time. */

void __secs_to_zone(long long t, int local, int *isdst, long *offset, long *oppoff, const char **zonename)
{
	LOCK(lock);

	do_tzset();

	if (zi) {
		size_t alt, i = scan_trans(t, local, &alt);
		if (i != -1) {
			*isdst = types[6*i+4];
			*offset = (int32_t)zi_read32(types+6*i);
			*zonename = (const char *)abbrevs + types[6*i+5];
			if (oppoff) *oppoff = (int32_t)zi_read32(types+6*alt);
			UNLOCK(lock);
			return;
		}
	}

	if (!__daylight) goto std;

	/* FIXME: may be broken if DST changes right at year boundary?
	 * Also, this could be more efficient.*/
	long long y = t / 31556952 + 70;
	while (__year_to_secs(y, 0) > t) y--;
	while (__year_to_secs(y+1, 0) < t) y++;

	long long t0 = rule_to_secs(r0, y);
	long long t1 = rule_to_secs(r1, y);

	if (!local) {
		t0 += __timezone;
		t1 += dst_off;
	}
	if (t0 < t1) {
		if (t >= t0 && t < t1) goto dst;
		goto std;
	} else {
		if (t >= t1 && t < t0) goto std;
		goto dst;
	}
std:
	*isdst = 0;
	*offset = -__timezone;
	if (oppoff) *oppoff = -dst_off;
	*zonename = __tzname[0];
	UNLOCK(lock);
	return;
dst:
	*isdst = 1;
	*offset = -dst_off;
	if (oppoff) *oppoff = -__timezone;
	*zonename = __tzname[1];
	UNLOCK(lock);
}

static void __tzset()
{
	LOCK(lock);
	do_tzset();
	UNLOCK(lock);
}

weak_alias(__tzset, tzset);
#else
long __timezone = 0;
int __daylight = 0;
char *__tzname[2] = { 0, 0 };

weak_alias(__timezone, timezone);
weak_alias(__daylight, daylight);
weak_alias(__tzname, tzname);

static char std_name[TZNAME_MAX + 1];
static char dst_name[TZNAME_MAX + 1];

static int dst_off;
static int r0[5], r1[5];

static char old_tz_buf[32];
static char *old_tz = old_tz_buf;
static size_t old_tz_size = sizeof old_tz_buf;

/*
 * Timezone state is shared by localtime_r(), mktime(), and tzset().
 * A strong lock also protects configurations where an operation inside
 * the critical section can cause a context switch.
 */
DECLARE_STRONG_LOCK(tz_lock, static);



/*
 * Parse POSIX proleptic TZ specifications.
 *
 * The parser builds a temporary timezone state. The global timezone
 * variables are updated only after the entire specification is valid.
 */

struct tz_state {
	char std_name[TZNAME_MAX + 1];
	char dst_name[TZNAME_MAX + 1];
	long timezone;
	int daylight;
	int dst_off;
	int r0[5];
	int r1[5];
};

static int is_ascii_digit(unsigned char c)
{
	return c >= '0' && c <= '9';
}

static int is_ascii_alpha(unsigned char c)
{
	return (c >= 'A' && c <= 'Z') ||
	       (c >= 'a' && c <= 'z');
}

/*
 * Parse a decimal number containing one or more digits.
 * Leave the input pointer at the first character after the number.
 * Reject values that cannot be represented by int.
 */
static int parse_uint(const char **p, int *value)
{
	int n = 0;
	int digits = 0;

	while (is_ascii_digit((unsigned char)**p)) {
		int digit = **p - '0';

		if (n > (INT_MAX - digit) / 10)
			return 0;

		n = n * 10 + digit;
		digits++;
		(*p)++;
	}

	if (!digits)
		return 0;

	*value = n;
	return 1;
}

/*
 * Parse an offset or transition time in hh[:mm[:ss]] form.
 *
 * Standard UTC offsets use hours 0 through 24.
 * POSIX.1-2024 transition times use signed hours -167 through 167.
 *
 * The returned value is signed seconds. For UTC offsets, positive means
 * seconds west of UTC. For transition times, positive means later than
 * midnight on the specified transition date.
 */
static int parse_hms(
	const char **p,
	int max_hour,
	int allow_sign,
	int *value
)
{
	int sign = 1;
	int hour, minute = 0, second = 0;

	if (**p == '+' || **p == '-') {
		if (!allow_sign)
			return 0;

		if (**p == '-')
			sign = -1;

		(*p)++;
	}

	if (!parse_uint(p, &hour) || hour > max_hour)
		return 0;

	if (**p == ':') {
		(*p)++;

		if (!parse_uint(p, &minute) || minute > 59)
			return 0;

		if (**p == ':') {
			(*p)++;

			if (!parse_uint(p, &second) || second > 59)
				return 0;
		}
	}

	*value = sign * (hour * 3600 + minute * 60 + second);
	return 1;
}

/*
 * Parse an unquoted alphabetic or quoted POSIX timezone abbreviation.
 *
 * Quoted abbreviations may contain ASCII letters, digits, '+' and '-'.
 * The complete name is consumed, but stored names are limited to
 * Names longer than TZNAME_MAX are rejected.
 */
static int parse_name(char *dst, const char **p)
{
	const char *start;
	size_t len, copy_len;

	if (**p == '<') {
		(*p)++;
		start = *p;

		while (**p && **p != '>') {
			unsigned char c = **p;

			if (!is_ascii_alpha(c) &&
			    !is_ascii_digit(c) &&
			    c != '+' && c != '-')
				return 0;

			(*p)++;
		}

		if (**p != '>')
			return 0;

		len = *p - start;
		(*p)++;
	} else {
		start = *p;

		while (is_ascii_alpha((unsigned char)**p))
			(*p)++;

		len = *p - start;
	}

	if (len < 3 || len > TZNAME_MAX)
		return 0;

	copy_len = len;
	memcpy(dst, start, copy_len);
	dst[copy_len] = '\0';

	return 1;
}

/*
 * Parse one POSIX DST date rule:
 *
 *   Jn       1 <= n <= 365
 *   n        0 <= n <= 365
 *   Mm.n.d   1 <= m <= 12, 1 <= n <= 5, 0 <= d <= 6
 *
 * An optional /time suffix specifies the transition time.
 * The default transition time is 02:00:00.
 */
static int parse_rule(const char **p, int rule[5])
{
	int a, b, c;

	rule[4] = 7200;

	if (**p == 'J') {
		rule[0] = 'J';
		(*p)++;

		if (!parse_uint(p, &rule[1]) ||
		    rule[1] < 1 || rule[1] > 365)
			return 0;
	} else if (**p == 'M') {
		rule[0] = 'M';
		(*p)++;

		if (!parse_uint(p, &a) ||
		    a < 1 || a > 12 || **p != '.')
			return 0;

		(*p)++;

		if (!parse_uint(p, &b) ||
		    b < 1 || b > 5 || **p != '.')
			return 0;

		(*p)++;

		if (!parse_uint(p, &c) ||
		    c < 0 || c > 6)
			return 0;

		rule[1] = a;
		rule[2] = b;
		rule[3] = c;
	} else {
		rule[0] = 0;

		if (!parse_uint(p, &rule[1]) ||
		    rule[1] < 0 || rule[1] > 365)
			return 0;
	}

	if (**p == '/') {
		(*p)++;

		if (!parse_hms(p, 167, 1, &rule[4]))
			return 0;
	}

	return 1;
}

/*
 * Parse a complete POSIX TZ specification into temporary state.
 *
 * The special bare strings UTC and GMT are accepted as zero-offset
 * shorthand for compatibility with the existing WASI implementation.
 */
static int parse_posix_tz(const char *s, struct tz_state *tz)
{
	const char *p = s;
	int offset;

	memset(tz, 0, sizeof *tz);

	if (!strcmp(s, "UTC") || !strcmp(s, "GMT")) {
		memcpy(tz->std_name, s, strlen(s) + 1);
		return 1;
	}

	if (!parse_name(tz->std_name, &p))
		return 0;

	if (!parse_hms(&p, 24, 1, &offset))
		return 0;

	tz->timezone = offset;
	tz->dst_off = offset;

	/* A standard-time-only specification is complete here. */
	if (!*p)
		return 1;

	if (!parse_name(tz->dst_name, &p))
		return 0;

	tz->daylight = 1;

	/*
	 * An explicit DST offset is optional. When omitted, DST is
	 * one hour ahead of standard time.
	 */
	if (*p == '+' || *p == '-' ||
	    is_ascii_digit((unsigned char)*p)) {
		if (!parse_hms(&p, 24, 1, &tz->dst_off))
			return 0;
	} else {
		tz->dst_off = offset - 3600;
	}

	/*
	 * POSIX leaves the default DST rules implementation-defined.
	 * Use the current U.S. rules when the TZ string omits explicit
	 * transition rules. Explicit rules below override these defaults.
	 */
	tz->r0[0] = 'M';
	tz->r0[1] = 3;
	tz->r0[2] = 2;
	tz->r0[3] = 0;
	tz->r0[4] = 7200;

	tz->r1[0] = 'M';
	tz->r1[1] = 11;
	tz->r1[2] = 1;
	tz->r1[3] = 0;
	tz->r1[4] = 7200;

	if (*p == ',') {
		p++;

		if (!parse_rule(&p, tz->r0) || *p != ',')
			return 0;

		p++;

		if (!parse_rule(&p, tz->r1))
			return 0;
	}

	/* Reject every unconsumed character. */
	return *p == '\0';
}

static void set_utc_state(struct tz_state *tz)
{
	memset(tz, 0, sizeof *tz);
	memcpy(tz->std_name, "UTC", sizeof "UTC");
}

static void do_tzset(void)
{
	const char *s;
	size_t i;
	struct tz_state next;

	s = getenv("TZ");

	if (!s || !*s)
		s = __utc;

	if (old_tz && !strcmp(s, old_tz))
		return;

	/*
	 * Avoid accepting arbitrarily long environment values.
	 * Oversized values retain the established WASI UTC fallback.
	 */
	i = strlen(s);

	if (i > PATH_MAX + 1) {
		s = __utc;
		i = 3;
	}

	/*
	 * Cache the last processed TZ string. Avoid free so this does
	 * not pull deallocation into otherwise small static programs.
	 */
	if (i >= old_tz_size) {
		old_tz_size *= 2;

		if (i >= old_tz_size)
			old_tz_size = i + 1;

		if (old_tz_size > PATH_MAX + 2)
			old_tz_size = PATH_MAX + 2;

		old_tz = malloc(old_tz_size);
	}

	if (old_tz)
		memcpy(old_tz, s, i + 1);

	if (!parse_posix_tz(s, &next))
		set_utc_state(&next);

	/*
	 * Commit only after parsing has completed successfully, or
	 * after the complete UTC fallback state has been constructed.
	 */
	memcpy(std_name, next.std_name, sizeof std_name);
	memcpy(dst_name, next.dst_name, sizeof dst_name);

	__tzname[0] = std_name;
	__tzname[1] = next.daylight ? dst_name : std_name;

	__timezone = next.timezone;
	__daylight = next.daylight;
	dst_off = next.dst_off;

	memcpy(r0, next.r0, sizeof r0);
	memcpy(r1, next.r1, sizeof r1);
}



static int days_in_month(int m, int is_leap)
{
	if (m == 2)
		return 28 + is_leap;

	return 30 + ((0xad5 >> (m - 1)) & 1);
}

/* Convert a POSIX DST rule and year to seconds since the epoch. */
static long long rule_to_secs(const int *rule, int year)
{
	int is_leap;
	long long t = __year_to_secs(year, &is_leap);
	int x, m, n, d;

	if (rule[0] != 'M') {
		x = rule[1];

		if (rule[0] == 'J' && (x < 60 || !is_leap))
			x--;

		t += 86400 * x;
	} else {
		m = rule[1];
		n = rule[2];
		d = rule[3];

		t += __month_to_secs(m - 1, is_leap);

		long long weekday_seconds =
			(t + 4LL * 86400) % (7LL * 86400);
		if (weekday_seconds < 0)
			weekday_seconds += 7LL * 86400;
		int wday = weekday_seconds / 86400;
		int days = d - wday;

		if (days < 0)
			days += 7;

		if (n == 5 && days + 28 >= days_in_month(m, is_leap))
			n = 4;

		t += 86400 * (days + 7 * (n - 1));
	}

	t += rule[4];
	return t;
}

/*
 * Return the timezone applicable to t.
 *
 * The internal WASI ABI deliberately uses int * for offset because
 * WASI's struct tm stores tm_gmtoff as an int. oppoff remains a long.
 */
void __secs_to_zone(
	long long t,
	int local,
	int *isdst,
	int *offset,
	long *oppoff,
	const char **zonename
)
{
	int is_dst = 0;
	int active_offset;
	long opposite_offset;
	const char *active_name;

	STRONG_LOCK(tz_lock);

	do_tzset();

	if (__daylight) {
		long long y = t / 31556952 + 70;

		while (__year_to_secs(y, 0) > t)
			y--;

		while (__year_to_secs(y + 1, 0) < t)
			y++;

		/*
		 * Extended transition times can move events across calendar-year
		 * boundaries. Consider nearby rule-years and select the latest
		 * transition that has occurred by t.
		 *
		 * The range y-2 through y+1 accounts for transitions displaced
		 * by the rule time and, for UTC timestamps, the UTC offset.
		 */
		long long last_transition = 0;
		int have_transition = 0;

		for (int delta = -2; delta <= 1; delta++) {
			long long rule_year = y + delta;
			long long start = rule_to_secs(r0, rule_year);
			long long end = rule_to_secs(r1, rule_year);

			if (!local) {
				start += __timezone;
				end += dst_off;
			}

			if (start <= t &&
			    (!have_transition || start > last_transition)) {
				last_transition = start;
				have_transition = 1;
				is_dst = 1;
			}

			if (end <= t &&
			    (!have_transition || end >= last_transition)) {
				last_transition = end;
				have_transition = 1;
				is_dst = 0;
			}
		}
	}

	if (is_dst) {
		active_offset = (int)-dst_off;
		opposite_offset = -__timezone;
		active_name = __tzname[1];
	} else {
		active_offset = (int)-__timezone;
		opposite_offset = -dst_off;
		active_name = __tzname[0];
	}

	if (isdst)
		*isdst = is_dst;

	if (offset)
		*offset = active_offset;

	if (oppoff)
		*oppoff = opposite_offset;

	if (zonename)
		*zonename = active_name;

	STRONG_UNLOCK(tz_lock);
}

static void __tzset(void)
{
	STRONG_LOCK(tz_lock);
	do_tzset();
	STRONG_UNLOCK(tz_lock);
}

weak_alias(__tzset, tzset);
#endif

const char *__tm_to_tzname(const struct tm *tm)
{
	const void *p = tm->__tm_zone;
#ifdef __wasilibc_unmodified_upstream // timezone data
	LOCK(lock);
	do_tzset();
	if (p != __utc && p != __tzname[0] && p != __tzname[1] &&
	    (!zi || (uintptr_t)p-(uintptr_t)abbrevs >= abbrevs_end - abbrevs))
		p = "";
	UNLOCK(lock);
#else
	STRONG_LOCK(tz_lock);
	do_tzset();
	if (p != __utc && p != __tzname[0] && p != __tzname[1])
		p = "";
	STRONG_UNLOCK(tz_lock);
#endif
	return p;
}

int __tzname_to_isdst(const char *restrict *s)
{
	size_t len;
	int isdst = -1;
#ifdef __wasilibc_unmodified_upstream // timezone data
	LOCK(lock);
	if (tzname[0] && !strncmp(*s, tzname[0], len = strlen(tzname[0]))) {
		isdst = 0;
		*s += len;
	} else if (tzname[1] && !strncmp(*s, tzname[1], len = strlen(tzname[1]))) {
		isdst = 1;
		*s += len;
	} else {
		/* FIXME: is this supposed to be an error? */
		while (isalpha(**s))
			++*s;
	}
	UNLOCK(lock);
#else
	STRONG_LOCK(tz_lock);
	do_tzset();
	if (__tzname[0] &&
	    !strncmp(*s, __tzname[0], len = strlen(__tzname[0]))) {
		isdst = 0;
		*s += len;
	} else if (__tzname[1] &&
	           !strncmp(*s, __tzname[1], len = strlen(__tzname[1]))) {
		isdst = 1;
		*s += len;
	} else {
		while (isalpha((unsigned char)**s))
			++*s;
	}
	STRONG_UNLOCK(tz_lock);
#endif
	return isdst;
}
