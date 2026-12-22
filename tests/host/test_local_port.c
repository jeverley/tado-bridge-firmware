/* Host test for src/local/local_port.c: what becomes of a command. With
 * LOCAL_SEND=0 every command is refused and the model keeps what the
 * devices have; with 1 it goes to the zone's owner. Built for both, and
 * with no server for both (tests/host/Makefile). */
#include "../../src/local/local_port.c"

#include "test.h"

/* --- Fakes ------------------------------------------------------------------ */
static unsigned pushed, resumed;

TickType_t xTaskGetTickCount(void) {
    return 5000;
}
void log_printf(const char *fmt, ...) {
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
#if SERVER_MODE_NONE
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
enum mx25r_area mx25r_area(enum mx25r_area a) {
    return a;
}
unsigned devlist_count(void) {
    return 0;
}
bool devlist_slot(unsigned i, struct devlist_slot *out) {
    (void)i;
    (void)out;
    return false;
}
bool devlist_serial(unsigned i, const uint8_t iid[8], const uint8_t serial[8]) {
    (void)i;
    (void)iid;
    (void)serial;
    return true;
}
void local_learn_device_clear(uint8_t dev) {
    (void)dev;
}
bool local_learn_due(uint32_t now_ms, struct local_learn_missing *m) {
    (void)now_ms;
    (void)m;
    return false;
}
bool local_learn_missing(struct local_learn_missing *m) {
    (void)m;
    return false;
}
void local_learn_list(uint64_t set, char *out, size_t cap) {
    (void)set;
    (void)out;
    (void)cap;
}

/* --- Test ------------------------------------------------------------------- */
int main(void) {
    const bool sends = LOCAL_SEND;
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
    const bool resumes = sends && SERVER_MODE_NONE;
    CHECK(zone_model_set_follows(3, false));
    CHECK(zone_model_command(3, ZONE_CMD_RESUME, 0) == resumes);
    CHECK(zone_model_room(3)->follows == resumes);
    CHECK_EQ(resumed, resumes ? 1 : 0);
    CHECK_EQ(pushed, sends ? 2 : 0);
    return TEST_REPORT("test_local_port");
}
