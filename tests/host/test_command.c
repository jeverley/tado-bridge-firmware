/* Host test for framework/command.c: what becomes of a command. With
 * FRAMEWORK_SEND=0 every command is refused and the model keeps what the
 * devices have; with 1 it goes to the zone's owner. Built for both, and
 * with no server for both (tests/host/Makefile). */
#include "command.c"

#include "model/device_slot.h"
#include "model/device.h"
#include "model/zone.h"

#include "test.h"

#include <string.h>

/* --- Fakes ------------------------------------------------------------------ */
static unsigned pushed, resumed;

uint32_t framework_ms_get(void) {
    return 5000;
}
uint32_t framework_seconds_get(void) {
    return 5;
}
void framework_log(const char *fmt, ...) {
    (void)fmt;
}
bool exchange_command_send(uint8_t zone, enum local_command what, int32_t value, uint32_t now_s) {
    (void)zone;
    (void)what;
    (void)value;
    CHECK_EQ(now_s, 5);
    pushed++;
    return true;
}
#if FRAMEWORK_COORDINATOR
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
    const bool sends = FRAMEWORK_SEND;
    zone_reset();
    device_reset();
    CHECK(zone_add(3, "Lounge") != NULL);
    CHECK(zone_target_set(3, 2000) && zone_mode_set(3, true));
    CHECK(zone_follows_set(3, true));

    CHECK(local_command_send(3, LOCAL_COMMAND_TARGET, 2300) == sends);
    CHECK_EQ(local_zone_get(3)->target_c100, sends ? 2300 : 2000);
    CHECK(local_zone_get(3)->follows == !sends);
    CHECK(local_command_send(3, LOCAL_COMMAND_MODE, 0) == sends);
    CHECK(local_zone_get(3)->heat == !sends);
    CHECK_EQ(pushed, sends ? 2 : 0);

    /* Back to the schedule: only the bridge's own, with no server. */
    const bool resumes = sends && FRAMEWORK_COORDINATOR;
    CHECK(zone_follows_set(3, false));
    CHECK(local_command_send(3, LOCAL_COMMAND_RESUME, 0) == resumes);
    CHECK(local_zone_get(3)->follows == resumes);
    CHECK_EQ(resumed, resumes ? 1 : 0);
    CHECK_EQ(pushed, sends ? 2 : 0);
    return TEST_REPORT("test_command");
}
