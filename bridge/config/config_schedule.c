#include "config/config_schedule.h"

#include "bridge.h"
#include "config_page.h"

#include <stdio.h>

const char *config_ends_get(uint32_t ends, char out[CONFIG_ENDS_MAX]) {
    if (ends == BRIDGE_ENDS_NEXT) {
        return "\"next\"";
    }
    if (ends == BRIDGE_ENDS_NEVER) {
        return "\"indefinite\"";
    }
    snprintf(out, CONFIG_ENDS_MAX, "%lu", (unsigned long)ends);
    return out;
}

/* *at is 0 for the start, then 1 and the place in the week: of a day program, or of a block. */
size_t config_week_next(
    unsigned *at, uint8_t zone, const uint8_t *week, size_t n, uint32_t ends, char *out) {
    static const char *const       DAYS[] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
    const struct bridge_hot_water *h      = bridge_hot_water_get();
    const unsigned                 to     = *at - 1u;
    size_t                         from = 0, k = 0;
    if (*at == 0) {
        char text[CONFIG_ENDS_MAX];
        *at = 1;
        return (size_t)snprintf(
            out, PAGE_PIECE_MAX, "{\"ends\":%s,\"week\":[", config_ends_get(ends, text));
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
