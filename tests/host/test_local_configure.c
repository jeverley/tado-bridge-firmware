/* Host test for src/local/local.h: how a local protocol configures the home,
 * with no server and beside one. Built twice (tests/host/Makefile). With no
 * server it runs on the real coordinator, with the week test's flash and
 * the feed test's ports; beside one it runs on the feed alone, and links
 * nothing of the coordinator. */
#define main feed_main
int feed_main(void);
#include "test_zone_feed.c"
#undef main

#include "local/local.h"

/* The cloud's writes to a zone tell its scheduled target. */
static void test_schedule_now(void) {
    struct local_schedule_now s;
    fresh();
    CHECK_EQ(local_schedule_now(3, &s), LOCAL_NO_ZONE);
    CHECK_EQ(local_schedule_now(0, &s), LOCAL_NO_ZONE);
    zone_model_room_add(3, "Lounge");
    CHECK(local_schedule_now(3, &s) == LOCAL_NOT_KNOWN && !s.on && !s.c100_known);
    cloud_room_write(5, 3, 0);
    CHECK(local_schedule_now(3, &s) == LOCAL_OK && s.on && s.c100_known && s.c100 == 2000);
    CHECK(!s.manual);
    /* A manual change to 19.0 stands over it. */
    cloud_room_write(5, 3, 2);
    CHECK(local_schedule_now(3, &s) == LOCAL_OK && s.manual && s.c100 == 2000);
    CHECK_EQ(zone_model_room(3)->setpoint_c100, 1900);
    zone_model_hot_water_add();
    CHECK_EQ(local_schedule_now(0, &s), LOCAL_NOT_KNOWN);
}

int main(void) {
    test_schedule_now();
    uint8_t w[LOCAL_SCHEDULE_MAX] = {0x7F, 1}, z = 77;
    char    rule[LOCAL_TIME_ZONE_MAX] = "x";
    size_t  n                         = 5;
    bool    on                        = true;
    local_schedule_block(w + 2, 0, 200);
    CHECK(!LOCAL_CONFIGURABLE);
    CHECK_EQ(local_schedule_set(3, w, 5), LOCAL_NOT_HERE);
    CHECK(local_schedule_get(3, w, &n) == LOCAL_NOT_KNOWN && n == 0);
    CHECK_EQ(local_schedule_clear(3), LOCAL_NOT_HERE);
    CHECK_EQ(local_schedule_until_changed_set(3, true), LOCAL_NOT_HERE);
    CHECK(local_schedule_until_changed_get(3, &on) == LOCAL_NOT_KNOWN && !on);
    CHECK(!local_schedule_take(3) && !local_time_zone_take());
    CHECK_EQ(local_schedule_count(), 0u);
    CHECK_EQ(local_time_zone_set("GMT0", 1), LOCAL_NOT_HERE);
    CHECK(local_time_zone_get(rule) == LOCAL_NOT_KNOWN && rule[0] == '\0');
    CHECK_EQ(local_zones_ready(), LOCAL_NOT_HERE);
    CHECK(local_zone_create("Study", &z) == LOCAL_NOT_HERE && z == 77);
    CHECK_EQ(local_zone_rename(1, "Study"), LOCAL_NOT_HERE);
    CHECK_EQ(local_zone_delete(1), LOCAL_NOT_HERE);
    CHECK_EQ(local_zone_assign(1, 1), LOCAL_NOT_HERE);
    CHECK_EQ(local_zone_measuring(1, 1), LOCAL_NOT_HERE);
    CHECK_EQ(local_device_offset(1, 0), LOCAL_NOT_HERE);
    return TEST_REPORT("test_local_configure beside a server");
}
