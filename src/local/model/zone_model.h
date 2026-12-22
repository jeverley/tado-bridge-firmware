#ifndef ZONE_MODEL_H
#define ZONE_MODEL_H

/* zone_model is the facts: what the devices report. zone_feed fills it in,
 * and zone_view works out from it what is shown. What a local protocol may
 * read and command is declared in src/local/local.h; here is what fills it in.
 *
 * The facts of the local model: the rooms, their devices and the hot water
 * as tado reports them (docs/local-framework.md "The local framework"). Each value is
 * kept once, here: the reports the bridge relays fill it in
 * (src/local/model/zone_feed.h), the local protocol's read callbacks read it,
 * and each change sets a bit that the net task turns into an event (for
 * HomeKit, a HomeKit event). Nothing here knows the protocol, so another
 * local protocol, such as Matter, reads the same facts, and they could as
 * well be sent on to a server of the owner's. A
 * value cannot go stale behind a copy, which is how stock's humidity goes
 * stale.
 *
 * A room is a tado zone and holds what tado keeps for the zone: its
 * setpoint, its mode, its owner (the measuring device) and the zone's own
 * temperature. Each device keeps its own readings, its battery and the
 * last demand it reported. The battery level is the one value here that
 * is worked out rather than reported, because it needs a memory of past
 * reports ("Battery" below); the readings it comes from stay beside it.
 *
 * The zone view (src/local/model/zone_view.h) works out from these what a room
 * shows (its temperature, humidity, demand and heating, kept in struct
 * zone_room beside the facts so that a read costs nothing), which rooms
 * and devices are shown, and the devices' names.
 *
 * Devices are kept by the device list's slot (src/devlist.h), so no EUI-64
 * is copied here, nor tado's serial, which the device list keeps over a
 * restart (zone_model_port_serial()). Each costs 12 bytes;
 * ZONE_DEVICES_MAX matches the device list's STORE_DEVLIST_MAX.
 *
 * Net task only. Hardware independent (tests/host/test_zone_model.c). */

#include "local/local.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Battery, after freedo (tado/battery.go, tado/config.go:298-349, Apache
 * 2.0; freedo 2f598cc). A device reports its battery in mV in tag 0x0162
 * of its d/<serial>/sen uplink. The level is linear per cell from
 * ZONE_BATTERY_EMPTY_MV (0 %) to ZONE_BATTERY_FULL_MV (100 %): 2 AA in a
 * valve, 3 AAA in the wall thermostat and the sensor (freedo
 * tado/config.go:309). The highest reading counts, as one valve was seen
 * to dip 87 to 142 mV for minutes; freedo takes the highest of the last
 * 3 h, here the highest of this 3 h period and the last, which needs two
 * bytes. Low battery is raised at 0 % and clears only 50 mV a cell above,
 * so a cell that recovers at rest does not clear it. Low too while a
 * valve's fault word (tag 0x01a3, d/<serial>/err) holds state code 13 or
 * 5, a low voltage under motor load, and through the code 7 of each move
 * it then refuses (freedo tado/battery.go:56-70, docs/PROTOCOL.md:2185-
 * 2222). These levels are freedo's own choice from its captures (valves
 * 2381 to 3060 mV, the thermostat 3701 to 3735 mV), not tado's, which
 * reports only normal or low to its app. The level is kept with the facts
 * all the same: it needs the period's peaks and the low mark's hysteresis
 * as reports come in, and no consumer should work from the raw mV, which
 * dips under motor load. The peaks stay in struct zone_device for one
 * that wants another curve. */
#define ZONE_BATTERY_EMPTY_MV 1100u /* a cell */
#define ZONE_BATTERY_FULL_MV  1500u
#define ZONE_BATTERY_HYST_MV  50u
#define ZONE_BATTERY_UNIT_MV  20u /* stored in a byte: up to 5100 mV */
#define ZONE_BATTERY_PERIOD_S 10800u

/* Empties the model. */
void zone_model_reset(void);

/* --- Rooms ------------------------------------------------------------------------ */
/* Adds the zone (or renames it, if known) and returns it; NULL if zone is
 * 0 or above ZONE_NUM_MAX, or all ZONE_ROOMS_MAX are taken by rooms that
 * have devices. A room keeps its slot (a local protocol's accessory id may
 * follow it); a room with no device is given up when a new zone needs its
 * slot, and the slot's generation then flips. */
struct zone_room *zone_model_room_add(uint8_t zone, const char *name);
/* Gives the room up. Its number may name another room later, which is then
 * a new one to the local protocol. */
void zone_model_room_remove(uint8_t zone);

/* From the reports. A value that does not change sets no bit. False if the
 * zone is unknown. */
bool zone_model_set_setpoint(uint8_t zone, int16_t c100);
bool zone_model_set_mode(uint8_t zone, bool heat);
/* Whether it follows its schedule: never with a server, which has the schedule. */
bool zone_model_set_follows(uint8_t zone, bool follows);
/* The zone's owner, which measures for it (src/local/model/zone_feed.h). */
bool zone_model_set_measuring(uint8_t zone, uint8_t dev);
/* The zone temperature 4060 of a report, 0.01 °C. */
bool zone_model_set_zone_temp(uint8_t zone, int16_t c100);

/* --- Devices ---------------------------------------------------------------------- */
/* The device is of this kind and belongs to the zone (0: to none). Its
 * readings stay; its valve moves with it. False if dev >= ZONE_DEVICES_MAX. */
bool zone_model_device_set(uint8_t dev, uint8_t zone, enum zone_kind kind);
/* Forget the device's kind, room and readings: its slot now holds another
 * device (src/devlist.h, a slot reused). False if dev >= ZONE_DEVICES_MAX. */
bool zone_model_device_clear(uint8_t dev);

/* From the reports. False if dev >= ZONE_DEVICES_MAX. */
bool zone_model_device_temp(uint8_t dev, int16_t c100);
bool zone_model_device_humidity(uint8_t dev, uint16_t p100);
/* Tag 0x0162 of the device's sen uplink, mV; now_s any clock in seconds
 * that runs on (the net task's uptime). */
bool zone_model_device_battery_mv(uint8_t dev, uint16_t mv, uint32_t now_s);
/* Tag 0x01a3 of the device's err uplink. */
bool zone_model_device_fault_word(uint8_t dev, uint32_t word);
/* A new period (ZONE_BATTERY_PERIOD_S) starts once now_s reaches it; also
 * done by zone_model_device_battery_mv(). */
void zone_model_battery_tick(uint32_t now_s);
/* Tag 40a0 of a report of the device, 0-100 % (above 100 reads as 100).
 * The room's demand and heating follow it if the device is the room's
 * measuring device, or the room has none known. */
bool zone_model_device_demand(uint8_t dev, uint8_t pct);

/* tado's serial, as the device names itself in its own d/<serial>/...
 * requests: VA, RU or SU and 9 to 11 of 0-9 A-Z (freedo tado/tlv.go:60),
 * or BP, the wireless receiver's, as the tado app lists it (fork owner's
 * home, 2026-12-21); whether it names itself so on the air is not known.
 * Packed into 8 bytes and handed to the port, which keeps it with the
 * device list over a restart (src/store.h, device list version 3). False
 * for one of another form, which is not kept, or one the port already
 * holds. The serial is part of the configuration
 * (zone_view_config_hash()), as a protocol shows it in the device's name, so it changes the
 * configuration once per device: when it is first heard, not after every restart. */
bool zone_model_device_set_serial(uint8_t dev, const char *serial);
/* Port: the packed serial kept for the device's slot (all 0 for none), and
 * a new one to keep. The device list on the bridge (src/local/local_port.c),
 * which may take the new one a moment later (src/devlist.h devlist_poll());
 * an array in the tests. */
void zone_model_port_serial(uint8_t dev, uint8_t packed[8]);
void zone_model_port_set_serial(uint8_t dev, const uint8_t packed[8]);

/* --- Hot water -------------------------------------------------------------------- */
void zone_model_hot_water_add(void);
bool zone_model_set_hot_water(bool on);

/* --- Layout ----------------------------------------------------------------------- */
/* A room the bridge learned of by its zone number: "Room <N>" until tado's
 * names are known (src/local/model/zone_feed.h). NULL if ZONE_ROOMS_MAX are used. */
struct zone_room *zone_model_room_ensure(uint8_t zone);

/* --- Commands --------------------------------------------------------------------- */
/* Port: send the command towards the devices (a push to the zone's owner
 * in tado mode, src/local/model/zone_feed.h "Commands"). zone 0 for the hot
 * water. False if it could not be sent: zone_model_command() then puts the
 * value back and fails. */
bool zone_model_port_command(uint8_t zone, enum zone_command what, int32_t value);

#endif
