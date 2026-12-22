/* Host test for src/local/command.c: what becomes of a command. With
 * FRAMEWORK_SEND=0 every command is refused and the model keeps what the
 * devices have; with 1 it goes to the zone's owner. Built for both, and
 * with no server for both (tests/host/Makefile). */
#include "../../src/local/command.c"

#include "local/model/devices.h"
#include "local/model/zone_model.h"

#include "test.h"

#include <string.h>

/* --- Fakes ------------------------------------------------------------------ */
static unsigned pushed, resumed;

uint32_t framework_ms(void) {
    return 5000;
}
uint32_t framework_seconds(void) {
    return 5;
}
void framework_log(const char *fmt, ...) {
    (void)fmt;
}
bool zone_feed_command(uint8_t zone, enum zone_command what, int32_t value, uint32_t now_s) {
    (void)zone;
    (void)what;
    (void)value;
    CHECK_EQ(now_s, 5);
    pushed++;
    return true;
}
#if FRAMEWORK_COORDINATOR
bool zone_feed_program_set(uint8_t zone, bool on, int16_t c100, bool resume, uint32_t now_s) {
    (void)zone;
    (void)on;
    (void)c100;
    (void)resume;
    (void)now_s;
    return true;
}
enum coord_schedule_rc coord_schedule_resume(uint8_t zone, uint32_t now_ms) {
    (void)zone;
    (void)now_ms;
    resumed++;
    return COORD_SCHEDULE_OK;
}
#endif
void device_serial_get(uint8_t dev, uint8_t packed[8]) {
    (void)dev;
    memset(packed, 0, 8);
}
void device_serial_set(uint8_t dev, const uint8_t packed[8]) {
    (void)dev;
    (void)packed;
}

/* --- Test ------------------------------------------------------------------- */
int main(void) {
    const bool sends = FRAMEWORK_SEND;
    zone_model_reset();
    CHECK(zone_model_room_add(3, "Lounge") != NULL);
    CHECK(zone_model_set_setpoint(3, 2000) && zone_model_set_mode(3, true));
    CHECK(zone_model_set_follows(3, true));

    CHECK(zone_model_command(3, ZONE_CMD_SETPOINT, 2300) == sends);
    CHECK_EQ(zone_model_room(3)->setpoint_c100, sends ? 2300 : 2000);
    CHECK(zone_model_room(3)->follows == !sends);
    CHECK(zone_model_command(3, ZONE_CMD_MODE, 0) == sends);
    CHECK(zone_model_room(3)->heat == !sends);
    CHECK_EQ(pushed, sends ? 2 : 0);

    /* Back to the schedule: only the bridge's own, with no server. */
    const bool resumes = sends && FRAMEWORK_COORDINATOR;
    CHECK(zone_model_set_follows(3, false));
    CHECK(zone_model_command(3, ZONE_CMD_RESUME, 0) == resumes);
    CHECK(zone_model_room(3)->follows == resumes);
    CHECK_EQ(resumed, resumes ? 1 : 0);
    CHECK_EQ(pushed, sends ? 2 : 0);
    return TEST_REPORT("test_local_port");
}
