#ifndef TIME_ZONE_H
#define TIME_ZONE_H

/* Local time for schedules (docs/schedules.md "The time zone"): the home's
 * rule for local and summer time, in the POSIX form that the time zone
 * database gives for each place, as GMT0BST,M3.5.0/1,M10.5.0. The dates are
 * of the M form alone (month, week, weekday), which is what the places
 * with summer time have; the two forms that count days are refused.
 *
 * Pure functions; host test tests/host/test_coord_schedule.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TIME_ZONE_MAX 48u /* the longest rule, with its NUL */

struct time_zone_date {
    uint8_t month, week, weekday; /* 1-12; 1-5, 5 the last; 0 Sunday to 6 */
    int32_t at;                   /* seconds from that day's midnight, by the clock until then */
};
struct time_zone {
    int32_t               std, dst; /* seconds east of UTC; the same without summer time */
    struct time_zone_date start, end;
};

/* False for anything that is not such a rule. */
bool time_zone_parse(const char *rule, struct time_zone *tz);

/* The day, 0 Monday to 6, and the minute of the day at this UTC time.
 *
 * When the clock goes back an hour comes twice. The second one reads as the
 * last minute of the first, so that a block which started in it does not
 * start again. The hour skipped in spring is simply not there: what would
 * have started in it is in force when it is over. */
void time_zone_local_get(const struct time_zone *tz,
                         uint32_t                unix_s,
                         uint8_t                *day,
                         uint16_t               *minute);

#endif
