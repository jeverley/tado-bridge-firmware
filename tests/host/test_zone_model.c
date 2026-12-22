/* Host tests for the local model (src/local/model/zone_model.h, zone_view.h):
 * one copy of each value, change bits only on a change, where a room's values
 * come from, commands, names, serials, batteries and the configuration
 * hash. */
#include "local/framework_internal.h"
#include "local/model/devices.h"
#include "local/model/zone_model.h"
#include "local/model/zone_view.h"

#include "test.h"

#include <stdio.h>
#include <string.h>

/* --- Ports and stand-ins ------------------------------------------------------------ */
static struct {
    unsigned          n;
    uint8_t           zone;
    enum zone_command what;
    int32_t           value;
    bool              refuse;
} cmd;

/* The device list's serials (src/local/model/devices.c): kept
 * here across fresh(), as the device list keeps them across a restart. */
static uint8_t port_serials[ZONE_DEVICES_MAX][8];
void           device_serial_get(uint8_t dev, uint8_t packed[8]) {
    memcpy(packed, port_serials[dev < ZONE_DEVICES_MAX ? dev : 0], 8);
    if (dev >= ZONE_DEVICES_MAX) {
        memset(packed, 0, 8);
    }
}
void device_serial_set(uint8_t dev, const uint8_t packed[8]) {
    if (dev < ZONE_DEVICES_MAX) {
        memcpy(port_serials[dev], packed, 8);
    }
}

bool framework_command(uint8_t zone, enum zone_command what, int32_t value) {
    cmd.n++;
    cmd.zone  = zone;
    cmd.what  = what;
    cmd.value = value;
    return !cmd.refuse;
}

/* --- Rooms ----------------------------------------------------------------------------- */
static void test_rooms(void) {
    zone_model_reset();
    CHECK(zone_model_room_add(0, "none") == NULL);
    CHECK(zone_model_room_add(ZONE_NUM_MAX + 1u, "too high") == NULL);
    struct zone_room *r = zone_model_room_add(3, "Living room");
    CHECK(r && r->zone == 3 && strcmp(r->name, "Living room") == 0);
    CHECK(r->measuring == ZONE_DEV_NONE && r->demand == 0 && !r->heating && r->gen == 0);
    CHECK(zone_model_room_add(3, "Lounge") == r && strcmp(r->name, "Lounge") == 0);
    /* A long name is cut to ZONE_NAME_MAX - 1 characters. */
    r = zone_model_room_add(4, "A room with a far too long name");
    CHECK(r && strlen(r->name) == ZONE_NAME_MAX - 1u);
    for (uint8_t z = 5; z < 5 + ZONE_ROOMS_MAX - 2u; z++) {
        CHECK(zone_model_room_add(z, "Room") != NULL);
    }
    CHECK(zone_model_room(0) == NULL && zone_model_slot(ZONE_ROOMS_MAX) == NULL);
    /* Full: a room with no device gives up its slot, which flips its
     * generation so the new zone gets other aids. Zone 3 has a device and
     * keeps its slot. */
    CHECK(zone_model_device_set(0, 3, ZONE_KIND_VALVE));
    CHECK(zone_model_slot(0)->zone == 3 && zone_model_slot(1)->zone == 4);
    r = zone_model_room_add(90, "Attic");
    CHECK(r == zone_model_slot(1) && r->zone == 90 && r->gen == 1);
    CHECK(zone_model_room(4) == NULL && zone_model_room(3) != NULL);
    /* No room left without a device: refused. */
    for (uint8_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        zone_model_device_set((uint8_t)(1u + i), zone_model_slot(i)->zone, ZONE_KIND_SENSOR);
    }
    CHECK(zone_model_room_add(91, "One too many") == NULL);
    CHECK(zone_model_room(91) == NULL);
    /* Shown: a room with a device, under its slot. */
    CHECK(zone_view_room_shown(0) && zone_view_room_shown(1));
    CHECK(!zone_view_room_shown(ZONE_ROOMS_MAX));
    zone_model_reset();
    zone_model_room_add(2, "Hall");
    CHECK(!zone_view_room_shown(0)); /* no devices */
    zone_model_device_set(5, 2, ZONE_KIND_WALL);
    CHECK(zone_view_room_shown(0));
}

static void test_room_changes(void) {
    zone_model_reset();
    zone_model_room_add(2, "Bedroom");
    CHECK_EQ(zone_model_take(0), 0);
    CHECK(zone_model_set_setpoint(2, 2000) && zone_model_take(0) == 0); /* the starting value */
    CHECK(zone_model_set_setpoint(2, 2100) && zone_model_set_mode(2, false));
    CHECK_EQ(zone_model_take(0), ZONE_CH_SETPOINT | ZONE_CH_MODE);
    CHECK_EQ(zone_model_take(0), 0);
    CHECK(!zone_model_set_setpoint(9, 1000)); /* unknown zone */
    CHECK(!zone_model_set_measuring(9, 0) && !zone_model_set_zone_temp(9, 2000));
    CHECK_EQ(zone_model_take(ZONE_ROOMS_MAX), 0);

    CHECK(zone_model_hot_water() == NULL && !zone_model_set_hot_water(true));
    zone_model_hot_water_add();
    CHECK(zone_model_set_hot_water(true) && zone_model_hot_water_take() == ZONE_CH_ON);
    CHECK(zone_model_set_hot_water(true) && zone_model_hot_water_take() == 0);
}

/* A room's temperature, humidity and demand: from its measuring device,
 * else the zone's own temperature, else its first device in slot order
 * (src/local/model/zone_model.h). A room's change bits are its own, apart from
 * its devices'. */
static void test_room_values(void) {
    zone_model_reset();
    zone_model_room_add(4, "Lounge");
    const struct zone_room *r = zone_model_room(4);
    zone_model_device_set(0, 4, ZONE_KIND_VALVE);
    zone_model_device_set(1, 4, ZONE_KIND_VALVE);
    zone_model_device_set(2, 4, ZONE_KIND_WALL);
    CHECK_EQ(zone_view_room_temp_from(4), ZONE_FROM_NONE);
    CHECK_EQ(zone_view_room_temp_from(9), ZONE_FROM_NONE);
    CHECK(!(r->flags & ZONE_ROOM_HAS_TEMP) && zone_model_take(0) == 0);

    /* No owner known: the first device with a reading. */
    CHECK(zone_model_device_temp(1, 1750));
    CHECK(r->temp_c100 == 1750 && zone_view_room_temp_from(4) == ZONE_FROM_MEMBER);
    CHECK_EQ(zone_model_take(0), ZONE_CH_TEMP);
    CHECK_EQ(zone_model_device_take(1), ZONE_CH_TEMP);
    CHECK(zone_model_device_temp(0, 1690) && r->temp_c100 == 1690); /* slot 0 comes first */
    CHECK_EQ(zone_model_take(0), ZONE_CH_TEMP);
    /* A reading of another device changes nothing of the room's. */
    CHECK(zone_model_device_temp(1, 1800) && zone_model_take(0) == 0);
    CHECK_EQ(zone_model_device_take(1), ZONE_CH_TEMP);
    /* The zone's own temperature comes before a member's... */
    CHECK(zone_model_set_zone_temp(4, 2010) && r->temp_c100 == 2010);
    CHECK_EQ(zone_view_room_temp_from(4), ZONE_FROM_ZONE);
    CHECK_EQ(zone_model_take(0), ZONE_CH_TEMP);
    /* ... and the measuring device's before both. */
    CHECK(zone_model_set_measuring(4, 2));
    CHECK(r->measuring == 2 && r->temp_c100 == 2010); /* it has no reading yet */
    CHECK(zone_model_device_temp(2, 2050) && r->temp_c100 == 2050);
    CHECK_EQ(zone_view_room_temp_from(4), ZONE_FROM_MEASURING);
    CHECK(zone_model_device_humidity(1, 6100) && r->humidity_p100 == 6100); /* none from 2 yet */
    CHECK(zone_model_device_humidity(2, 5800) && r->humidity_p100 == 5800);
    CHECK(zone_model_device_humidity(1, 6200) && r->humidity_p100 == 5800);
    CHECK_EQ(zone_model_take(0), ZONE_CH_TEMP | ZONE_CH_HUMIDITY);
    /* The owner changes: the new one's readings. */
    CHECK(zone_model_set_measuring(4, 0) && r->temp_c100 == 1690 && r->humidity_p100 == 6200);
    CHECK_EQ(zone_model_take(0), ZONE_CH_TEMP | ZONE_CH_HUMIDITY);
    /* The measuring device leaves the room: the zone's own temperature
     * again; the humidity keeps the last reading. */
    CHECK(zone_model_device_set(0, 6, ZONE_KIND_VALVE));
    CHECK(r->temp_c100 == 2010 && zone_view_room_temp_from(4) == ZONE_FROM_ZONE);
    CHECK_EQ(r->humidity_p100, 6200);
    (void)zone_model_take(0);

    /* Demand: the owner's; with none known, any device's, as each repeats
     * the zone's. Heating is a demand above 0. */
    zone_model_reset();
    zone_model_room_add(4, "Lounge");
    zone_model_device_set(0, 4, ZONE_KIND_VALVE);
    zone_model_device_set(1, 4, ZONE_KIND_VALVE);
    (void)zone_model_take(0);
    CHECK(zone_model_device(0)->demand == ZONE_DEMAND_NONE);
    CHECK(zone_model_device_demand(1, 40) && r->demand == 40 && r->heating);
    CHECK_EQ(zone_model_take(0), ZONE_CH_DEMAND | ZONE_CH_HEATING);
    CHECK_EQ(zone_model_device_take(1), 0); /* a device's demand raises nothing */
    CHECK(zone_model_device_demand(1, 55) && zone_model_take(0) == ZONE_CH_DEMAND);
    CHECK(zone_model_set_measuring(4, 0)); /* the owner has not reported: the last stays */
    CHECK(r->demand == 55 && zone_model_take(0) == 0);
    CHECK(zone_model_device_demand(0, 0) && r->demand == 0 && !r->heating);
    CHECK_EQ(zone_model_take(0), ZONE_CH_DEMAND | ZONE_CH_HEATING);
    CHECK(zone_model_device_demand(1, 90) && r->demand == 0); /* not the owner */
    CHECK_EQ(zone_model_device(1)->demand, 90);               /* kept all the same */
    CHECK(zone_model_device_demand(0, 250) && r->demand == 100);
    CHECK(!zone_model_device_demand(ZONE_DEVICES_MAX, 10));
    CHECK(zone_model_device_clear(0) && zone_model_device(0)->demand == ZONE_DEMAND_NONE);

    /* Devices that reported before their room came: the room takes their
     * values when it is made. */
    zone_model_reset();
    zone_model_device_set(3, 8, ZONE_KIND_SENSOR);
    zone_model_device_temp(3, 1920);
    zone_model_device_demand(3, 12);
    r = zone_model_room_add(8, "Study");
    CHECK(r->temp_c100 == 1920 && r->demand == 12 && r->heating);
}

static void test_commands(void) {
    zone_model_reset();
    zone_model_room_add(2, "Bedroom");
    memset(&cmd, 0, sizeof cmd);
    CHECK(zone_model_command(2, ZONE_CMD_SETPOINT, 2250));
    CHECK(cmd.n == 1 && cmd.zone == 2 && cmd.what == ZONE_CMD_SETPOINT && cmd.value == 2250);
    /* The model takes it at once: a read sees it, controllers are told. */
    CHECK_EQ(zone_model_room(2)->setpoint_c100, 2250);
    CHECK_EQ(zone_model_take(0), ZONE_CH_SETPOINT);
    /* The same value again still goes out: the devices may not have it. */
    CHECK(zone_model_command(2, ZONE_CMD_SETPOINT, 2250) && cmd.n == 2);
    CHECK(!zone_model_command(7, ZONE_CMD_MODE, 1) && cmd.n == 2);
    CHECK(!zone_model_command(0, ZONE_CMD_SETPOINT, 2000) && cmd.n == 2); /* zone 0 is no room */
    CHECK(!zone_model_command(0, ZONE_CMD_HOT_WATER, 1) && cmd.n == 2);   /* no hot water */
    zone_model_hot_water_add();
    CHECK(zone_model_command(0, ZONE_CMD_HOT_WATER, 1) && cmd.n == 3 && cmd.zone == 0);
    CHECK(!zone_model_command(2, ZONE_CMD_HOT_WATER, 1) && cmd.n == 3);
    /* A command the port cannot send fails, and a read gives the value the
     * devices still have. */
    (void)zone_model_take(0);
    (void)zone_model_hot_water_take();
    cmd.refuse = true;
    CHECK(!zone_model_command(2, ZONE_CMD_SETPOINT, 1900) && cmd.n == 4);
    CHECK_EQ(zone_model_room(2)->setpoint_c100, 2250);
    bool heat = zone_model_room(2)->heat;
    CHECK(!zone_model_command(2, ZONE_CMD_MODE, !heat) && zone_model_room(2)->heat == heat);
    bool on = zone_model_hot_water()->on;
    CHECK(!zone_model_command(0, ZONE_CMD_HOT_WATER, !on) && zone_model_hot_water()->on == on);
    /* A room on its week, until it is told otherwise; a refused command
     * leaves it there, and a refused return leaves it off it. */
    CHECK(!zone_model_command(2, ZONE_CMD_RESUME, 0) && !zone_model_room(2)->follows);
    cmd.refuse = false;
    CHECK(zone_model_command(2, ZONE_CMD_RESUME, 0) && zone_model_room(2)->follows);
    cmd.refuse = true;
    CHECK(!zone_model_command(2, ZONE_CMD_SETPOINT, 1900) && zone_model_room(2)->follows);
    CHECK(!zone_model_command(2, ZONE_CMD_MODE, 0) && zone_model_room(2)->follows);
    cmd.refuse = false;
    CHECK(zone_model_command(2, ZONE_CMD_SETPOINT, 1900) && !zone_model_room(2)->follows);
    CHECK(zone_model_set_follows(2, true) && zone_model_command(2, ZONE_CMD_MODE, 1));
    CHECK(!zone_model_room(2)->follows);
    CHECK(!zone_model_command(0, ZONE_CMD_RESUME, 0) && !zone_model_command(7, ZONE_CMD_RESUME, 0));
}

/* --- Devices --------------------------------------------------------------------------- */
/* A room of several devices: two valves and a wall thermostat. */
static void test_devices(void) {
    zone_model_reset();
    zone_model_room_add(4, "Lounge");
    zone_model_room_add(6, "Hall");
    CHECK(zone_model_device_set(0, 4, ZONE_KIND_VALVE));
    CHECK(zone_model_device_set(1, 4, ZONE_KIND_VALVE));
    CHECK(zone_model_device_set(2, 4, ZONE_KIND_WALL));
    CHECK(zone_model_device_set(3, 6, ZONE_KIND_VALVE));
    CHECK(zone_model_device_set(4, 9, ZONE_KIND_VALVE)); /* a zone the model does not know */
    CHECK(!zone_model_device_set(ZONE_DEVICES_MAX, 4, ZONE_KIND_VALVE));
    CHECK(zone_model_device(ZONE_DEVICES_MAX) == NULL);
    CHECK(zone_view_device_shown(0) && zone_view_device_shown(3));
    CHECK(!zone_view_device_shown(4) && !zone_view_device_shown(5)
          && !zone_view_device_shown(ZONE_DEVICES_MAX));

    /* Each device keeps its own readings. The first is a change even when
     * it reads 0. */
    CHECK_EQ(zone_model_device_take(0), 0);
    CHECK(zone_model_device_temp(0, 0) && zone_model_device_take(0) == ZONE_CH_TEMP);
    CHECK(zone_model_device_temp(0, 0) && zone_model_device_take(0) == 0);
    CHECK(zone_model_device_temp(0, 1690) && zone_model_device_humidity(0, 5900));
    CHECK(zone_model_device_temp(2, 2050) && zone_model_device_humidity(2, 5800));
    CHECK_EQ(zone_model_device_take(0), ZONE_CH_TEMP | ZONE_CH_HUMIDITY);
    CHECK_EQ(zone_model_device_take(1), 0);
    CHECK_EQ(zone_model_device_take(2), ZONE_CH_TEMP | ZONE_CH_HUMIDITY);
    CHECK(zone_model_device(0)->temp_c100 == 1690 && zone_model_device(2)->temp_c100 == 2050);
    /* Humidity: every change is passed on, however small. This is the value
     * stock lets go stale. */
    CHECK(zone_model_device_humidity(0, 5950) && zone_model_device_take(0) == ZONE_CH_HUMIDITY);
    CHECK(!zone_model_device_temp(ZONE_DEVICES_MAX, 1000));
    /* A device not shown keeps its readings but raises nothing. */
    CHECK(zone_model_device_temp(4, 1800) && zone_model_device_take(4) == 0);

    /* Batteries are per device. */
    CHECK(zone_model_device_battery_mv(1, 2100, 0) && zone_model_device_take(1) == ZONE_CH_BATTERY);
    CHECK((zone_model_device(1)->flags & ZONE_DEV_LOW)
          && !(zone_model_device(0)->flags & ZONE_DEV_LOW));
    CHECK(zone_model_device_battery_mv(1, 2100, 1) && zone_model_device_take(1) == 0);
    CHECK(zone_model_device_battery_mv(1, 3000, 2) && zone_model_device_take(1) == ZONE_CH_BATTERY);
    CHECK(!(zone_model_device(1)->flags & ZONE_DEV_LOW));

    /* A device's readings change its own bits; a room's go to the room
     * only (test_room_values()). */
    CHECK(zone_model_set_setpoint(4, 2200));
    CHECK_EQ(zone_model_device_take(2), 0);
    CHECK_EQ(zone_model_take(0) & ZONE_CH_SETPOINT, ZONE_CH_SETPOINT);

    /* A device moved to another room takes its readings with it. */
    CHECK(zone_model_device_set(0, 6, ZONE_KIND_VALVE));
    CHECK(zone_model_device(0)->temp_c100 == 1690);
    CHECK_EQ(zone_model_room(6)->temp_c100, 1690);
}

static void test_names(void) {
    zone_model_reset();
    zone_model_room_add(4, "Lounge");
    zone_model_room_add(5, "A room with a far too long name");
    zone_model_device_set(0, 4, ZONE_KIND_VALVE);
    zone_model_device_set(1, 5, ZONE_KIND_VALVE);
    zone_model_device_set(2, 4, ZONE_KIND_WALL);
    zone_model_device_set(3, 4, ZONE_KIND_VALVE);
    zone_model_device_set(5, 4, ZONE_KIND_SENSOR);
    zone_model_device_set(6, 9, ZONE_KIND_VALVE);
    zone_model_device_set(9, 4, ZONE_KIND_VALVE);
    char name[ZONE_DEVICE_NAME_MAX];
    zone_view_device_name(0, name, sizeof name);
    CHECK(strcmp(name, "Lounge valve") == 0);
    /* The second and third of a kind in a room are numbered, in slot order. */
    zone_view_device_name(3, name, sizeof name);
    CHECK(strcmp(name, "Lounge valve 2") == 0);
    zone_view_device_name(9, name, sizeof name);
    CHECK(strcmp(name, "Lounge valve 3") == 0);
    zone_view_device_name(2, name, sizeof name);
    CHECK(strcmp(name, "Lounge wall thermostat") == 0);
    zone_view_device_name(5, name, sizeof name);
    CHECK(strcmp(name, "Lounge sensor") == 0);
    /* The longest room name with the longest label and a number fits. */
    zone_view_device_name(1, name, sizeof name);
    CHECK(strcmp(name, "A room with a far too l valve") == 0);
    CHECK(ZONE_NAME_MAX - 1u + strlen(" wall thermostat 99") < sizeof name);
    /* Not shown: no name. */
    zone_view_device_name(6, name, sizeof name);
    CHECK(name[0] == '\0');
    zone_view_device_name(7, name, sizeof name);
    CHECK(name[0] == '\0');
    CHECK(strcmp(zone_view_device_model(0), "Smart Radiator Thermostat") == 0);
    CHECK(strcmp(zone_view_device_model(2), "Smart Thermostat") == 0);
    CHECK(strcmp(zone_view_device_model(5), "Wireless Temperature Sensor") == 0);
    CHECK(strcmp(zone_view_device_model(7), "Device") == 0);
    CHECK(strcmp(zone_view_device_model(ZONE_DEVICES_MAX), "Device") == 0);
}

/* tado's serials, packed in 8 bytes: every form freedo's pattern allows
 * comes back as it went in, and no other is kept. */
static void test_serials(void) {
    zone_model_reset();
    memset(port_serials, 0, sizeof port_serials);
    char        buf[ZONE_SERIAL_MAX], name[ZONE_DEVICE_NAME_MAX];
    const char *good[] = {"VA1234567890",
                          "RU123456789",
                          "SU0123456789A",
                          "VAZZZZZZZZZZZ",
                          "VA000000000",
                          "SUA00000000Z",
                          "BP1234567890"};
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) {
        CHECK(!zone_model_device_serial(1, buf, sizeof buf) || i > 0);
        CHECK(zone_model_device_set_serial(1, good[i]));
        CHECK(zone_model_device_serial(1, buf, sizeof buf) && strcmp(buf, good[i]) == 0);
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
        CHECK(!zone_model_device_set_serial(2, bad[i]));
    }
    CHECK(!zone_model_device_serial(2, buf, sizeof buf) && buf[0] == '\0');
    /* Too small a buffer, or a slot past the end: nothing. */
    CHECK(!zone_model_device_serial(1, buf, 12u));
    CHECK(!zone_model_device_set_serial(ZONE_DEVICES_MAX, "VA1234567890"));
    CHECK(!zone_model_device_serial(ZONE_DEVICES_MAX, buf, sizeof buf));
    /* The serial is the device list's: a slot cleared in the model keeps
     * it, and the device list forgets it when the slot goes to another
     * device (src/devlist.c). */
    CHECK(zone_model_device_clear(1) && zone_model_device_serial(1, buf, sizeof buf));

    /* Learning a shown device's serial changes the configuration once;
     * the same serial again does not. */
    zone_model_room_add(2, "Hall");
    zone_model_device_set(3, 2, ZONE_KIND_VALVE);
    uint32_t h = zone_view_config_hash();
    CHECK(zone_model_device_set_serial(3, "VA1234567890"));
    uint32_t learned = zone_view_config_hash();
    CHECK(learned != h);
    CHECK(!zone_model_device_set_serial(3, "VA1234567890") && zone_view_config_hash() == learned);
    /* After a restart the device list still holds it: the same
     * configuration at once, before the device reports. */
    zone_model_reset();
    zone_model_room_add(2, "Hall");
    zone_model_device_set(3, 2, ZONE_KIND_VALVE);
    CHECK_EQ(zone_view_config_hash(), learned);
    /* The name is the stock bridge's once the serial is known. */
    zone_view_device_name(3, name, sizeof name);
    CHECK(strcmp(name, "tado Smart Radiator Thermostat VA1234567890") == 0);
    zone_model_device_set(4, 2, ZONE_KIND_SENSOR);
    CHECK(zone_model_device_set_serial(4, "SU0123456789A"));
    zone_view_device_name(4, name, sizeof name);
    CHECK(strcmp(name, "tado Wireless Temperature Sensor SU0123456789A") == 0);
    CHECK(strlen(name) < ZONE_DEVICE_NAME_MAX);
    zone_model_device_set(5, 2, ZONE_KIND_WALL);
    zone_view_device_name(5, name, sizeof name);
    CHECK(strcmp(name, "Hall wall thermostat") == 0); /* none yet */
    CHECK_EQ(zone_model_device_take(3), 0);           /* no event: the serial is information */
}

static void test_config_hash(void) {
    zone_model_reset();
    uint32_t empty = zone_view_config_hash();
    zone_model_room_add(2, "Bedroom");
    CHECK_EQ(zone_view_config_hash(), empty); /* a room without devices shows nothing */
    zone_model_device_set(0, 2, ZONE_KIND_VALVE);
    uint32_t h = zone_view_config_hash();
    CHECK(h != empty);
    zone_model_device_temp(0, 1234); /* values do not count */
    zone_model_set_setpoint(2, 2300);
    zone_model_device_battery_mv(0, 2000, 0);
    CHECK_EQ(zone_view_config_hash(), h);
    zone_model_room_add(2, "Main bedroom");
    uint32_t renamed = zone_view_config_hash();
    CHECK(renamed != h);
    zone_model_device_set(0, 2, ZONE_KIND_WALL);
    uint32_t kind = zone_view_config_hash();
    CHECK(kind != renamed);
    zone_model_device_set(1, 2, ZONE_KIND_VALVE);
    uint32_t more = zone_view_config_hash();
    CHECK(more != kind);
    zone_model_device_set(7, 3, ZONE_KIND_VALVE); /* not shown: no room 3 */
    CHECK_EQ(zone_view_config_hash(), more);
    zone_model_hot_water_add();
    CHECK(zone_view_config_hash() != more);
}

/* Battery level and low battery from the voltage and a valve's fault
 * word (src/local/model/zone_model.h, "Battery"; freedo tado/config.go:298-349,
 * tado/battery.go). */
static void test_battery(void) {
    zone_model_reset();
    zone_model_room_add(1, "Hall");
    zone_model_device_set(0, 1, ZONE_KIND_VALVE);
    zone_model_device_set(1, 1, ZONE_KIND_WALL);
    zone_model_device_set(2, 1, ZONE_KIND_SENSOR);
    (void)zone_model_device_take(0);
    (void)zone_model_device_take(1);
    (void)zone_model_device_take(2);
    zone_model_take(0);
    uint32_t t = 1000u;

    /* Before a reading: 100 %, not low, nothing changed. */
    CHECK_EQ(zone_model_device_battery_pct(0), 100);
    CHECK(!(zone_model_device(0)->flags & ZONE_DEV_LOW));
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
        zone_model_reset();
        zone_model_room_add(1, "Hall");
        zone_model_device_set(cases[i].dev, 1, (enum zone_kind)(cases[i].dev + 1u));
        CHECK(zone_model_device_battery_mv(cases[i].dev, cases[i].mv, t));
        CHECK_EQ(zone_model_device_battery_pct(cases[i].dev), cases[i].pct);
        CHECK(!(zone_model_device(cases[i].dev)->flags & ZONE_DEV_LOW));
    }

    /* The highest reading counts: a dip does not lower the level. */
    zone_model_reset();
    zone_model_room_add(1, "Hall");
    zone_model_device_set(0, 1, ZONE_KIND_VALVE);
    (void)zone_model_device_take(0);
    zone_model_take(0);
    CHECK(zone_model_device_battery_mv(0, 2600, t));
    CHECK_EQ(zone_model_device_take(0), ZONE_CH_BATTERY);
    CHECK(zone_model_device_battery_mv(0, 2460, t + 60u));
    CHECK_EQ(zone_model_device_battery_pct(0), 50);
    CHECK_EQ(zone_model_device_take(0), 0);
    /* The next period: still the last period's peak (2600) ... */
    uint32_t p1 = (t / ZONE_BATTERY_PERIOD_S + 1u) * ZONE_BATTERY_PERIOD_S;
    CHECK(zone_model_device_battery_mv(0, 2480, p1));
    CHECK_EQ(zone_model_device_battery_pct(0), 50);
    CHECK_EQ(zone_model_device_take(0), 0);
    /* ... and the one after: this period's (2480), the 2600 is gone. */
    CHECK(zone_model_device_battery_mv(0, 2480, p1 + ZONE_BATTERY_PERIOD_S));
    CHECK_EQ(zone_model_device_battery_pct(0), 35);
    CHECK_EQ(zone_model_device_take(0), ZONE_CH_BATTERY);
    /* A tick alone moves the peaks and may change the level. */
    zone_model_battery_tick(p1 + 2u * ZONE_BATTERY_PERIOD_S);
    CHECK_EQ(zone_model_device_battery_pct(0), 35);
    CHECK_EQ(zone_model_device_take(0), 0);
    /* A silent device keeps its level for good. */
    zone_model_battery_tick(p1 + 9u * ZONE_BATTERY_PERIOD_S);
    CHECK_EQ(zone_model_device_battery_pct(0), 35);
    /* 0 mV is no reading. */
    CHECK(zone_model_device_battery_mv(0, 0, p1 + 9u * ZONE_BATTERY_PERIOD_S));
    CHECK_EQ(zone_model_device_battery_pct(0), 35);
    CHECK(!zone_model_device_battery_mv(ZONE_DEVICES_MAX, 2600, t));

    /* Low at 0 % (under 2200 mV for a valve), cleared only from 2300. */
    uint32_t q = p1 + 20u * ZONE_BATTERY_PERIOD_S;
    CHECK(zone_model_device_battery_mv(0, 2180, q));
    zone_model_battery_tick(q + ZONE_BATTERY_PERIOD_S);
    zone_model_battery_tick(q + 2u * ZONE_BATTERY_PERIOD_S); /* only 2180 left */
    (void)zone_model_device_take(0);
    q += 3u * ZONE_BATTERY_PERIOD_S;
    CHECK(zone_model_device_battery_mv(0, 2180, q));
    zone_model_battery_tick(q + ZONE_BATTERY_PERIOD_S);
    CHECK(zone_model_device(0)->flags & ZONE_DEV_LOW);
    CHECK_EQ(zone_model_device_battery_pct(0), 0);
    (void)zone_model_device_take(0);
    q += ZONE_BATTERY_PERIOD_S;
    CHECK(zone_model_device_battery_mv(0, 2280, q)); /* recovered at rest: still low */
    CHECK(zone_model_device(0)->flags & ZONE_DEV_LOW);
    CHECK_EQ(zone_model_device_battery_pct(0), 10);
    CHECK_EQ(zone_model_device_take(0), ZONE_CH_BATTERY); /* the level changed */
    CHECK(zone_model_device_battery_mv(0, 2300, q));
    CHECK(!(zone_model_device(0)->flags & ZONE_DEV_LOW));
    CHECK_EQ(zone_model_device_take(0), ZONE_CH_BATTERY);

    /* A valve's fault word: codes 13 and 5 set low, 7 keeps it, others clear. */
    CHECK(zone_model_device_fault_word(0, 13u << 11));
    CHECK(zone_model_device(0)->flags & ZONE_DEV_LOW);
    CHECK_EQ(zone_model_device_take(0), ZONE_CH_BATTERY);
    CHECK(zone_model_device_fault_word(0, (7u << 11) | 0x02u));
    CHECK(zone_model_device(0)->flags & ZONE_DEV_LOW);
    CHECK_EQ(zone_model_device_take(0), 0);
    CHECK(zone_model_device_fault_word(0, 0));
    CHECK(!(zone_model_device(0)->flags & ZONE_DEV_LOW));
    CHECK_EQ(zone_model_device_take(0), ZONE_CH_BATTERY);
    CHECK(zone_model_device_fault_word(0, 7u << 11)); /* 7 alone sets none */
    CHECK(!(zone_model_device(0)->flags & ZONE_DEV_LOW));
    CHECK(zone_model_device_fault_word(0, 5u << 11));
    CHECK(zone_model_device(0)->flags & ZONE_DEV_LOW);
    CHECK(zone_model_device_fault_word(0, 8u << 11)); /* not mounted: not a battery matter */
    CHECK(!(zone_model_device(0)->flags & ZONE_DEV_LOW));
    CHECK(!zone_model_device_fault_word(ZONE_DEVICES_MAX, 0));
    /* Low from the motor with no voltage known: 0 %. */
    zone_model_device_set(3, 1, ZONE_KIND_VALVE);
    zone_model_device_fault_word(3, 13u << 11);
    CHECK_EQ(zone_model_device_battery_pct(3), 0);

    /* The kind gives the cells: 3600 mV is 25 % of 3 AAA, 100 % of 2 AA. */
    zone_model_device_set(4, 1, ZONE_KIND_WALL);
    zone_model_device_battery_mv(4, 3600, q);
    CHECK_EQ(zone_model_device_battery_pct(4), 25);
    (void)zone_model_device_take(4);
    zone_model_device_set(4, 1, ZONE_KIND_VALVE);
    CHECK_EQ(zone_model_device_battery_pct(4), 100);
    CHECK(zone_model_device_take(4) & ZONE_CH_BATTERY);
    /* A reused slot forgets its old device's battery. */
    CHECK(zone_model_device_clear(4));
    CHECK(zone_model_device(4)->battery[0] == 0 && zone_model_device(4)->battery[1] == 0);
    CHECK_EQ(zone_model_device(4)->kind, ZONE_KIND_NONE);
    CHECK(!zone_model_device_clear(ZONE_DEVICES_MAX));
}

int main(void) {
    test_battery();
    test_rooms();
    test_room_changes();
    test_room_values();
    test_commands();
    test_devices();
    test_names();
    test_serials();
    test_config_hash();
    return TEST_REPORT("test_zone_model");
}
