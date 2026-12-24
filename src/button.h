#ifndef BUTTON_H
#define BUTTON_H

/* Debounce and long-press detection for the factory reset (PB10) and pair
 * (PC15) buttons, polled by the housekeeping task (src/app.c).
 * Hardware independent (tests/host/test_button.c).
 *
 * A press or release counts once the raw reading has agreed for
 * BUTTON_DEBOUNCE polls in a row. A hold fires once per press, when the
 * debounced press has lasted hold_polls polls with a pressed reading (a
 * bounce shorter than BUTTON_DEBOUNCE does not end the press; its polls
 * do not count). With need_release, a hold fires
 * only for a press that began after the button had read released for
 * BUTTON_DEBOUNCE polls in a row: a button held, or a pin stuck low, from
 * power-on never fires. */

#include <stdbool.h>
#include <stdint.h>

#define BUTTON_DEBOUNCE 3u /* 30 ms at the 10 ms poll */

struct button {
    bool     state;   /* debounced, true = pressed */
    bool     armed;   /* seen released (or not required) */
    bool     hold_ok; /* the current press may fire its hold */
    uint8_t  pending; /* consecutive readings that disagree with state */
    uint8_t  up;      /* consecutive released readings, up to BUTTON_DEBOUNCE */
    uint32_t held;    /* polls the current press has lasted */
};

/* Events of one poll, OR-ed. */
#define BUTTON_PRESS   1u
#define BUTTON_RELEASE 2u
#define BUTTON_HOLD    4u

void button_init(struct button *b, bool need_release);
/* One poll. raw: true = pressed. hold_polls: 0 for no hold. */
unsigned button_poll(struct button *b, bool raw, uint32_t hold_polls);

/* Warning flicker before the hold fires (factory reset, owner request
 * 2026-11-18): during the last BUTTON_WARN_MS of the hold the LEDs go
 * together 500 ms off, 500 ms on, starting off. Pure function of the hold
 * time, so it can be tested on the host. */
#define BUTTON_WARN_MS      3000u
#define BUTTON_WARN_HALF_MS 500u
enum button_led { BUTTON_LED_NORMAL, BUTTON_LED_OFF, BUTTON_LED_ON };
/* held_ms: how long the press has lasted; hold_ms: when the hold fires.
 * Normal before hold_ms - BUTTON_WARN_MS and from hold_ms on (the erase
 * has started). */
enum button_led button_warn_led(uint32_t held_ms, uint32_t hold_ms);
/* Same for a button polled every poll_ms with the hold at hold_polls.
 * Normal while the press is not debounced, not allowed to fire (held at
 * power-on) or being released (a release reading is pending), so the LEDs
 * return as soon as the button reads released. */
enum button_led button_warn_poll(const struct button *b, uint32_t poll_ms, uint32_t hold_polls);

/* A short press: true when a press is released that fired no hold. ev is a poll's, held what it
 * keeps between two, false at first. */
bool button_is_short(unsigned ev, bool *held);

/* Two holds on one button (the reset button of a HOMEKIT=1 image,
 * docs/homekit.md "Setup code and QR code"). A press released after
 * first_polls and before second_polls fires BUTTON_FIRST on its release; a
 * press held to second_polls fires BUTTON_HOLD there, as button_poll(), and
 * no BUTTON_FIRST. first_polls < second_polls. */
#define BUTTON_FIRST 8u
unsigned button_poll2(struct button *b, bool raw, uint32_t first_polls, uint32_t second_polls);

/* The LEDs during a two-hold press: normal before first_ms; from there all
 * flash 500 ms off, 500 ms on ("release now for the first"), as tado tells
 * users to hold "until all LEDs start flashing"; in the last BUTTON_WARN_MS
 * before second_ms they flash every BUTTON_FAST_HALF_MS ("the second
 * fires"); normal from second_ms (its erase has started). */
#define BUTTON_FAST_HALF_MS 100u
enum button_led button_two_led(uint32_t held_ms, uint32_t first_ms, uint32_t second_ms);
/* Same for a button polled every poll_ms; normal as button_warn_poll(). */
enum button_led button_two_poll(const struct button *b,
                                uint32_t             poll_ms,
                                uint32_t             first_polls,
                                uint32_t             second_polls);

#endif
