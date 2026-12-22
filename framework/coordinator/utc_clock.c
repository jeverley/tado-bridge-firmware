/* The time with no server (framework/coordinator/utc_clock.h). */
#include "coordinator/utc_clock.h"

#include "framework_internal.h"

static bool     known;
static uint32_t base_s, base_ms;

void utc_clock_reset(void) {
    known = false;
}

bool utc_clock_set(uint32_t unix_s, uint32_t now_ms) {
    if (unix_s < UTC_CLOCK_MIN) {
        return false;
    }
    base_s  = unix_s;
    base_ms = now_ms;
    known   = true;
    return true;
}

bool utc_clock_get(uint32_t now_ms, uint32_t *unix_s) {
    if (!known) {
        return false;
    }
    /* The base moves along by whole seconds, so the uptime may wrap. A time
     * from before the last call's leaves it where it is. */
    if (!framework_is_older(now_ms, base_ms)) {
        uint32_t s = (now_ms - base_ms) / 1000u;
        base_s += s;
        base_ms += s * 1000u;
    }
    *unix_s = base_s;
    return true;
}

bool utc_clock_is_known(void) {
    return known;
}
