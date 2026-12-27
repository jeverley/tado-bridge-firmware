/* Debounce and long press (src/button.h). */
#include "button.h"

#include <string.h>

void button_init(struct button *b, bool need_release) {
    memset(b, 0, sizeof *b);
    b->armed = !need_release;
}

unsigned button_poll(struct button *b, bool raw, uint32_t hold_polls) {
    unsigned ev = 0;
    if (raw) {
        b->up = 0;
    } else if (b->up < BUTTON_DEBOUNCE && ++b->up == BUTTON_DEBOUNCE) {
        b->armed = true;
    }
    if (raw == b->state) {
        b->pending = 0;
    } else if (++b->pending >= BUTTON_DEBOUNCE) {
        b->state   = raw;
        b->pending = 0;
        ev |= raw ? BUTTON_PRESS : BUTTON_RELEASE;
        b->held    = 0;
        b->hold_ok = raw && b->armed;
    }
    /* Not while a release is being debounced (pending: the raw reading
     * says released). */
    if (b->state && b->pending == 0 && b->hold_ok && hold_polls && b->held < hold_polls
        && ++b->held == hold_polls) {
        ev |= BUTTON_HOLD;
    }
    return ev;
}

enum button_led button_warn_led(uint32_t held_ms, uint32_t hold_ms) {
    if (hold_ms < BUTTON_WARN_MS || held_ms < hold_ms - BUTTON_WARN_MS || held_ms >= hold_ms) {
        return BUTTON_LED_NORMAL;
    }
    return ((held_ms - (hold_ms - BUTTON_WARN_MS)) / BUTTON_WARN_HALF_MS) % 2u == 0 ? BUTTON_LED_OFF
                                                                                    : BUTTON_LED_ON;
}

enum button_led button_warn_poll(const struct button *b, uint32_t poll_ms, uint32_t hold_polls) {
    if (!b->state || !b->hold_ok || b->pending != 0 || hold_polls == 0) {
        return BUTTON_LED_NORMAL;
    }
    return button_warn_led(b->held * poll_ms, hold_polls * poll_ms);
}

unsigned button_poll2(struct button *b, bool raw, uint32_t first_polls, uint32_t second_polls) {
    bool     armed_press = b->state && b->hold_ok;
    uint32_t before      = b->held;
    unsigned ev          = button_poll(b, raw, second_polls);
    if ((ev & BUTTON_RELEASE) && armed_press && before >= first_polls && before < second_polls) {
        ev |= BUTTON_FIRST;
    }
    return ev;
}

static enum button_led flash(uint32_t since_ms, uint32_t half_ms) {
    return (since_ms / half_ms) % 2u == 0 ? BUTTON_LED_OFF : BUTTON_LED_ON;
}

enum button_led button_two_led(uint32_t held_ms, uint32_t first_ms, uint32_t second_ms) {
    if (held_ms < first_ms || held_ms >= second_ms) {
        return BUTTON_LED_NORMAL;
    }
    uint32_t fast_from =
        second_ms - first_ms > BUTTON_WARN_MS ? second_ms - BUTTON_WARN_MS : first_ms;
    if (held_ms >= fast_from) {
        return flash(held_ms - fast_from, BUTTON_FAST_HALF_MS);
    }
    return flash(held_ms - first_ms, BUTTON_WARN_HALF_MS);
}

enum button_led button_two_poll(const struct button *b,
                                uint32_t             poll_ms,
                                uint32_t             first_polls,
                                uint32_t             second_polls) {
    if (!b->state || !b->hold_ok || b->pending != 0 || second_polls == 0) {
        return BUTTON_LED_NORMAL;
    }
    return button_two_led(b->held * poll_ms, first_polls * poll_ms, second_polls * poll_ms);
}

bool button_is_short(unsigned ev, bool *held) {
    *held = (*held && !(ev & BUTTON_PRESS)) || (ev & BUTTON_HOLD);
    return (ev & BUTTON_RELEASE) && !*held;
}
