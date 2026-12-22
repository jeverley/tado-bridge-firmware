/* Host test for src/local/local.h: how a local protocol configures the home,
 * with no server and beside one. Built twice (tests/host/Makefile). With no
 * server it runs on the real coordinator, with the week test's flash and
 * the feed test's ports; beside one it runs on the feed alone, and links
 * nothing of the coordinator. */
#if FRAMEWORK_COORDINATOR
#define _DEFAULT_SOURCE
#include "local/local_configure.c" /* with its static functions */

#undef _DEFAULT_SOURCE
#define SCHEDULE_TEST_PART
#include "test_coord_schedule.c"

/* Each reason reaches the protocol as itself. */
static void test_reasons(void) {
    static const enum local_rc W[] = {[COORD_SCHEDULE_OK]           = LOCAL_OK,
                                      [COORD_SCHEDULE_NO_ZONE]      = LOCAL_NO_ZONE,
                                      [COORD_SCHEDULE_NO_SCHEDULE]  = LOCAL_NO_SCHEDULE,
                                      [COORD_SCHEDULE_INVALID]      = LOCAL_INVALID,
                                      [COORD_SCHEDULE_NO_TIME_ZONE] = LOCAL_NO_TIME_ZONE,
                                      [COORD_SCHEDULE_BUSY]         = LOCAL_BUSY,
                                      [COORD_SCHEDULE_NOT_KEPT]     = LOCAL_NOT_KEPT};
    static const enum local_rc Z[] = {[COORD_ZONES_OK]           = LOCAL_OK,
                                      [COORD_ZONES_NO_ZONE]      = LOCAL_NO_ZONE,
                                      [COORD_ZONES_NO_DEVICE]    = LOCAL_NO_DEVICE,
                                      [COORD_ZONES_NOT_IN_ZONE]  = LOCAL_NOT_IN_ZONE,
                                      [COORD_ZONES_FULL]         = LOCAL_FULL,
                                      [COORD_ZONES_NAME]         = LOCAL_INVALID,
                                      [COORD_ZONES_HAS_DEVICES]  = LOCAL_HAS_DEVICES,
                                      [COORD_ZONES_WALL]         = LOCAL_WALL,
                                      [COORD_ZONES_UNKNOWN_KIND] = LOCAL_UNKNOWN_KIND,
                                      [COORD_ZONES_NOT_LEARNED]  = LOCAL_NOT_LEARNED,
                                      [COORD_ZONES_OFFSET]       = LOCAL_INVALID};
    for (unsigned i = 0; i < sizeof W / sizeof W[0]; i++) {
        CHECK_EQ(schedule_rc((enum coord_schedule_rc)i), W[i]);
    }
    for (unsigned i = 0; i < sizeof Z / sizeof Z[0]; i++) {
        CHECK_EQ(zones_rc((enum coord_zones_rc)i), Z[i]);
    }
}

static void test_schedule(void) {
    start(AT(0, 8, 0));
    uint8_t w[600], got[LOCAL_SCHEDULE_MAX];
    size_t  n = pack(w, USUAL, 2), m;
    bool    on;
    CHECK(LOCAL_CONFIGURABLE);
    CHECK_EQ(local_schedule_get(3, got, &m), LOCAL_NO_SCHEDULE);
    CHECK_EQ(local_schedule_until_changed_get(3, &on), LOCAL_NO_SCHEDULE);
    CHECK_EQ(local_schedule_set(9, w, n), LOCAL_NO_ZONE);
    CHECK_EQ(local_schedule_set(3, w, n - 1u), LOCAL_INVALID);
    CHECK(!local_schedule_take(3));
    CHECK_EQ(local_schedule_set(3, w, n), LOCAL_OK);
    CHECK_EQ(local_schedule_get(3, got, &m), LOCAL_BUSY);
    CHECK(!local_schedule_take(3)); /* nothing to read yet */
    seconds(3);
    CHECK(local_schedule_take(3) && !local_schedule_take(3) && !local_schedule_take(4));
    CHECK(local_schedule_get(3, got, &m) == LOCAL_OK && m == n && memcmp(got, w, n) == 0);
    CHECK(is(3, 210)); /* and the room follows it */

    CHECK(local_schedule_until_changed_get(3, &on) == LOCAL_OK && !on);
    CHECK_EQ(local_schedule_until_changed_set(3, true), LOCAL_OK);
    CHECK(local_schedule_until_changed_get(3, &on) == LOCAL_OK && on);
    CHECK(local_schedule_take(3));
    CHECK_EQ(local_schedule_until_changed_set(3, true), LOCAL_OK);
    CHECK(!local_schedule_take(3)); /* no change */
    seconds(3);

    CHECK_EQ(local_schedule_clear(3), LOCAL_OK);
    CHECK(local_schedule_take(3));
    CHECK_EQ(local_schedule_get(3, got, &m), LOCAL_NO_SCHEDULE);
    CHECK_EQ(local_schedule_clear(3), LOCAL_NO_SCHEDULE);
    seconds(3);
    CHECK(!local_schedule_take(3)); /* its record went: nothing new */
}

static void test_schedule_now(void) {
    start(AT(0, 8, 0));
    struct local_schedule_now s;
    CHECK(local_schedule_now(3, &s) == LOCAL_OK && s.on && s.c100 == 2000 && !s.manual);
    uint8_t w[600];
    CHECK_EQ(local_schedule_count(), 0u);
    CHECK_EQ(local_schedule_set(3, w, pack(w, USUAL, 2)), LOCAL_OK);
    seconds(3);
    CHECK_EQ(local_schedule_count(), 1u);
    CHECK(local_schedule_now(3, &s) == LOCAL_OK && s.on && s.c100_known && s.c100 == 2100);
    wheel(2350); /* the schedule goes on under a manual change */
    CHECK(local_schedule_now(3, &s) == LOCAL_OK && s.manual && s.c100 == 2100);
}

static void test_time_zone(void) {
    char rule[LOCAL_TIME_ZONE_MAX];
    start(MONDAY);
    CHECK(local_time_zone_get(rule) == LOCAL_OK && strcmp(rule, LONDON) == 0);
    CHECK(local_time_zone_take() && !local_time_zone_take());
    CHECK_EQ(local_time_zone_set(LONDON, now_ms), LOCAL_OK);
    CHECK_EQ(local_time_zone_set("somewhere", now_ms), LOCAL_INVALID);
    CHECK(!local_time_zone_take());
    CHECK_EQ(local_time_zone_set("CET-1CEST,M3.5.0,M10.5.0/3", now_ms), LOCAL_OK);
    CHECK(local_time_zone_take());
    boot(); /* kept */
    CHECK(local_time_zone_get(rule) == LOCAL_OK && strcmp(rule, "CET-1CEST,M3.5.0,M10.5.0/3") == 0);
    memset(&kvs, 0, sizeof kvs);
    boot();
    CHECK(local_time_zone_get(rule) == LOCAL_NO_TIME_ZONE && rule[0] == '\0');
    uint8_t w[600];
    CHECK_EQ(local_schedule_set(3, w, pack(w, USUAL, 2)), LOCAL_NO_TIME_ZONE);
}

static void says(uint8_t slot, const char *path, uint8_t code) {
    struct msg m = {0};
    request(&m, code, path, NULL, NULL, 0);
    up(slot, &m, 1);
}

static void test_zones(void) {
    start(MONDAY);
    zone_model_reset();
    coord_zones_boot();
    port_gone = ~(uint64_t)0x06u; /* slots 1 and 2 alone */
    CHECK_EQ(local_zones_ready(), LOCAL_UNKNOWN_KIND);
    /* Two valves that hold no document. */
    says(1, "d/VA1234567891/sen", 0x03);
    says(1, "d/VA1234567891/config", 0x01);
    says(2, "d/VA1234567892/sen", 0x03);
    says(2, "d/VA1234567892/config", 0x01);
    CHECK_EQ(local_zones_ready(), LOCAL_OK);
    uint8_t        z    = 0;
    const uint32_t hash = zone_view_config_hash();
    CHECK_EQ(local_zone_create("", &z), LOCAL_INVALID);
    CHECK(local_zone_create("Study", &z) == LOCAL_OK && z == 1);
    CHECK_EQ(local_zone_measuring(z, 1), LOCAL_NOT_IN_ZONE);
    CHECK_EQ(local_zone_assign(40, z), LOCAL_NO_DEVICE);
    CHECK_EQ(local_zone_assign(1, 7), LOCAL_NO_ZONE);
    CHECK(local_zone_assign(1, z) == LOCAL_OK && local_zone_assign(2, z) == LOCAL_OK);
    CHECK(zone_model_device(2)->zone == z && zone_model_room(z)->measuring == 1);
    CHECK_EQ(local_zone_measuring(z, 2), LOCAL_OK);
    CHECK_EQ(zone_model_room(z)->measuring, 2);
    CHECK(hash != zone_view_config_hash());
    CHECK_EQ(local_zone_rename(z, "Office"), LOCAL_OK);
    CHECK(strcmp(zone_model_room(z)->name, "Office") == 0);
    CHECK_EQ(local_zone_delete(z), LOCAL_HAS_DEVICES);
    int16_t c100 = 0;
    CHECK_EQ(local_device_offset(1, 1001), LOCAL_INVALID);
    CHECK_EQ(local_device_offset(1, -150), LOCAL_OK);
    CHECK(local_learn_offset(1, &c100) && c100 == -150);
    uint8_t other = 0;
    CHECK(local_zone_create("Hall", &other) == LOCAL_OK && local_zone_delete(other) == LOCAL_OK);
    CHECK(zone_model_room(other) == NULL);
}

int main(void) {
    test_reasons();
    test_schedule();
    test_schedule_now();
    test_time_zone();
    test_zones();
    return TEST_REPORT("test_local_configure");
}

#else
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
#endif
