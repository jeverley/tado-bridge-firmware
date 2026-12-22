/* Host test for framework/include/local.h: how a local protocol configures the home,
 * with no server and beside one. Built twice (tests/host/Makefile). With no
 * server it runs on the real coordinator, with the week test's flash and
 * the exchange test's ports; beside one it runs on the exchange alone, and links
 * nothing of the coordinator. */
#if FRAMEWORK_COORDINATOR
#define _DEFAULT_SOURCE
#include "local_configure.c" /* with its static functions */

#undef _DEFAULT_SOURCE
#define SCHEDULE_TEST_PART
#include "test_schedule.c"

/* Each reason reaches the protocol as itself. */
static void test_reasons(void) {
    static const enum local_rc W[] = {[SCHEDULE_OK]           = LOCAL_OK,
                                      [SCHEDULE_NO_ZONE]      = LOCAL_NO_ZONE,
                                      [SCHEDULE_NO_SCHEDULE]  = LOCAL_NO_SCHEDULE,
                                      [SCHEDULE_INVALID]      = LOCAL_INVALID,
                                      [SCHEDULE_NO_TIME_ZONE] = LOCAL_NO_TIME_ZONE,
                                      [SCHEDULE_BUSY]         = LOCAL_BUSY,
                                      [SCHEDULE_NOT_KEPT]     = LOCAL_NOT_KEPT};
    static const enum local_rc Z[] = {[ZONE_CONFIG_OK]           = LOCAL_OK,
                                      [ZONE_CONFIG_NO_ZONE]      = LOCAL_NO_ZONE,
                                      [ZONE_CONFIG_NO_DEVICE]    = LOCAL_NO_DEVICE,
                                      [ZONE_CONFIG_NOT_IN_ZONE]  = LOCAL_NOT_IN_ZONE,
                                      [ZONE_CONFIG_FULL]         = LOCAL_FULL,
                                      [ZONE_CONFIG_NAME]         = LOCAL_INVALID,
                                      [ZONE_CONFIG_HAS_DEVICES]  = LOCAL_HAS_DEVICES,
                                      [ZONE_CONFIG_WALL]         = LOCAL_WALL,
                                      [ZONE_CONFIG_UNKNOWN_KIND] = LOCAL_UNKNOWN_KIND,
                                      [ZONE_CONFIG_NOT_LEARNED]  = LOCAL_NOT_LEARNED,
                                      [ZONE_CONFIG_OFFSET]       = LOCAL_INVALID};
    for (unsigned i = 0; i < sizeof W / sizeof W[0]; i++) {
        CHECK_EQ(schedule_rc((enum schedule_rc)i), W[i]);
    }
    for (unsigned i = 0; i < sizeof Z / sizeof Z[0]; i++) {
        CHECK_EQ(zones_rc((enum zone_config_rc)i), Z[i]);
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
    CHECK(!local_schedule_changes_take(3));
    CHECK_EQ(local_schedule_set(3, w, n), LOCAL_OK);
    CHECK_EQ(local_schedule_get(3, got, &m), LOCAL_BUSY);
    CHECK(!local_schedule_changes_take(3)); /* nothing to read yet */
    seconds(3);
    CHECK(local_schedule_changes_take(3) && !local_schedule_changes_take(3) && !local_schedule_changes_take(4));
    CHECK(local_schedule_get(3, got, &m) == LOCAL_OK && m == n && memcmp(got, w, n) == 0);
    CHECK(is(3, 210)); /* and the room follows it */

    CHECK(local_schedule_until_changed_get(3, &on) == LOCAL_OK && !on);
    CHECK_EQ(local_schedule_until_changed_set(3, true), LOCAL_OK);
    CHECK(local_schedule_until_changed_get(3, &on) == LOCAL_OK && on);
    CHECK(local_schedule_changes_take(3));
    CHECK_EQ(local_schedule_until_changed_set(3, true), LOCAL_OK);
    CHECK(!local_schedule_changes_take(3)); /* no change */
    seconds(3);

    CHECK_EQ(local_schedule_clear(3), LOCAL_OK);
    CHECK(local_schedule_changes_take(3));
    CHECK_EQ(local_schedule_get(3, got, &m), LOCAL_NO_SCHEDULE);
    CHECK_EQ(local_schedule_clear(3), LOCAL_NO_SCHEDULE);
    seconds(3);
    CHECK(!local_schedule_changes_take(3)); /* its record went: nothing new */
}

static void test_schedule_now(void) {
    start(AT(0, 8, 0));
    struct local_schedule_now s;
    CHECK(local_schedule_now_get(3, &s) == LOCAL_OK && s.on && s.c100 == 2000 && !s.manual);
    uint8_t w[600];
    CHECK_EQ(local_schedule_count_get(), 0u);
    CHECK_EQ(local_schedule_set(3, w, pack(w, USUAL, 2)), LOCAL_OK);
    seconds(3);
    CHECK_EQ(local_schedule_count_get(), 1u);
    CHECK(local_schedule_now_get(3, &s) == LOCAL_OK && s.on && s.c100_known && s.c100 == 2100);
    wheel(2350); /* the schedule goes on under a manual change */
    CHECK(local_schedule_now_get(3, &s) == LOCAL_OK && s.manual && s.c100 == 2100);
}

static void test_time_zone(void) {
    char rule[LOCAL_TIME_ZONE_MAX];
    start(MONDAY);
    CHECK(local_time_zone_get(rule) == LOCAL_OK && strcmp(rule, LONDON) == 0);
    CHECK(local_time_zone_changes_take() && !local_time_zone_changes_take());
    CHECK_EQ(local_time_zone_set(LONDON, now_ms), LOCAL_OK);
    CHECK_EQ(local_time_zone_set("somewhere", now_ms), LOCAL_INVALID);
    CHECK(!local_time_zone_changes_take());
    CHECK_EQ(local_time_zone_set("CET-1CEST,M3.5.0,M10.5.0/3", now_ms), LOCAL_OK);
    CHECK(local_time_zone_changes_take());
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
    zone_reset();
    device_reset();
    zone_config_boot();
    port_gone = ~(uint64_t)0x06u; /* slots 1 and 2 alone */
    CHECK_EQ(local_zones_check(), LOCAL_UNKNOWN_KIND);
    /* Two valves that hold no document. */
    says(1, "d/VA1234567891/sen", 0x03);
    says(1, "d/VA1234567891/config", 0x01);
    says(2, "d/VA1234567892/sen", 0x03);
    says(2, "d/VA1234567892/config", 0x01);
    CHECK_EQ(local_zones_check(), LOCAL_OK);
    uint8_t        z    = 0;
    const uint32_t hash = local_layout_hash_get();
    CHECK_EQ(local_zone_create("", &z), LOCAL_INVALID);
    CHECK(local_zone_create("Study", &z) == LOCAL_OK && z == 1);
    CHECK_EQ(local_zone_measuring_set(z, 1), LOCAL_NOT_IN_ZONE);
    CHECK_EQ(local_device_zone_set(40, z), LOCAL_NO_DEVICE);
    CHECK_EQ(local_device_zone_set(1, 7), LOCAL_NO_ZONE);
    CHECK(local_device_zone_set(1, z) == LOCAL_OK && local_device_zone_set(2, z) == LOCAL_OK);
    CHECK(local_device_get(2)->zone == z && local_zone_get(z)->measuring == 1);
    CHECK_EQ(local_zone_measuring_set(z, 2), LOCAL_OK);
    CHECK_EQ(local_zone_get(z)->measuring, 2);
    CHECK(hash != local_layout_hash_get());
    CHECK_EQ(local_zone_name_set(z, "Office"), LOCAL_OK);
    CHECK(strcmp(local_zone_get(z)->name, "Office") == 0);
    CHECK_EQ(local_zone_delete(z), LOCAL_HAS_DEVICES);
    int16_t c100 = 0;
    CHECK_EQ(local_device_offset_set(1, 1001), LOCAL_INVALID);
    CHECK_EQ(local_device_offset_set(1, -150), LOCAL_OK);
    CHECK(local_device_offset_get(1, &c100) && c100 == -150);
    uint8_t other = 0;
    CHECK(local_zone_create("Hall", &other) == LOCAL_OK && local_zone_delete(other) == LOCAL_OK);
    CHECK(local_zone_get(other) == NULL);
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
#include "test_exchange.c"
#undef main

#include "local.h"

/* The cloud's writes to a zone tell its scheduled target. */
static void test_schedule_now(void) {
    struct local_schedule_now s;
    fresh();
    CHECK_EQ(local_schedule_now_get(3, &s), LOCAL_NO_ZONE);
    CHECK_EQ(local_schedule_now_get(0, &s), LOCAL_NO_ZONE);
    zone_add(3, "Lounge");
    CHECK(local_schedule_now_get(3, &s) == LOCAL_NOT_KNOWN && !s.on && !s.c100_known);
    cloud_room_write(5, 3, 0);
    CHECK(local_schedule_now_get(3, &s) == LOCAL_OK && s.on && s.c100_known && s.c100 == 2000);
    CHECK(!s.manual);
    /* A manual change to 19.0 stands over it. */
    cloud_room_write(5, 3, 2);
    CHECK(local_schedule_now_get(3, &s) == LOCAL_OK && s.manual && s.c100 == 2000);
    CHECK_EQ(local_zone_get(3)->target_c100, 1900);
    zone_hot_water_add();
    CHECK_EQ(local_schedule_now_get(0, &s), LOCAL_NOT_KNOWN);
}

int main(void) {
    test_schedule_now();
    uint8_t w[LOCAL_SCHEDULE_MAX] = {0x7F, 1}, z = 77;
    char    rule[LOCAL_TIME_ZONE_MAX] = "x";
    size_t  n                         = 5;
    bool    on                        = true;
    local_schedule_block_put(w + 2, 0, 200);
    CHECK(!LOCAL_CONFIGURABLE);
    CHECK_EQ(local_schedule_set(3, w, 5), LOCAL_NOT_HERE);
    CHECK(local_schedule_get(3, w, &n) == LOCAL_NOT_KNOWN && n == 0);
    CHECK_EQ(local_schedule_clear(3), LOCAL_NOT_HERE);
    CHECK_EQ(local_schedule_until_changed_set(3, true), LOCAL_NOT_HERE);
    CHECK(local_schedule_until_changed_get(3, &on) == LOCAL_NOT_KNOWN && !on);
    CHECK(!local_schedule_changes_take(3) && !local_time_zone_changes_take());
    CHECK_EQ(local_schedule_count_get(), 0u);
    CHECK_EQ(local_time_zone_set("GMT0", 1), LOCAL_NOT_HERE);
    CHECK(local_time_zone_get(rule) == LOCAL_NOT_KNOWN && rule[0] == '\0');
    CHECK_EQ(local_zones_check(), LOCAL_NOT_HERE);
    CHECK(local_zone_create("Study", &z) == LOCAL_NOT_HERE && z == 77);
    CHECK_EQ(local_zone_name_set(1, "Study"), LOCAL_NOT_HERE);
    CHECK_EQ(local_zone_delete(1), LOCAL_NOT_HERE);
    CHECK_EQ(local_device_zone_set(1, 1), LOCAL_NOT_HERE);
    CHECK_EQ(local_zone_measuring_set(1, 1), LOCAL_NOT_HERE);
    CHECK_EQ(local_device_offset_set(1, 0), LOCAL_NOT_HERE);
    return TEST_REPORT("test_local_configure beside a server");
}
#endif
