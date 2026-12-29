/* Host tests for the model (bridge/model/device.h, model/zone.h):
 * one copy of each value, change bits only on a change, where a zone's values
 * come from, commands, names, serials, batteries and the configuration
 * hash. */
#include "bridge_internal.h"
#include "model/device_slot.h"
#include "model/device.h"
#include "model/zone.h"

#include "test.h"

#include <stdio.h>
#include <string.h>

/* --- Ports and stand-ins ------------------------------------------------------------ */
static struct {
    unsigned          n;
    uint8_t           zone;
    enum bridge_command what;
    int32_t           value;
    bool              refuse;
} cmd;

/* The device list's serials (bridge/model/device_slot.c): kept
 * here across fresh(), as the device list keeps them across a restart. */
static uint8_t port_serials[BRIDGE_DEVICES_MAX][8];
void           device_slot_serial_get(uint8_t dev, uint8_t packed[8]) {
    memcpy(packed, port_serials[dev < BRIDGE_DEVICES_MAX ? dev : 0], 8);
    if (dev >= BRIDGE_DEVICES_MAX) {
        memset(packed, 0, 8);
    }
}
void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]) {
    if (dev < BRIDGE_DEVICES_MAX) {
        memcpy(port_serials[dev], packed, 8);
    }
}

bool command_send(uint8_t zone, enum bridge_command what, int32_t value) {
    cmd.n++;
    cmd.zone  = zone;
    cmd.what  = what;
    cmd.value = value;
    return !cmd.refuse;
}

/* --- Zones ----------------------------------------------------------------------------- */
static void test_zones(void) {
    zone_reset();
    device_reset();
    CHECK(zone_add(0, "none") == NULL);
    CHECK(zone_add(BRIDGE_ZONE_NUMBER_MAX + 1u, "too high") == NULL);
    struct bridge_zone *r = zone_add(3, "Living room");
    CHECK(r && r->zone == 3 && strcmp(r->name, "Living room") == 0);
    CHECK(r->measuring == BRIDGE_DEVICE_NONE && r->demand == 0 && !r->heating && r->gen == 0);
    CHECK(zone_add(3, "Lounge") == r && strcmp(r->name, "Lounge") == 0);
    /* A long name is cut to BRIDGE_ZONE_NAME_MAX - 1 characters. */
    r = zone_add(4, "A zone with a name far too long for the tado app");
    CHECK(r && strlen(r->name) == BRIDGE_ZONE_NAME_MAX - 1u);
    for (uint8_t z = 5; z < 5 + BRIDGE_ZONES_MAX - 2u; z++) {
        CHECK(zone_add(z, "Zone") != NULL);
    }
    CHECK(bridge_zone_get(0) == NULL && bridge_zone_slot_get(BRIDGE_ZONES_MAX) == NULL);
    /* Full: a zone with no device gives up its slot, which flips its
     * generation so the new zone gets other aids. Zone 3 has a device and
     * keeps its slot. */
    CHECK(device_zone_set(0, 3, BRIDGE_KIND_VALVE));
    CHECK(bridge_zone_slot_get(0)->zone == 3 && bridge_zone_slot_get(1)->zone == 4);
    r = zone_add(90, "Attic");
    CHECK(r == bridge_zone_slot_get(1) && r->zone == 90 && r->gen == 1);
    CHECK(bridge_zone_get(4) == NULL && bridge_zone_get(3) != NULL);
    /* No room left without a device: refused. */
    for (uint8_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        device_zone_set((uint8_t)(1u + i), bridge_zone_slot_get(i)->zone, BRIDGE_KIND_SENSOR);
    }
    CHECK(zone_add(91, "One too many") == NULL);
    CHECK(bridge_zone_get(91) == NULL);
    /* Shown: a zone with a device, under its slot. */
    CHECK(bridge_zone_is_shown(0) && bridge_zone_is_shown(1));
    CHECK(!bridge_zone_is_shown(BRIDGE_ZONES_MAX));
    zone_reset();
    device_reset();
    zone_add(2, "Hall");
    CHECK(!bridge_zone_is_shown(0)); /* no devices */
    device_zone_set(5, 2, BRIDGE_KIND_WALL);
    CHECK(bridge_zone_is_shown(0));
}

static void test_zone_changes(void) {
    zone_reset();
    device_reset();
    zone_add(2, "Bedroom");
    CHECK_EQ(bridge_zone_changes_take(0), 0);
    CHECK(zone_target_set(2, 2000) && bridge_zone_changes_take(0) == 0); /* the starting value */
    CHECK(zone_target_set(2, 2100) && zone_mode_set(2, false));
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_TARGET | BRIDGE_CHANGE_MODE);
    CHECK_EQ(bridge_zone_changes_take(0), 0);
    CHECK(!zone_target_set(9, 1000)); /* unknown zone */
    CHECK(!zone_measuring_set(9, 0) && !zone_temp_set(9, 2000));
    CHECK_EQ(bridge_zone_changes_take(BRIDGE_ZONES_MAX), 0);

    CHECK(bridge_hot_water_get() == NULL && !zone_hot_water_set(true));
    zone_hot_water_add();
    CHECK(zone_hot_water_set(true) && bridge_hot_water_changes_take() == BRIDGE_CHANGE_ON);
    CHECK(zone_hot_water_set(true) && bridge_hot_water_changes_take() == 0);
}

/* A zone's temperature, humidity and demand: from its measuring device,
 * else the zone's own temperature, else its first device in slot order
 * (bridge/model/device.h). A zone's change bits are its own, apart from
 * its devices'. */
static void test_zone_values(void) {
    zone_reset();
    device_reset();
    zone_add(4, "Lounge");
    const struct bridge_zone *r = bridge_zone_get(4);
    device_zone_set(0, 4, BRIDGE_KIND_VALVE);
    device_zone_set(1, 4, BRIDGE_KIND_VALVE);
    device_zone_set(2, 4, BRIDGE_KIND_WALL);
    CHECK_EQ(bridge_zone_temp_source_get(4), BRIDGE_TEMP_FROM_NONE);
    CHECK_EQ(bridge_zone_temp_source_get(9), BRIDGE_TEMP_FROM_NONE);
    CHECK(!(r->flags & BRIDGE_ZONE_HAS_TEMP) && bridge_zone_changes_take(0) == 0);

    /* No owner known: the first device with a reading. */
    CHECK(device_temp_set(1, 1750));
    CHECK(r->temp_c100 == 1750 && bridge_zone_temp_source_get(4) == BRIDGE_TEMP_FROM_MEMBER);
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_TEMP);
    CHECK_EQ(bridge_device_changes_take(1), BRIDGE_CHANGE_TEMP);
    CHECK(device_temp_set(0, 1690) && r->temp_c100 == 1690); /* slot 0 comes first */
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_TEMP);
    /* A reading of another device changes nothing of the zone's. */
    CHECK(device_temp_set(1, 1800) && bridge_zone_changes_take(0) == 0);
    CHECK_EQ(bridge_device_changes_take(1), BRIDGE_CHANGE_TEMP);
    /* The zone's own temperature comes before a member's... */
    CHECK(zone_temp_set(4, 2010) && r->temp_c100 == 2010);
    CHECK_EQ(bridge_zone_temp_source_get(4), BRIDGE_TEMP_FROM_ZONE);
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_TEMP);
    /* ... and the measuring device's before both. */
    CHECK(zone_measuring_set(4, 2));
    CHECK(r->measuring == 2 && r->temp_c100 == 2010); /* it has no reading yet */
    CHECK(device_temp_set(2, 2050) && r->temp_c100 == 2050);
    CHECK_EQ(bridge_zone_temp_source_get(4), BRIDGE_TEMP_FROM_MEASURING);
    CHECK(device_humidity_set(1, 6100) && r->humidity_p100 == 6100); /* none from 2 yet */
    CHECK(device_humidity_set(2, 5800) && r->humidity_p100 == 5800);
    CHECK(device_humidity_set(1, 6200) && r->humidity_p100 == 5800);
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_TEMP | BRIDGE_CHANGE_HUMIDITY);
    /* The owner changes: the new one's readings. */
    CHECK(zone_measuring_set(4, 0) && r->temp_c100 == 1690 && r->humidity_p100 == 6200);
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_TEMP | BRIDGE_CHANGE_HUMIDITY);
    /* The measuring device leaves the zone: the zone's own temperature
     * again; the humidity keeps the last reading. */
    CHECK(device_zone_set(0, 6, BRIDGE_KIND_VALVE));
    CHECK(r->temp_c100 == 2010 && bridge_zone_temp_source_get(4) == BRIDGE_TEMP_FROM_ZONE);
    CHECK_EQ(r->humidity_p100, 6200);
    (void)bridge_zone_changes_take(0);

    /* Demand: the owner's; with none known, any device's, as each repeats
     * the zone's. Heating is a demand above 0. */
    zone_reset();
    device_reset();
    zone_add(4, "Lounge");
    device_zone_set(0, 4, BRIDGE_KIND_VALVE);
    device_zone_set(1, 4, BRIDGE_KIND_VALVE);
    (void)bridge_zone_changes_take(0);
    CHECK(bridge_device_get(0)->demand == BRIDGE_DEMAND_NONE);
    CHECK(device_demand_set(1, 40) && r->demand == 40 && r->heating);
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_DEMAND | BRIDGE_CHANGE_HEATING);
    CHECK_EQ(bridge_device_changes_take(1), 0); /* a device's demand raises nothing */
    CHECK(device_demand_set(1, 55) && bridge_zone_changes_take(0) == BRIDGE_CHANGE_DEMAND);
    CHECK(zone_measuring_set(4, 0)); /* the owner has not reported: the last stays */
    CHECK(r->demand == 55 && bridge_zone_changes_take(0) == 0);
    CHECK(device_demand_set(0, 0) && r->demand == 0 && !r->heating);
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_DEMAND | BRIDGE_CHANGE_HEATING);
    CHECK(device_demand_set(1, 90) && r->demand == 0); /* not the owner */
    CHECK_EQ(bridge_device_get(1)->demand, 90);               /* kept all the same */
    CHECK(device_demand_set(0, 250) && r->demand == 100);
    CHECK(!device_demand_set(BRIDGE_DEVICES_MAX, 10));
    CHECK(device_clear(0) && bridge_device_get(0)->demand == BRIDGE_DEMAND_NONE);

    /* Devices that reported before their zone came: the zone takes their
     * values when it is made. */
    zone_reset();
    device_reset();
    device_zone_set(3, 8, BRIDGE_KIND_SENSOR);
    device_temp_set(3, 1920);
    device_demand_set(3, 12);
    r = zone_add(8, "Study");
    CHECK(r->temp_c100 == 1920 && r->demand == 12 && r->heating);
}

static void test_commands(void) {
    zone_reset();
    device_reset();
    zone_add(2, "Bedroom");
    memset(&cmd, 0, sizeof cmd);
    CHECK(bridge_command_send(2, BRIDGE_COMMAND_TARGET, 2250));
    CHECK(cmd.n == 1 && cmd.zone == 2 && cmd.what == BRIDGE_COMMAND_TARGET && cmd.value == 2250);
    /* The model takes it at once: a read sees it, controllers are told. */
    CHECK_EQ(bridge_zone_get(2)->target_c100, 2250);
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_TARGET);
    /* The same value again still goes out: the devices may not have it. */
    CHECK(bridge_command_send(2, BRIDGE_COMMAND_TARGET, 2250) && cmd.n == 2);
    CHECK(!bridge_command_send(7, BRIDGE_COMMAND_MODE, 1) && cmd.n == 2);
    CHECK(!bridge_command_send(0, BRIDGE_COMMAND_TARGET, 2000)
          && cmd.n == 2); /* zone 0 is no zone */
    CHECK(!bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1) && cmd.n == 2);   /* no hot water */
    zone_hot_water_add();
    CHECK(bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1) && cmd.n == 3 && cmd.zone == 0);
    CHECK(!bridge_command_send(2, BRIDGE_COMMAND_HOT_WATER, 1) && cmd.n == 3);
    /* A command the port cannot send fails, and a read gives the value the
     * devices still have. */
    (void)bridge_zone_changes_take(0);
    (void)bridge_hot_water_changes_take();
    cmd.refuse = true;
    CHECK(!bridge_command_send(2, BRIDGE_COMMAND_TARGET, 1900) && cmd.n == 4);
    CHECK_EQ(bridge_zone_get(2)->target_c100, 2250);
    bool heat = bridge_zone_get(2)->heat;
    CHECK(!bridge_command_send(2, BRIDGE_COMMAND_MODE, !heat) && bridge_zone_get(2)->heat == heat);
    bool on = bridge_hot_water_get()->on;
    CHECK(!bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, !on) && bridge_hot_water_get()->on == on);
    /* A zone on its week, until it is told otherwise; a refused command
     * leaves it there, and a refused return leaves it off it. */
    CHECK(!bridge_command_send(2, BRIDGE_COMMAND_RESUME, 0) && !bridge_zone_get(2)->follows);
    cmd.refuse = false;
    CHECK(bridge_command_send(2, BRIDGE_COMMAND_RESUME, 0) && bridge_zone_get(2)->follows);
    cmd.refuse = true;
    CHECK(!bridge_command_send(2, BRIDGE_COMMAND_TARGET, 1900) && bridge_zone_get(2)->follows);
    CHECK(!bridge_command_send(2, BRIDGE_COMMAND_MODE, 0) && bridge_zone_get(2)->follows);
    cmd.refuse = false;
    CHECK(bridge_command_send(2, BRIDGE_COMMAND_TARGET, 1900) && !bridge_zone_get(2)->follows);
    CHECK(zone_follows_set(2, true) && bridge_command_send(2, BRIDGE_COMMAND_MODE, 1));
    CHECK(!bridge_zone_get(2)->follows);
    CHECK(!bridge_command_send(7, BRIDGE_COMMAND_RESUME, 0));
    /* The hot water too, which stays as it is until its device answers. */
    on = bridge_hot_water_get()->on;
    CHECK(bridge_command_send(0, BRIDGE_COMMAND_RESUME, 0) && bridge_hot_water_get()->on == on);
    cmd.refuse = true;
    CHECK(!bridge_command_send(0, BRIDGE_COMMAND_RESUME, 0) && bridge_hot_water_get()->on == on);
    cmd.refuse = false;
    zone_hot_water_remove();
    CHECK(!bridge_command_send(0, BRIDGE_COMMAND_RESUME, 0));
}

/* --- Devices --------------------------------------------------------------------------- */
/* A zone of several devices: two valves and a wall thermostat. */
static void test_devices(void) {
    zone_reset();
    device_reset();
    zone_add(4, "Lounge");
    zone_add(6, "Hall");
    CHECK(device_zone_set(0, 4, BRIDGE_KIND_VALVE));
    CHECK(device_zone_set(1, 4, BRIDGE_KIND_VALVE));
    CHECK(device_zone_set(2, 4, BRIDGE_KIND_WALL));
    CHECK(device_zone_set(3, 6, BRIDGE_KIND_VALVE));
    CHECK(device_zone_set(4, 9, BRIDGE_KIND_VALVE)); /* a zone the model does not know */
    CHECK(!device_zone_set(BRIDGE_DEVICES_MAX, 4, BRIDGE_KIND_VALVE));
    CHECK(bridge_device_get(BRIDGE_DEVICES_MAX) == NULL);
    CHECK(bridge_device_is_shown(0) && bridge_device_is_shown(3));
    CHECK(!bridge_device_is_shown(4) && !bridge_device_is_shown(5)
          && !bridge_device_is_shown(BRIDGE_DEVICES_MAX));

    /* Each device keeps its own readings. The first is a change even when
     * it reads 0. */
    CHECK_EQ(bridge_device_changes_take(0), 0);
    CHECK(device_temp_set(0, 0) && bridge_device_changes_take(0) == BRIDGE_CHANGE_TEMP);
    CHECK(device_temp_set(0, 0) && bridge_device_changes_take(0) == 0);
    CHECK(device_temp_set(0, 1690) && device_humidity_set(0, 5900));
    CHECK(device_temp_set(2, 2050) && device_humidity_set(2, 5800));
    CHECK_EQ(bridge_device_changes_take(0), BRIDGE_CHANGE_TEMP | BRIDGE_CHANGE_HUMIDITY);
    CHECK_EQ(bridge_device_changes_take(1), 0);
    CHECK_EQ(bridge_device_changes_take(2), BRIDGE_CHANGE_TEMP | BRIDGE_CHANGE_HUMIDITY);
    CHECK(bridge_device_get(0)->temp_c100 == 1690 && bridge_device_get(2)->temp_c100 == 2050);
    /* Humidity: every change is passed on, however small. This is the value
     * stock lets go stale. */
    CHECK(device_humidity_set(0, 5950) && bridge_device_changes_take(0) == BRIDGE_CHANGE_HUMIDITY);
    CHECK(!device_temp_set(BRIDGE_DEVICES_MAX, 1000));
    /* A device not shown keeps its readings but raises nothing. */
    CHECK(device_temp_set(4, 1800) && bridge_device_changes_take(4) == 0);

    /* Batteries are per device. */
    CHECK(device_battery_set(1, 2100, 0) && bridge_device_changes_take(1) == BRIDGE_CHANGE_BATTERY);
    CHECK((bridge_device_get(1)->flags & BRIDGE_DEVICE_LOW)
          && !(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW));
    CHECK(device_battery_set(1, 2100, 1) && bridge_device_changes_take(1) == 0);
    CHECK(device_battery_set(1, 3000, 2) && bridge_device_changes_take(1) == BRIDGE_CHANGE_BATTERY);
    CHECK(!(bridge_device_get(1)->flags & BRIDGE_DEVICE_LOW));

    /* A device's readings change its own bits; a zone's go to the zone
     * only (test_zone_values()). */
    CHECK(zone_target_set(4, 2200));
    CHECK_EQ(bridge_device_changes_take(2), 0);
    CHECK_EQ(bridge_zone_changes_take(0) & BRIDGE_CHANGE_TARGET, BRIDGE_CHANGE_TARGET);

    /* A device moved to another zone takes its readings with it. */
    CHECK(device_zone_set(0, 6, BRIDGE_KIND_VALVE));
    CHECK(bridge_device_get(0)->temp_c100 == 1690);
    CHECK_EQ(bridge_zone_get(6)->temp_c100, 1690);
}

static void test_names(void) {
    zone_reset();
    device_reset();
    zone_add(4, "Lounge");
    zone_add(5, "A zone with a name far too long for the tado app");
    device_zone_set(0, 4, BRIDGE_KIND_VALVE);
    device_zone_set(1, 5, BRIDGE_KIND_VALVE);
    device_zone_set(2, 4, BRIDGE_KIND_WALL);
    device_zone_set(3, 4, BRIDGE_KIND_VALVE);
    device_zone_set(5, 4, BRIDGE_KIND_SENSOR);
    device_zone_set(6, 9, BRIDGE_KIND_VALVE);
    device_zone_set(9, 4, BRIDGE_KIND_VALVE);
    char name[BRIDGE_DEVICE_NAME_MAX];
    bridge_device_name_get(0, name, sizeof name);
    CHECK(strcmp(name, "Lounge valve") == 0);
    /* The second and third of a kind in a zone are numbered, in slot order. */
    bridge_device_name_get(3, name, sizeof name);
    CHECK(strcmp(name, "Lounge valve 2") == 0);
    bridge_device_name_get(9, name, sizeof name);
    CHECK(strcmp(name, "Lounge valve 3") == 0);
    bridge_device_name_get(2, name, sizeof name);
    CHECK(strcmp(name, "Lounge wall thermostat") == 0);
    bridge_device_name_get(5, name, sizeof name);
    CHECK(strcmp(name, "Lounge sensor") == 0);
    /* The longest zone name with the longest label and a number fits. */
    bridge_device_name_get(1, name, sizeof name);
    CHECK(strcmp(name, "A zone with a name far too long for the  valve") == 0);
    CHECK(BRIDGE_ZONE_NAME_MAX - 1u + strlen(" wall thermostat 99") < sizeof name);
    /* Not shown: no name. */
    bridge_device_name_get(6, name, sizeof name);
    CHECK(name[0] == '\0');
    bridge_device_name_get(7, name, sizeof name);
    CHECK(name[0] == '\0');
    CHECK(strcmp(bridge_device_model_get(0), "Smart Radiator Thermostat") == 0);
    CHECK(strcmp(bridge_device_model_get(2), "Smart Thermostat") == 0);
    CHECK(strcmp(bridge_device_model_get(5), "Wireless Temperature Sensor") == 0);
    CHECK(strcmp(bridge_device_model_get(7), "Device") == 0);
    CHECK(strcmp(bridge_device_model_get(BRIDGE_DEVICES_MAX), "Device") == 0);
}

/* tado's serials, packed in 8 bytes: every form freedo's pattern allows
 * comes back as it went in, and no other is kept. */
static void test_serials(void) {
    zone_reset();
    device_reset();
    memset(port_serials, 0, sizeof port_serials);
    char        buf[BRIDGE_SERIAL_MAX], name[BRIDGE_DEVICE_NAME_MAX];
    const char *good[] = {"VA1234567890",
                          "RU123456789",
                          "SU0123456789A",
                          "VAZZZZZZZZZZZ",
                          "VA000000000",
                          "SUA00000000Z",
                          "BP1234567890"};
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) {
        CHECK(!bridge_device_serial_get(1, buf, sizeof buf) || i > 0);
        CHECK(device_serial_set(1, good[i]));
        CHECK(bridge_device_serial_get(1, buf, sizeof buf) && strcmp(buf, good[i]) == 0);
    }
    const char *bad[] = {"",
                         "VA12345678",
                         "VA12345678901X",
                         "IB1234567890",
                         "BU1234567890",
                         "va1234567890",
                         "VA12345-7890",
                         NULL};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(!device_serial_set(2, bad[i]));
    }
    CHECK(!bridge_device_serial_get(2, buf, sizeof buf) && buf[0] == '\0');
    /* Too small a buffer, or a slot past the end: nothing. */
    CHECK(!bridge_device_serial_get(1, buf, 12u));
    CHECK(!device_serial_set(BRIDGE_DEVICES_MAX, "VA1234567890"));
    CHECK(!bridge_device_serial_get(BRIDGE_DEVICES_MAX, buf, sizeof buf));
    /* The serial is the device list's: a slot cleared in the model keeps
     * it, and the device list forgets it when the slot goes to another
     * device (src/devlist.c). */
    CHECK(device_clear(1) && bridge_device_serial_get(1, buf, sizeof buf));

    /* Learning a shown device's serial changes the configuration once;
     * the same serial again does not. */
    zone_add(2, "Hall");
    device_zone_set(3, 2, BRIDGE_KIND_VALVE);
    uint32_t h = bridge_layout_hash_get();
    CHECK(device_serial_set(3, "VA1234567890"));
    uint32_t learned = bridge_layout_hash_get();
    CHECK(learned != h);
    CHECK(!device_serial_set(3, "VA1234567890") && bridge_layout_hash_get() == learned);
    /* After a restart the device list still holds it: the same
     * configuration at once, before the device reports. */
    zone_reset();
    device_reset();
    zone_add(2, "Hall");
    device_zone_set(3, 2, BRIDGE_KIND_VALVE);
    CHECK_EQ(bridge_layout_hash_get(), learned);
    /* The name is the stock bridge's once the serial is known. */
    bridge_device_name_get(3, name, sizeof name);
    CHECK(strcmp(name, "tado Smart Radiator Thermostat VA1234567890") == 0);
    device_zone_set(4, 2, BRIDGE_KIND_SENSOR);
    CHECK(device_serial_set(4, "SU0123456789A"));
    bridge_device_name_get(4, name, sizeof name);
    CHECK(strcmp(name, "tado Wireless Temperature Sensor SU0123456789A") == 0);
    CHECK(strlen(name) < BRIDGE_DEVICE_NAME_MAX);
    device_zone_set(5, 2, BRIDGE_KIND_WALL);
    bridge_device_name_get(5, name, sizeof name);
    CHECK(strcmp(name, "Hall wall thermostat") == 0); /* none yet */
    CHECK_EQ(bridge_device_changes_take(3), 0);           /* no event: the serial is information */
}

static void test_config_hash(void) {
    zone_reset();
    device_reset();
    uint32_t empty = bridge_layout_hash_get();
    zone_add(2, "Bedroom");
    CHECK_EQ(bridge_layout_hash_get(), empty); /* a zone without devices shows nothing */
    device_zone_set(0, 2, BRIDGE_KIND_VALVE);
    uint32_t h = bridge_layout_hash_get();
    CHECK(h != empty);
    device_temp_set(0, 1234); /* values do not count */
    zone_target_set(2, 2300);
    device_battery_set(0, 2000, 0);
    CHECK_EQ(bridge_layout_hash_get(), h);
    zone_add(2, "Main bedroom");
    uint32_t renamed = bridge_layout_hash_get();
    CHECK(renamed != h);
    device_zone_set(0, 2, BRIDGE_KIND_WALL);
    uint32_t kind = bridge_layout_hash_get();
    CHECK(kind != renamed);
    device_zone_set(1, 2, BRIDGE_KIND_VALVE);
    uint32_t more = bridge_layout_hash_get();
    CHECK(more != kind);
    device_zone_set(7, 3, BRIDGE_KIND_VALVE); /* not shown: no zone 3 */
    CHECK_EQ(bridge_layout_hash_get(), more);
    zone_hot_water_add();
    CHECK(bridge_layout_hash_get() != more);
}

/* Battery level and low battery from the voltage and a valve's fault
 * word (bridge/model/device.h, "Battery"; freedo tado/config.go:298-349,
 * tado/battery.go). */
static void test_battery(void) {
    zone_reset();
    device_reset();
    zone_add(1, "Hall");
    device_zone_set(0, 1, BRIDGE_KIND_VALVE);
    device_zone_set(1, 1, BRIDGE_KIND_WALL);
    device_zone_set(2, 1, BRIDGE_KIND_SENSOR);
    (void)bridge_device_changes_take(0);
    (void)bridge_device_changes_take(1);
    (void)bridge_device_changes_take(2);
    bridge_zone_changes_take(0);
    uint32_t t = 1000u;

    /* Before a reading: 100 %, not low, nothing changed. */
    CHECK_EQ(bridge_device_battery_get(0), 100);
    CHECK(!(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW));
    /* Linear per cell, 1100 to 1500 mV: a valve 2 cells, the others 3. */
    struct {
        uint8_t  dev;
        uint16_t mv;
        uint8_t  pct;
    } cases[] = {
        {0, 3000, 100},
        {0, 3060, 100},
        {0, 2600, 50},
        {0, 2400, 25},
        {0, 2220, 2},
        {1, 4500, 100},
        {1, 3720, 35},
        {1, 3900, 50},
        {2, 4180, 73},
        {2, 5400, 100},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        zone_reset();
        device_reset();
        zone_add(1, "Hall");
        device_zone_set(cases[i].dev, 1, (enum bridge_device_kind)(cases[i].dev + 1u));
        CHECK(device_battery_set(cases[i].dev, cases[i].mv, t));
        CHECK_EQ(bridge_device_battery_get(cases[i].dev), cases[i].pct);
        CHECK(!(bridge_device_get(cases[i].dev)->flags & BRIDGE_DEVICE_LOW));
    }

    /* The highest reading counts: a dip does not lower the level. */
    zone_reset();
    device_reset();
    zone_add(1, "Hall");
    device_zone_set(0, 1, BRIDGE_KIND_VALVE);
    (void)bridge_device_changes_take(0);
    bridge_zone_changes_take(0);
    CHECK(device_battery_set(0, 2600, t));
    CHECK_EQ(bridge_device_changes_take(0), BRIDGE_CHANGE_BATTERY);
    CHECK(device_battery_set(0, 2460, t + 60u));
    CHECK_EQ(bridge_device_battery_get(0), 50);
    CHECK_EQ(bridge_device_changes_take(0), 0);
    /* The next period: still the last period's peak (2600) ... */
    uint32_t p1 = (t / DEVICE_BATTERY_PERIOD_S + 1u) * DEVICE_BATTERY_PERIOD_S;
    CHECK(device_battery_set(0, 2480, p1));
    CHECK_EQ(bridge_device_battery_get(0), 50);
    CHECK_EQ(bridge_device_changes_take(0), 0);
    /* ... and the one after: this period's (2480), the 2600 is gone. */
    CHECK(device_battery_set(0, 2480, p1 + DEVICE_BATTERY_PERIOD_S));
    CHECK_EQ(bridge_device_battery_get(0), 35);
    CHECK_EQ(bridge_device_changes_take(0), BRIDGE_CHANGE_BATTERY);
    /* A tick alone moves the peaks and may change the level. */
    device_battery_update(p1 + 2u * DEVICE_BATTERY_PERIOD_S);
    CHECK_EQ(bridge_device_battery_get(0), 35);
    CHECK_EQ(bridge_device_changes_take(0), 0);
    /* A silent device keeps its level for good. */
    device_battery_update(p1 + 9u * DEVICE_BATTERY_PERIOD_S);
    CHECK_EQ(bridge_device_battery_get(0), 35);
    /* 0 mV is no reading. */
    CHECK(device_battery_set(0, 0, p1 + 9u * DEVICE_BATTERY_PERIOD_S));
    CHECK_EQ(bridge_device_battery_get(0), 35);
    CHECK(!device_battery_set(BRIDGE_DEVICES_MAX, 2600, t));

    /* Low at 0 % (under 2200 mV for a valve), cleared only from 2300. */
    uint32_t q = p1 + 20u * DEVICE_BATTERY_PERIOD_S;
    CHECK(device_battery_set(0, 2180, q));
    device_battery_update(q + DEVICE_BATTERY_PERIOD_S);
    device_battery_update(q + 2u * DEVICE_BATTERY_PERIOD_S); /* only 2180 left */
    (void)bridge_device_changes_take(0);
    q += 3u * DEVICE_BATTERY_PERIOD_S;
    CHECK(device_battery_set(0, 2180, q));
    device_battery_update(q + DEVICE_BATTERY_PERIOD_S);
    CHECK(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW);
    CHECK_EQ(bridge_device_battery_get(0), 0);
    (void)bridge_device_changes_take(0);
    q += DEVICE_BATTERY_PERIOD_S;
    CHECK(device_battery_set(0, 2280, q)); /* recovered at rest: still low */
    CHECK(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW);
    CHECK_EQ(bridge_device_battery_get(0), 10);
    CHECK_EQ(bridge_device_changes_take(0), BRIDGE_CHANGE_BATTERY); /* the level changed */
    CHECK(device_battery_set(0, 2300, q));
    CHECK(!(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW));
    CHECK_EQ(bridge_device_changes_take(0), BRIDGE_CHANGE_BATTERY);

    /* A valve's fault word: codes 13 and 5 set low, 7 keeps it, others clear. */
    CHECK(device_fault_set(0, 13u << 11));
    CHECK(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW);
    CHECK_EQ(bridge_device_changes_take(0), BRIDGE_CHANGE_BATTERY);
    CHECK(device_fault_set(0, (7u << 11) | 0x02u));
    CHECK(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW);
    CHECK_EQ(bridge_device_changes_take(0), 0);
    CHECK(device_fault_set(0, 0));
    CHECK(!(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW));
    CHECK_EQ(bridge_device_changes_take(0), BRIDGE_CHANGE_BATTERY);
    CHECK(device_fault_set(0, 7u << 11)); /* 7 alone sets none */
    CHECK(!(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW));
    CHECK(device_fault_set(0, 5u << 11));
    CHECK(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW);
    CHECK(device_fault_set(0, 8u << 11)); /* not mounted: not a battery matter */
    CHECK(!(bridge_device_get(0)->flags & BRIDGE_DEVICE_LOW));
    CHECK(!device_fault_set(BRIDGE_DEVICES_MAX, 0));
    /* Low from the motor with no voltage known: 0 %. */
    device_zone_set(3, 1, BRIDGE_KIND_VALVE);
    device_fault_set(3, 13u << 11);
    CHECK_EQ(bridge_device_battery_get(3), 0);

    /* The kind gives the cells: 3600 mV is 25 % of 3 AAA, 100 % of 2 AA. */
    device_zone_set(4, 1, BRIDGE_KIND_WALL);
    device_battery_set(4, 3600, q);
    CHECK_EQ(bridge_device_battery_get(4), 25);
    (void)bridge_device_changes_take(4);
    device_zone_set(4, 1, BRIDGE_KIND_VALVE);
    CHECK_EQ(bridge_device_battery_get(4), 100);
    CHECK(bridge_device_changes_take(4) & BRIDGE_CHANGE_BATTERY);
    /* A reused slot forgets its old device's battery. */
    CHECK(device_clear(4));
    CHECK(bridge_device_get(4)->battery[0] == 0 && bridge_device_get(4)->battery[1] == 0);
    CHECK_EQ(bridge_device_get(4)->kind, BRIDGE_KIND_NONE);
    CHECK(!device_clear(BRIDGE_DEVICES_MAX));
}

static uint8_t reach(uint8_t dev) {
    return bridge_device_get(dev)->reach;
}

/* Two valves in the hall. The second speaks no more after a while, then the first. */
static void test_reach(void) {
    uint32_t t = 1000, ago;
    zone_reset();
    device_reset();
    zone_add(1, "Hall");
    device_zone_set(0, 1, BRIDGE_KIND_VALVE);
    device_zone_set(1, 1, BRIDGE_KIND_VALVE);
    const struct bridge_zone *z = bridge_zone_get(1);
    /* A start: nothing is known, and it is not said to be quiet. */
    device_reach_update(t);
    CHECK(reach(0) == BRIDGE_REACH_UNKNOWN && z->reach == BRIDGE_REACH_UNKNOWN);
    (void)bridge_device_changes_take(0);
    (void)bridge_zone_changes_take(0);
    device_heard(0, t + 60u);
    CHECK(reach(0) == BRIDGE_REACH_HEARD && z->reach == BRIDGE_REACH_HEARD);
    CHECK_EQ(bridge_device_changes_take(0), BRIDGE_CHANGE_REACH);
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_REACH);
    device_heard(0, t + 61u); /* heard again: no news */
    CHECK(bridge_device_changes_take(0) == 0 && bridge_zone_changes_take(0) == 0);
    /* The other has not spoken since the start, and its time is up. */
    device_reach_update(t + BRIDGE_QUIET_S - 1u);
    CHECK_EQ(reach(1), BRIDGE_REACH_UNKNOWN);
    device_heard(0, t + BRIDGE_QUIET_S);
    device_reach_update(t + BRIDGE_QUIET_S + 59u);
    CHECK_EQ(reach(1), BRIDGE_REACH_QUIET);
    CHECK_EQ(bridge_device_changes_take(1), BRIDGE_CHANGE_REACH);
    CHECK(!device_heard_get(1, t + BRIDGE_QUIET_S + 59u, &ago)); /* it never spoke */
    CHECK(z->reach == BRIDGE_REACH_HEARD && bridge_zone_changes_take(0) == 0);
    /* The first too, by the clock alone: now the zone is quiet. */
    t += BRIDGE_QUIET_S;
    device_reach_update(t + BRIDGE_QUIET_S - 1u);
    CHECK_EQ(reach(0), BRIDGE_REACH_HEARD);
    device_reach_update(t + BRIDGE_QUIET_S + 59u);
    CHECK(reach(0) == BRIDGE_REACH_QUIET && z->reach == BRIDGE_REACH_QUIET);
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_REACH);
    CHECK(device_heard_get(0, t + BRIDGE_QUIET_S, &ago) && ago == BRIDGE_QUIET_S);
    /* One comes back, and moves to the bath. The hall is quiet again. */
    device_heard(1, t + 2u * BRIDGE_QUIET_S);
    CHECK_EQ(z->reach, BRIDGE_REACH_HEARD);
    zone_add(2, "Bath");
    device_zone_set(1, 2, BRIDGE_KIND_VALVE);
    CHECK(z->reach == BRIDGE_REACH_QUIET && bridge_zone_get(2)->reach == BRIDGE_REACH_HEARD);
    /* Another device in the slot of a quiet one starts afresh, long after the bridge did. */
    t += 3u * BRIDGE_QUIET_S;
    device_clear(0);
    device_reach_update(t);
    CHECK_EQ(z->reach, BRIDGE_REACH_UNKNOWN); /* a zone with no device */
    t += 5u * BRIDGE_QUIET_S;
    device_zone_set(0, 1, BRIDGE_KIND_WALL);
    device_reach_update(t);
    device_reach_update(t + 60u);
    CHECK(reach(0) == BRIDGE_REACH_UNKNOWN && z->reach == BRIDGE_REACH_UNKNOWN);
    device_reach_update(t + BRIDGE_QUIET_S + 60u);
    CHECK(reach(0) == BRIDGE_REACH_QUIET && z->reach == BRIDGE_REACH_QUIET);
}

int main(void) {
    test_battery();
    test_reach();
    test_zones();
    test_zone_changes();
    test_zone_values();
    test_commands();
    test_devices();
    test_names();
    test_serials();
    test_config_hash();
    return TEST_REPORT("test_model");
}
