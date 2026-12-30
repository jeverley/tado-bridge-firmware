/* Host test for bridge/command.c: what becomes of a command. With
 * BRIDGE_SEND=0 every command is refused and the model keeps what the
 * devices have; with 1 it goes to the zone's owner. Built for both, and
 * with no server for both (tests/host/Makefile). */
#include "command.c"

#include "model/device.h"
#include "model/device_slot.h"
#include "model/zone.h"

#include "test.h"

#include <string.h>

/* --- Fakes ------------------------------------------------------------------ */
static unsigned pushed, resumed;
static uint32_t own; /* the end that the last one had */

uint32_t bridge_ms_get(void) {
    return 5000;
}
uint32_t bridge_seconds_get(void) {
    return 5;
}
void bridge_log(const char *fmt, ...) {
    (void)fmt;
}
static bool     waits, timed; /* the last one: for the flash, and as one with a duration */
static unsigned went;
bool            exchange_command_send(
               uint8_t zone, enum bridge_command what, int32_t value, unsigned how, uint32_t now_s) {
    waits = (how & EXCHANGE_KEEP_BACK) != 0u;
    timed = (how & EXCHANGE_TIMED) != 0u;
    (void)zone;
    (void)what;
    (void)value;
    CHECK_EQ(now_s, 5);
    pushed++;
    return true;
}
void exchange_command_go(uint8_t zone, uint32_t now_s) {
    CHECK(zone == 3 && now_s == 5);
    went++;
}
#if BRIDGE_COORDINATOR
bool exchange_program_set(uint8_t zone, bool on, int16_t c100, bool resume, uint32_t now_s) {
    (void)zone;
    (void)on;
    (void)c100;
    (void)resume;
    (void)now_s;
    return true;
}
enum schedule_rc schedule_resume(uint8_t zone, uint32_t now_ms) {
    (void)zone;
    (void)now_ms;
    resumed++;
    return SCHEDULE_OK;
}
static unsigned  before, own_n, back_n;
static bool      has_schedule = true;
enum schedule_rc schedule_ends_get(uint8_t zone, uint32_t *ends) {
    (void)zone;
    *ends = BRIDGE_ENDS_NEXT;
    return has_schedule ? SCHEDULE_OK : SCHEDULE_NO_SCHEDULE;
}
void manual_command_before(uint8_t zone) {
    (void)zone;
    CHECK_EQ(before++, pushed); /* before it goes */
}
bool manual_is_kept(uint8_t zone, uint32_t ends) {
    (void)zone;
    return ends == 600u;
}
bool manual_ends_itself(uint8_t zone, uint32_t ends) {
    (void)zone;
    return ends == 600u;
}
bool manual_command_sent(uint8_t zone, uint32_t ends, uint32_t now_ms) {
    (void)zone;
    CHECK_EQ(now_ms, 5000);
    own = ends;
    CHECK_EQ(++own_n, pushed);
    return ends == 600u;
}
void manual_resumed(uint8_t zone, uint32_t now_ms) {
    (void)zone;
    (void)now_ms;
    CHECK_EQ(++back_n, resumed);
}
bool manual_end(uint8_t zone, uint32_t now_ms) {
    (void)now_ms;
    return zone == 3;
}
#endif
void device_slot_serial_get(uint8_t dev, uint8_t packed[8]) {
    (void)dev;
    memset(packed, 0, 8);
}
void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]) {
    (void)dev;
    (void)packed;
}

/* --- Test ------------------------------------------------------------------- */
int main(void) {
    const bool sends = BRIDGE_SEND;
    zone_reset();
    device_reset();
    CHECK(zone_add(3, "Lounge") != NULL);
    CHECK(zone_target_set(3, 2000) && zone_mode_set(3, true));
    CHECK(zone_follows_set(3, true));

    CHECK(bridge_command_send(3, BRIDGE_COMMAND_TARGET, 2300) == sends);
    CHECK_EQ(bridge_zone_get(3)->target_c100, sends ? 2300 : 2000);
    CHECK(bridge_zone_get(3)->follows == !sends);
    CHECK(bridge_command_send(3, BRIDGE_COMMAND_MODE, 0) == sends);
    CHECK(bridge_zone_get(3)->heat == !sends);
    CHECK_EQ(pushed, sends ? 2 : 0);

    /* Back to the schedule: only the bridge's own, with no server. */
    const bool resumes = sends && BRIDGE_COORDINATOR;
    CHECK(zone_follows_set(3, false));
    CHECK(bridge_command_send(3, BRIDGE_COMMAND_RESUME, 0) == resumes);
    CHECK(bridge_zone_get(3)->follows == resumes);
    CHECK_EQ(resumed, resumes ? 1 : 0);
    CHECK_EQ(pushed, sends ? 2 : 0);

    /* An end of its own, for that one alone. */
    const bool     can = sends && BRIDGE_COORDINATOR;
    const unsigned m   = went;
    CHECK(bridge_command_ends_send(3, BRIDGE_COMMAND_TARGET, 2200, 600) == can);
    CHECK(waits == can && timed == can && went == m); /* for the flash */
    CHECK(own == (can ? 600u : 0u)
          && bridge_zone_get(3)->target_c100
                 == (can     ? 2200
                     : sends ? 2300
                             : 2000));
    CHECK(bridge_command_ends_send(3, BRIDGE_COMMAND_MODE, 0, BRIDGE_ENDS_NEXT) == can && own == 0);
    CHECK(bridge_command_send(3, BRIDGE_COMMAND_MODE, 0) == sends);
    CHECK_EQ(own, can ? BRIDGE_ENDS_DEFAULT : 0);
    CHECK(!waits && !timed && went == (can ? pushed - 1u : 0u));
    CHECK(bridge_command_ends_send(3, BRIDGE_COMMAND_MODE, 0, BRIDGE_ENDS_DEFAULT) == sends);
#if BRIDGE_COORDINATOR
    const unsigned n = pushed;
    has_schedule     = false;
    CHECK(!bridge_command_ends_send(3, BRIDGE_COMMAND_MODE, 0, BRIDGE_ENDS_NEXT) && pushed == n);
#endif
    CHECK(bridge_manual_end(3) == can && !bridge_manual_end(4));
    return TEST_REPORT("test_command");
}
