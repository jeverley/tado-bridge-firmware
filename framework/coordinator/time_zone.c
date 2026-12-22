/* Local time for schedules (framework/coordinator/time_zone.h). */
#include "coordinator/time_zone.h"

#define DAY_S 86400

/* A name: three letters or more, or anything in < >. */
static bool name(const char **s) {
    const char *p = *s;
    unsigned    n = 0;
    if (*p == '<') {
        for (p++; *p != '>'; p++, n++) {
            if (*p == 0) {
                return false;
            }
        }
        p++;
    } else {
        for (; (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'); p++) {
            n++;
        }
    }
    *s = p;
    return n >= 3u;
}

static bool number(const char **s, unsigned max, unsigned *v) {
    const char *p = *s;
    for (*v = 0; *p >= '0' && *p <= '9'; p++) {
        *v = *v * 10u + (unsigned)(*p - '0');
        if (*v > max) {
            return false;
        }
    }
    bool ok = p != *s;
    *s      = p;
    return ok;
}

/* [+-]h[:m[:s]] in seconds. */
static bool hms(const char **s, unsigned hours, int32_t *v) {
    unsigned h, m = 0, sec = 0;
    bool     neg = **s == '-';
    *s += **s == '-' || **s == '+';
    if (!number(s, hours, &h)) {
        return false;
    }
    if (**s == ':' && (++*s, !number(s, 59u, &m))) {
        return false;
    }
    if (**s == ':' && (++*s, !number(s, 59u, &sec))) {
        return false;
    }
    *v = (int32_t)(h * 3600u + m * 60u + sec);
    *v = neg ? -*v : *v;
    return true;
}

/* ,Mm.w.d[/time] */
static bool date(const char **s, struct time_zone_date *d) {
    unsigned m, w, wd;
    if (*(*s)++ != ',') {
        return false;
    }
    if (*(*s)++ != 'M' || !number(s, 12u, &m) || m == 0 || *(*s)++ != '.' || !number(s, 5u, &w)
        || w == 0 || *(*s)++ != '.' || !number(s, 6u, &wd)) {
        return false;
    }
    *d = (struct time_zone_date){
        .month = (uint8_t)m, .week = (uint8_t)w, .weekday = (uint8_t)wd, .at = 2 * 3600};
    return **s != '/' || (++*s, hms(s, 167u, &d->at));
}

bool time_zone_parse(const char *s, struct time_zone *tz) {
    int32_t west;
    size_t  n = 0;
    while (s[n] != 0) {
        if (++n >= TIME_ZONE_MAX) {
            return false;
        }
    }
    *tz = (struct time_zone){0};
    if (!name(&s) || !hms(&s, 24u, &west)) {
        return false;
    }
    tz->std = tz->dst = -west;
    if (*s == 0) {
        return true;
    }
    if (!name(&s)) {
        return false;
    }
    tz->dst = tz->std + 3600;
    if (*s != ',') {
        if (!hms(&s, 24u, &west)) {
            return false;
        }
        tz->dst = -west;
    }
    return date(&s, &tz->start) && date(&s, &tz->end) && *s == 0;
}

/* Days from 1970-01-01 to the first of a month. */
static int32_t days_to(int32_t year, unsigned month) {
    static const uint16_t before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int32_t               y          = year - 1; /* whole years, their leap days with them */
    int32_t               leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0 ? 1 : 0;
    return 365 * (year - 1970) + (y / 4 - y / 100 + y / 400) - (1969 / 4 - 1969 / 100 + 1969 / 400)
           + before[month - 1u] + (month > 2u ? leap : 0);
}

static int32_t weekday_of(int32_t days) { /* 0 Sunday; 1970-01-01 was a Thursday */
    return (days + 4) % 7;
}

/* The date's moment that year, in seconds of the clock that runs until then. */
static int64_t moment(int32_t year, const struct time_zone_date *d) {
    int32_t first = days_to(year, d->month);
    int32_t next  = d->month == 12u ? days_to(year + 1, 1) : days_to(year, d->month + 1u);
    int32_t day   = first + (d->weekday - weekday_of(first) + 7) % 7 + 7 * (d->week - 1);
    if (day >= next) {
        day -= 7; /* the fifth one there is not */
    }
    return (int64_t)day * DAY_S + d->at;
}

void time_zone_local_get(const struct time_zone *tz,
                         uint32_t                unix_s,
                         uint8_t                *day,
                         uint16_t               *minute) {
    int64_t t = unix_s, local = t + tz->std;
    if (tz->dst != tz->std) {
        int32_t days = (int32_t)(local / DAY_S), year = 1970 + days / 366;
        while (days_to(year + 1, 1) <= days) {
            year++;
        }
        int64_t start  = moment(year, &tz->start) - tz->std;
        int64_t end    = moment(year, &tz->end) - tz->dst;
        bool    summer = start < end ? t >= start && t < end : t >= start || t < end;
        /* Where the clock goes back: at the end, or at the start where the
         * rule calls the winter's the other time, as Ireland's does. */
        int64_t back = tz->dst > tz->std ? end : start;
        int32_t from = tz->dst > tz->std ? tz->dst : tz->std;
        int32_t to   = tz->dst > tz->std ? tz->std : tz->dst;
        local        = t + (summer ? tz->dst : tz->std);
        if (t >= back && t < back + from - to) {
            local = back + from - 1;
        }
    }
    *day    = (uint8_t)((weekday_of((int32_t)(local / DAY_S)) + 6) % 7);
    *minute = (uint16_t)(local % DAY_S / 60);
}
