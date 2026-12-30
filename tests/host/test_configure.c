/* Host test for bridge/include/bridge.h: how a local protocol configures the home,
 * with no server and beside one. Built twice (tests/host/Makefile). With no
 * server it runs on the real coordinator, with the week test's flash and
 * the exchange test's ports; beside one it runs on the exchange alone, and links
 * nothing of the coordinator. */
#if BRIDGE_COORDINATOR
#define _DEFAULT_SOURCE
#include "bridge_configure.c" /* with its static functions */

#undef _DEFAULT_SOURCE
#define SCHEDULE_TEST_PART
#include "test_schedule.c"

/* Each reason reaches the protocol as itself. */
static void test_reasons(void) {
    static const enum bridge_rc W[] = {[SCHEDULE_OK]           = BRIDGE_OK,
                                      [SCHEDULE_NO_ZONE]      = BRIDGE_NO_ZONE,
                                      [SCHEDULE_NO_SCHEDULE]  = BRIDGE_NO_SCHEDULE,
                                      [SCHEDULE_INVALID]      = BRIDGE_INVALID,
                                      [SCHEDULE_NO_TIME_ZONE] = BRIDGE_NO_TIME_ZONE,
                                      [SCHEDULE_BUSY]         = BRIDGE_BUSY,
                                      [SCHEDULE_NOT_KEPT]     = BRIDGE_NOT_KEPT};
    static const enum bridge_rc Z[] = {[ZONE_CONFIG_OK]           = BRIDGE_OK,
                                      [ZONE_CONFIG_NO_ZONE]      = BRIDGE_NO_ZONE,
                                      [ZONE_CONFIG_NO_DEVICE]    = BRIDGE_NO_DEVICE,
                                      [ZONE_CONFIG_NOT_IN_ZONE]  = BRIDGE_NOT_IN_ZONE,
                                      [ZONE_CONFIG_FULL]         = BRIDGE_FULL,
                                      [ZONE_CONFIG_NAME]         = BRIDGE_INVALID,
                                      [ZONE_CONFIG_HAS_DEVICES]  = BRIDGE_HAS_DEVICES,
                                      [ZONE_CONFIG_HAS_THERMOSTAT] = BRIDGE_HAS_THERMOSTAT,
                                      [ZONE_CONFIG_NEEDS_ZONE]   = BRIDGE_NEEDS_ZONE,
                                      [ZONE_CONFIG_UNKNOWN_KIND] = BRIDGE_UNKNOWN_KIND,
                                      [ZONE_CONFIG_OFFSET]       = BRIDGE_INVALID,
                                      [ZONE_CONFIG_NO_NETWORK]   = BRIDGE_NO_NETWORK,
                                      [ZONE_CONFIG_CONTROLLER]   = BRIDGE_INVALID,
                                      [ZONE_CONFIG_NOT_FOR_ZONE] = BRIDGE_NOT_FOR_ZONE,
                                      [ZONE_CONFIG_CONTROLLER_NOT_KNOWN] = BRIDGE_CONTROLLER_NOT_KNOWN,
                                      [ZONE_CONFIG_CONTROLLER_NOT_READY] = BRIDGE_CONTROLLER_NOT_READY,
                                      [ZONE_CONFIG_INVALID]          = BRIDGE_INVALID,
                                      [ZONE_CONFIG_CONTROLLERS_FULL] = BRIDGE_CONTROLLERS_FULL};
    for (unsigned i = 0; i < sizeof W / sizeof W[0]; i++) {
        CHECK_EQ(schedule_rc((enum schedule_rc)i), W[i]);
    }
    for (unsigned i = 0; i < sizeof Z / sizeof Z[0]; i++) {
        CHECK_EQ(zones_rc((enum zone_config_rc)i), Z[i]);
    }
}

static void test_schedule(void) {
    start(AT(0, 8, 0));
    uint8_t w[600], got[BRIDGE_SCHEDULE_MAX];
    size_t  n = pack(w, USUAL, 2), m;
    uint32_t ends;
    CHECK(BRIDGE_CONFIGURABLE);
    CHECK_EQ(bridge_schedule_get(3, got, &m), BRIDGE_NO_SCHEDULE);
    CHECK_EQ(bridge_schedule_ends_get(3, &ends), BRIDGE_NO_SCHEDULE);
    CHECK_EQ(bridge_schedule_set(9, w, n), BRIDGE_NO_ZONE);
    CHECK_EQ(bridge_schedule_set(3, w, n - 1u), BRIDGE_INVALID);
    CHECK(!bridge_schedule_changes_take(3));
    CHECK_EQ(bridge_schedule_set(3, w, n), BRIDGE_OK);
    CHECK_EQ(bridge_schedule_get(3, got, &m), BRIDGE_BUSY);
    CHECK(!bridge_schedule_changes_take(3)); /* nothing to read yet */
    seconds(3);
    CHECK(bridge_schedule_changes_take(3) && !bridge_schedule_changes_take(3) && !bridge_schedule_changes_take(4));
    CHECK(bridge_schedule_get(3, got, &m) == BRIDGE_OK && m == n && memcmp(got, w, n) == 0);
    CHECK(is(3, 210)); /* and the zone follows it */

    CHECK(bridge_schedule_ends_get(3, &ends) == BRIDGE_OK && ends == BRIDGE_ENDS_NEXT);
    CHECK_EQ(bridge_schedule_ends_set(3, 3600), BRIDGE_OK);
    CHECK(bridge_schedule_ends_get(3, &ends) == BRIDGE_OK && ends == 3600);
    CHECK(bridge_schedule_changes_take(3));
    CHECK_EQ(bridge_schedule_ends_set(3, 3600), BRIDGE_OK);
    CHECK(!bridge_schedule_changes_take(3)); /* no change */
    seconds(3);

    CHECK_EQ(bridge_schedule_clear(3), BRIDGE_OK);
    CHECK(bridge_schedule_changes_take(3));
    CHECK_EQ(bridge_schedule_get(3, got, &m), BRIDGE_NO_SCHEDULE);
    CHECK_EQ(bridge_schedule_clear(3), BRIDGE_NO_SCHEDULE);
    seconds(3);
    CHECK(!bridge_schedule_changes_take(3)); /* its record went: nothing new */
}

static void test_schedule_now(void) {
    start(AT(0, 8, 0));
    struct bridge_schedule_now s;
    CHECK(bridge_schedule_now_get(3, &s) == BRIDGE_OK && s.on && s.c100 == 2000 && !s.manual);
    uint8_t w[600];
    CHECK_EQ(bridge_schedule_count_get(), 0u);
    CHECK_EQ(bridge_schedule_set(3, w, pack(w, USUAL, 2)), BRIDGE_OK);
    seconds(3);
    CHECK_EQ(bridge_schedule_count_get(), 1u);
    CHECK(bridge_schedule_now_get(3, &s) == BRIDGE_OK && s.on && s.c100_known && s.c100 == 2100);
    wheel(2350); /* the schedule goes on under a manual change */
    CHECK(bridge_schedule_now_get(3, &s) == BRIDGE_OK && s.manual && s.c100 == 2100 && !s.due);
    /* A block began that ends it, and is not sent while a command waits. */
    skip_to(AT(0, 8, 59));
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2300, false, now_ms / 1000u));
    skip_to(AT(0, 9, 0));
    second();
    CHECK(bridge_schedule_now_get(3, &s) == BRIDGE_OK && s.manual && s.c100 == 2100 && s.due);
    confirm(5);
    second();
    CHECK(bridge_schedule_now_get(3, &s) == BRIDGE_OK && !s.manual && s.c100 == 1600 && !s.due);
}

static void test_time_zone(void) {
    char rule[BRIDGE_TIME_ZONE_MAX];
    start(MONDAY);
    CHECK(bridge_time_zone_get(rule) == BRIDGE_OK && strcmp(rule, LONDON) == 0);
    CHECK(bridge_time_zone_changes_take() && !bridge_time_zone_changes_take());
    CHECK_EQ(bridge_time_zone_set(LONDON, now_ms), BRIDGE_OK);
    CHECK_EQ(bridge_time_zone_set("somewhere", now_ms), BRIDGE_INVALID);
    CHECK(!bridge_time_zone_changes_take());
    CHECK_EQ(bridge_time_zone_set("CET-1CEST,M3.5.0,M10.5.0/3", now_ms), BRIDGE_OK);
    CHECK(bridge_time_zone_changes_take());
    /* Its local time, an hour ahead of UTC on a Monday in winter; not before the bridge has the time. */
    uint8_t  day;
    uint16_t minute;
    utc_clock_reset();
    CHECK(!bridge_time_local_get(now_ms, &day, &minute));
    CHECK(utc_clock_set(1800230400u + 23u * 3600u + 30u * 60u, now_ms));
    CHECK(bridge_time_local_get(now_ms + 60000u, &day, &minute) && day == 1u && minute == 31u);
    boot(); /* kept */
    CHECK(bridge_time_zone_get(rule) == BRIDGE_OK && strcmp(rule, "CET-1CEST,M3.5.0,M10.5.0/3") == 0);
    memset(&kvs, 0, sizeof kvs);
    boot();
    CHECK(bridge_time_zone_get(rule) == BRIDGE_NO_TIME_ZONE && rule[0] == '\0');
    CHECK(!bridge_time_local_get(now_ms, &day, &minute));
    uint8_t w[600];
    CHECK_EQ(bridge_schedule_set(3, w, pack(w, USUAL, 2)), BRIDGE_NO_TIME_ZONE);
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
    CHECK_EQ(bridge_zones_check(), BRIDGE_OK);
    /* Two valves that hold no document. */
    says(1, "d/VA1234567891/sen", 0x03);
    says(1, "d/VA1234567891/config", 0x01);
    says(2, "d/VA1234567892/sen", 0x03);
    says(2, "d/VA1234567892/config", 0x01);
    CHECK_EQ(bridge_zones_check(), BRIDGE_OK);
    uint8_t        z    = 0;
    const uint32_t hash = bridge_layout_hash_get();
    CHECK_EQ(bridge_zone_create("", 1, &z), BRIDGE_INVALID);
    CHECK_EQ(bridge_device_offset_set(1, -150), BRIDGE_NEEDS_ZONE);
    CHECK_EQ(bridge_zone_create("Study", 40, &z), BRIDGE_NO_DEVICE);
    CHECK(bridge_zone_create("Study", 1, &z) == BRIDGE_OK && z == 1);
    CHECK_EQ(bridge_zone_measuring_set(z, 2), BRIDGE_NOT_IN_ZONE);
    CHECK_EQ(bridge_device_zone_set(40, z), BRIDGE_NO_DEVICE);
    CHECK_EQ(bridge_device_zone_set(1, 7), BRIDGE_NO_ZONE);
    CHECK(bridge_device_zone_set(1, z) == BRIDGE_OK && bridge_device_zone_set(2, z) == BRIDGE_OK);
    CHECK(bridge_device_get(2)->zone == z && bridge_zone_get(z)->measuring == 1);
    CHECK_EQ(bridge_zone_measuring_set(z, 2), BRIDGE_OK);
    CHECK_EQ(bridge_zone_get(z)->measuring, 2);
    CHECK(hash != bridge_layout_hash_get());
    CHECK_EQ(bridge_zone_name_set(z, "Office"), BRIDGE_OK);
    CHECK(strcmp(bridge_zone_get(z)->name, "Office") == 0);
    CHECK_EQ(bridge_zone_delete(z), BRIDGE_HAS_DEVICES);
    int16_t c100 = 0;
    CHECK_EQ(bridge_device_offset_set(1, 1001), BRIDGE_INVALID);
    CHECK_EQ(bridge_device_offset_set(1, -150), BRIDGE_OK);
    CHECK(bridge_device_offset_get(1, &c100) && c100 == -150);
    uint8_t other = 0;
    CHECK_EQ(bridge_zone_create("Hall", 2, &other), BRIDGE_OK);
    CHECK_EQ(bridge_device_zone_set(2, z), BRIDGE_OK);
    CHECK(bridge_zone_get(other) == NULL);
}

/* A wall thermostat that the owner says is wired, in a home that never had a
 * server: all of it comes from the owner. */
static void test_wired(void) {
    uint8_t  dev = 0, c = 0, needs = 0;
    uint16_t id    = 0;
    bool     wired = false;
    start(MONDAY);
    zone_reset();
    device_reset();
    system_reset();
    memset(&kvs, 0, sizeof kvs);
    zone_config_boot();
    port_gone = ~(uint64_t)0x06u;
    says(1, "d/VA1234567891/sen", 0x03);
    says(1, "d/VA1234567891/config", 0x01);
    says(2, "d/RU1234567892/sen", 0x03);
    says(2, "d/RU1234567892/config", 0x01);
    CHECK(bridge_device_controls_get(2, &wired) == BRIDGE_OK && wired); /* with no receiver */
    CHECK_EQ(bridge_device_controls_set(1, true), BRIDGE_INVALID);
    CHECK_EQ(bridge_device_controls_set(9, true), BRIDGE_NO_DEVICE);
    CHECK(bridge_device_controls_set(2, true) == BRIDGE_NEEDS_ZONE
          && bridge_controller_interface_set(2, 71) == BRIDGE_NEEDS_ZONE);
    /* The home's number comes with its first zone. */
    uint8_t z = 0, y = 0;
    CHECK_EQ(bridge_zone_create("Hall", 2, &z), BRIDGE_OK);
    CHECK_EQ(bridge_device_controls_set(2, true), BRIDGE_OK);
    CHECK(bridge_device_controls_get(2, &wired) == BRIDGE_OK && wired);
    CHECK(bridge_controller_interface_get(2, &id) == BRIDGE_NOT_KNOWN
          && bridge_controller_water_max_get(2, &c) == BRIDGE_OK && c == BRIDGE_WATER_MAX_NONE
          && bridge_hot_water_device_get(&dev) == BRIDGE_NOT_KNOWN);
    CHECK(bridge_device_needs_get(2, &needs) == BRIDGE_OK
          && needs
                 == (BRIDGE_DEVICE_NEEDS_INTERFACE | BRIDGE_DEVICE_NEEDS_HOT_WATER));
    static const uint16_t bad[] = {0, 2, 112, 200, 202, 0x7FFF, 71 + 256};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK_EQ(bridge_controller_interface_set(2, bad[i]), BRIDGE_INVALID);
    }
    CHECK_EQ(bridge_controller_interface_set(2, 71), BRIDGE_OK);
    CHECK(bridge_controller_interface_get(2, &id) == BRIDGE_OK && id == 71);
    CHECK(bridge_controller_water_max_set(2, 29) == BRIDGE_INVALID
          && bridge_controller_water_max_set(2, 76) == BRIDGE_INVALID);
    CHECK(bridge_controller_water_max_set(2, 75) == BRIDGE_OK
          && bridge_controller_water_max_set(2, 30) == BRIDGE_OK);
    CHECK(bridge_controller_water_max_get(2, &c) == BRIDGE_OK && c == 30);
    CHECK_EQ(bridge_hot_water_device_set(1), BRIDGE_INVALID);
    CHECK_EQ(bridge_hot_water_control_set(1), BRIDGE_INVALID);
    CHECK_EQ(bridge_hot_water_device_set(2), BRIDGE_OK);
    CHECK(bridge_hot_water_device_get(&dev) == BRIDGE_OK && dev == 2);
    CHECK(bridge_hot_water_control_get(&dev) == BRIDGE_OK && dev == BRIDGE_DEVICE_NONE);
    CHECK(strcmp(bridge_hot_water_name_get(), "Hot water") == 0);
    CHECK(bridge_hot_water_name_set("") == BRIDGE_INVALID
          && bridge_hot_water_name_set("Tank") == BRIDGE_OK);
    CHECK(strcmp(bridge_hot_water_name_get(), "Tank") == 0);
    CHECK_EQ(bridge_zone_create("Loft", 1, &y), BRIDGE_OK);
    CHECK(bridge_device_needs_get(2, &needs) == BRIDGE_OK && needs == 0);
    CHECK(bridge_device_is_due(2) && bridge_device_offset_set(1, 10) == BRIDGE_OK);
    /* A device that pairs, and the zone that it gets. */
    port_gone = ~(uint64_t)0x86u;
    zone_config_device_paired(7);
    CHECK_EQ(bridge_device_wait_get(7), BRIDGE_WAIT_NOT_KNOWN);
    CHECK(!bridge_zone_is_new(y) && bridge_zone_new_clear(y) == BRIDGE_OK);
    says(7, "d/SU1234567897/sen", 0x03);
    zone_config_poll(1000);
    const uint8_t own = bridge_device_get(7)->zone;
    CHECK(own != 0 && bridge_device_wait_get(7) == BRIDGE_WAIT_NONE && bridge_zone_is_new(own));
    CHECK(strcmp(bridge_zone_get(own)->name, "Zone 3") == 0);
    CHECK(bridge_zone_new_clear(own) == BRIDGE_OK && !bridge_zone_is_new(own));
    CHECK_EQ(bridge_zone_new_clear(BRIDGE_ZONE_NUMBER_MAX), BRIDGE_NO_ZONE);
}

int main(void) {
    test_reasons();
    test_wired();
    test_schedule();
    test_schedule_now();
    test_time_zone();
    test_zones();
    return TEST_REPORT("test_configure");
}

#else
#define main feed_main
int feed_main(void);
#include "test_exchange.c"
#undef main

#include "bridge.h"

/* The cloud's writes to a zone tell its scheduled target. */
static void test_schedule_now(void) {
    struct bridge_schedule_now s;
    fresh();
    CHECK_EQ(bridge_schedule_now_get(3, &s), BRIDGE_NO_ZONE);
    CHECK_EQ(bridge_schedule_now_get(0, &s), BRIDGE_NO_ZONE);
    zone_add(3, "Lounge");
    CHECK(bridge_schedule_now_get(3, &s) == BRIDGE_NOT_KNOWN && !s.on && !s.c100_known);
    cloud_zone_write(5, 3, 0);
    CHECK(bridge_schedule_now_get(3, &s) == BRIDGE_OK && s.on && s.c100_known && s.c100 == 2000);
    CHECK(!s.manual);
    /* A manual change to 19.0 stands over it. */
    cloud_zone_write(5, 3, 2);
    CHECK(bridge_schedule_now_get(3, &s) == BRIDGE_OK && s.manual && s.c100 == 2000);
    CHECK_EQ(bridge_zone_get(3)->target_c100, 1900);
    zone_hot_water_add();
    CHECK_EQ(bridge_schedule_now_get(0, &s), BRIDGE_NOT_KNOWN);
}

int main(void) {
    test_schedule_now();
    uint8_t w[BRIDGE_SCHEDULE_MAX] = {0x7F, 1}, z = 77;
    char    rule[BRIDGE_TIME_ZONE_MAX] = "x";
    size_t  n                         = 5;
    uint32_t ends                       = 5;
    bool    on                        = true;
    bridge_schedule_block_put(w + 2, 0, 200);
    CHECK(!BRIDGE_CONFIGURABLE);
    CHECK_EQ(bridge_schedule_set(3, w, 5), BRIDGE_NOT_HERE);
    CHECK(bridge_schedule_get(3, w, &n) == BRIDGE_NOT_KNOWN && n == 0);
    CHECK_EQ(bridge_schedule_clear(3), BRIDGE_NOT_HERE);
    CHECK_EQ(bridge_schedule_ends_set(3, BRIDGE_ENDS_NEVER), BRIDGE_NOT_HERE);
    CHECK(bridge_schedule_ends_get(3, &ends) == BRIDGE_NOT_KNOWN && ends == BRIDGE_ENDS_NEXT);
    CHECK(!bridge_schedule_changes_take(3) && !bridge_time_zone_changes_take());
    CHECK_EQ(bridge_schedule_count_get(), 0u);
    CHECK_EQ(bridge_time_zone_set("GMT0", 1), BRIDGE_NOT_HERE);
    uint8_t  day;
    uint16_t minute;
    CHECK(!bridge_time_local_get(1, &day, &minute));
    CHECK(bridge_time_zone_get(rule) == BRIDGE_NOT_KNOWN && rule[0] == '\0');
    CHECK_EQ(bridge_zones_check(), BRIDGE_NOT_HERE);
    CHECK(bridge_zone_create("Study", 1, &z) == BRIDGE_NOT_HERE && z == 77);
    CHECK_EQ(bridge_zone_name_set(1, "Study"), BRIDGE_NOT_HERE);
    CHECK_EQ(bridge_zone_delete(1), BRIDGE_NOT_HERE);
    CHECK_EQ(bridge_device_zone_set(1, 1), BRIDGE_NOT_HERE);
    CHECK_EQ(bridge_zone_measuring_set(1, 1), BRIDGE_NOT_HERE);
    CHECK_EQ(bridge_device_offset_set(1, 0), BRIDGE_NOT_HERE);
    uint16_t id = 5;
    CHECK_EQ(bridge_device_controls_set(1, true), BRIDGE_NOT_HERE);
    CHECK_EQ(bridge_controller_interface_set(2, 71), BRIDGE_NOT_HERE);
    CHECK_EQ(bridge_controller_water_max_set(2, 48), BRIDGE_NOT_HERE);
    CHECK_EQ(bridge_hot_water_device_set(1), BRIDGE_NOT_HERE);
    CHECK_EQ(bridge_hot_water_control_set(1), BRIDGE_NOT_HERE);
    CHECK_EQ(bridge_hot_water_name_set("Tank"), BRIDGE_NOT_HERE);
    CHECK(strcmp(bridge_hot_water_name_get(), "Hot water") == 0);
    z = 1;
    CHECK(bridge_device_controls_get(1, &on) == BRIDGE_NOT_KNOWN && !on);
    CHECK(bridge_controller_interface_get(2, &id) == BRIDGE_NOT_KNOWN && id == 0);
    CHECK(bridge_controller_water_max_get(2, &z) == BRIDGE_NOT_KNOWN && z == 0);
    CHECK(bridge_hot_water_device_get(&z) == BRIDGE_NOT_KNOWN && z == BRIDGE_DEVICE_NONE);
    CHECK(bridge_hot_water_control_get(&z) == BRIDGE_NOT_KNOWN && z == BRIDGE_DEVICE_NONE);
    CHECK(bridge_device_needs_get(2, &z) == BRIDGE_NOT_HERE && z == 0);
    CHECK(bridge_device_wait_get(1) == BRIDGE_WAIT_NONE && !bridge_zone_is_new(3));
    CHECK_EQ(bridge_zone_new_clear(3), BRIDGE_NOT_HERE);
    return TEST_REPORT("test_configure beside a server");
}
#endif
