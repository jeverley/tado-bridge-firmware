#include "config/config_schedule.h"

#include "bridge.h"
#include "config/config_change.h"
#include "config_page.h"

#include <stdio.h>
#include <string.h>

static size_t add(char *out, size_t n, const char *name, bool on, bool known, int16_t c100) {
    n += (size_t)snprintf(
        out + n, PAGE_PIECE_MAX - n, ",\"%s\":{\"on\":%s", name, on ? "true" : "false");
    if (on && known) {
        n += (size_t)snprintf(out + n, PAGE_PIECE_MAX - n, ",\"target\":%d", c100);
    }
    return n + (size_t)snprintf(out + n, PAGE_PIECE_MAX - n, "}");
}

static size_t start(uint32_t now_ms, char *out) {
    char     rule[BRIDGE_TIME_ZONE_MAX];
    uint8_t  day;
    uint16_t minute;
    size_t   n = (size_t)snprintf(out, PAGE_PIECE_MAX, "{");
    if (bridge_time_zone_get(rule) == BRIDGE_OK) { /* its form has no quotes: time_zone_parse() */
        n += (size_t)snprintf(out + n, PAGE_PIECE_MAX - n, "\"time_zone\":\"");
        for (const char *s = rule; *s; s++) {
            out[n++] = *s >= ' ' && *s < 0x7F && *s != '"' && *s != '\\' ? *s : '?';
        }
        n += (size_t)snprintf(out + n, PAGE_PIECE_MAX - n, "\",");
    }
    if (bridge_time_local_get(now_ms, &day, &minute)) {
        n += (size_t)snprintf(out + n,
                              PAGE_PIECE_MAX - n,
                              "\"day\":%u,\"time\":\"%02u:%02u\",",
                              day,
                              minute / 60u,
                              minute % 60u);
    }
    return n + (size_t)snprintf(out + n, PAGE_PIECE_MAX - n, "\"schedules\":[");
}

/* One is left out if it does not exist: the hot water until its device spoke of it. */
static size_t one(uint8_t zone, bool more, char *out) {
    struct bridge_schedule_now now;
    bool                       until;
    const enum bridge_rc       has = bridge_schedule_until_changed_get(zone, &until);
    if (has == BRIDGE_NO_ZONE) {
        return 0;
    }
    size_t n = (size_t)snprintf(out,
                                PAGE_PIECE_MAX,
                                "%s{\"zone\":%u,\"schedule\":\"%s\"",
                                more ? "," : "",
                                zone,
                                has == BRIDGE_NO_SCHEDULE ? "no"
                                : has == BRIDGE_BUSY      ? "busy"
                                                          : "yes");
    if (has == BRIDGE_OK) {
        n += (size_t)snprintf(
            out + n, PAGE_PIECE_MAX - n, ",\"until_changed\":%s", until ? "true" : "false");
    }
    if (bridge_schedule_now_get(zone, &now) == BRIDGE_OK) {
        n = add(out, n, "says", now.on, now.c100_known, now.c100);
        n += (size_t)snprintf(
            out + n, PAGE_PIECE_MAX - n, ",\"manual\":%s", now.manual ? "true" : "false");
        if (zone == 0) {
            const struct bridge_hot_water *h = bridge_hot_water_get();
            n                                = add(out,
                    n,
                    "is",
                    h != NULL && h->on,
                    h != NULL && h->max_c100 != 0,
                    h != NULL ? h->target_c100 : 0);
        } else {
            const struct bridge_zone *z = bridge_zone_get(zone);
            n = add(out, n, "is", z != NULL && z->heat, true, z != NULL ? z->target_c100 : 0);
        }
    }
    return n + (size_t)snprintf(out + n, PAGE_PIECE_MAX - n, "}");
}

/* The pieces: the start, each zone, the hot water and the end. */
#define WATER (1u + BRIDGE_ZONES_MAX)
#define LAST  (WATER + 1u)
#define MORE  0x8000u /* in *at: the list has something already */

size_t config_schedules_next(unsigned *at, uint32_t now_ms, char *out) {
    while ((*at & ~MORE) <= LAST) {
        const unsigned i    = *at & ~MORE;
        const bool     more = (*at & MORE) != 0;
        size_t         n    = 0;
        if (i == 0) {
            n = start(now_ms, out);
        } else if (i == LAST) {
            n = (size_t)snprintf(out, PAGE_PIECE_MAX, "]}\n");
        } else {
            const struct bridge_zone *z = i < WATER ? bridge_zone_slot_get(i - 1u) : NULL;
            if (i == WATER || (z != NULL && z->used)) {
                n = one(z != NULL ? z->zone : 0, more, out);
            }
        }
        *at = (i + 1u) | (more || (i != 0 && n != 0) ? MORE : 0u);
        if (n != 0) {
            return n;
        }
    }
    return 0;
}

const char *config_schedule_read(uint8_t zone, uint8_t *week, size_t *n) {
    return config_change_word(bridge_schedule_get(zone, week, n));
}

#define BYTES 128u /* of the week in a piece, two digits each */

size_t config_schedule_next(unsigned *at, const uint8_t *week, size_t n, char *out) {
    const size_t from = (size_t)*at * BYTES;
    size_t       k    = 0;
    if (from >= n) {
        return 0;
    }
    if (from == 0) {
        k = (size_t)snprintf(out, PAGE_PIECE_MAX, "{\"schedule\":\"");
    }
    for (size_t i = from; i < n && i < from + BYTES; i++) {
        k += (size_t)snprintf(out + k, PAGE_PIECE_MAX - k, "%02x", week[i]);
    }
    if (from + BYTES >= n) {
        k += (size_t)snprintf(out + k, PAGE_PIECE_MAX - k, "\"}\n");
    }
    (*at)++;
    return k;
}

/* *at is 0 for the start, then 1 and the place in the week: of a day program, or of a block. */
size_t
config_week_next(unsigned *at, uint8_t zone, const uint8_t *week, size_t n, bool until, char *out) {
    static const char *const       DAYS[] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
    const struct bridge_hot_water *h      = bridge_hot_water_get();
    const unsigned                 to     = *at - 1u;
    size_t                         from = 0, k = 0;
    if (*at == 0) {
        *at = 1;
        return (size_t)snprintf(
            out, PAGE_PIECE_MAX, "{\"ends\":\"%s\",\"week\":[", until ? "changed" : "next");
    }
    if (to >= n) {
        *at = (unsigned)n + 2u;
        return to == n ? (size_t)snprintf(out, PAGE_PIECE_MAX, "]}\n") : 0;
    }
    while (from + 2u + 3u * week[from + 1u] <= to) {
        from += 2u + 3u * week[from + 1u];
    }
    if (from == to) {
        k = (size_t)snprintf(out, PAGE_PIECE_MAX, "%s{\"days\":[", from != 0 ? "," : "");
        for (unsigned d = 0, more = 0; d < 7u; d++) {
            if (week[from] >> d & 1u) {
                k += (size_t)snprintf(
                    out + k, PAGE_PIECE_MAX - k, "%s\"%s\"", more ? "," : "", DAYS[d]);
                more = 1;
            }
        }
        *at += 2u;
        return k + (size_t)snprintf(out + k, PAGE_PIECE_MAX - k, "],\"blocks\":[");
    }
    const uint32_t b      = week[to] | (uint32_t)week[to + 1u] << 8 | (uint32_t)week[to + 2u] << 16;
    const unsigned minute = b & 0x7FFu, c10 = b >> 11 & 0x3FFu;
    k = (size_t)snprintf(out,
                         PAGE_PIECE_MAX,
                         "%s{\"from\":\"%02u:%02u\",\"on\":%s",
                         to != from + 2u ? "," : "",
                         minute / 60u,
                         minute % 60u,
                         c10 != 0 ? "true" : "false");
    if (zone != 0
        || (c10 != 0 && h != NULL && h->max_c100 != 0)) { /* off has its frost protection */
        k += (size_t)snprintf(out + k,
                              PAGE_PIECE_MAX - k,
                              ",\"target\":%u",
                              c10 != 0 ? c10 * 10u : (unsigned)BRIDGE_TARGET_C100_MIN);
    }
    *at += 3u;
    return k
           + (size_t)snprintf(out + k,
                              PAGE_PIECE_MAX - k,
                              to + 3u == from + 2u + 3u * week[from + 1u] ? "}]}" : "}");
}
