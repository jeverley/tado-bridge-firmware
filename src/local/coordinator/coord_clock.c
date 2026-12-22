/* The time with no server (src/local/coordinator/coord_clock.h). */
#include "coord_clock.h"

static bool     known;
static uint32_t base_s, base_ms;

void coord_clock_reset(void) {
    known = false;
}

bool coord_clock_set(uint32_t unix_s, uint32_t now_ms) {
    if (unix_s < COORD_CLOCK_MIN) {
        return false;
    }
    base_s  = unix_s;
    base_ms = now_ms;
    known   = true;
    return true;
}

bool coord_clock_get(uint32_t now_ms, uint32_t *unix_s) {
    if (!known) {
        return false;
    }
    /* The base moves along by whole seconds, so the uptime may wrap. */
    uint32_t s = (now_ms - base_ms) / 1000u;
    base_s += s;
    base_ms += s * 1000u;
    *unix_s = base_s;
    return true;
}

bool coord_clock_known(void) {
    return known;
}
