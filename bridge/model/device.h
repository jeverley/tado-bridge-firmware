#ifndef DEVICE_H
#define DEVICE_H

/* The devices of the model (docs/bridge.md "The bridge
 * framework"): each one's own readings, battery, demand, kind and zone, as
 * it reports them. The messages the bridge relays fill it in
 * (bridge/messaging/exchange.h). Each value is kept once, here, so it
 * cannot go stale behind a copy, which is how stock's humidity goes stale,
 * and each change sets a bit that a local protocol can turn into an event.
 * The battery level is the one value worked out rather than reported,
 * because it needs a memory of past reports ("Battery" below); the readings
 * it comes from stay beside it.
 *
 * Devices are kept by the device list's slot (model/device_slot.h), so no
 * EUI-64 is copied here, nor the serial, which the device list keeps over a
 * restart. Each costs 16 bytes.
 *
 * Nothing here knows the protocol. What one may read is declared in
 * bridge/include/bridge.h; here is what fills it in.
 *
 * Net task only. Hardware independent (tests/host/test_model.c). */

#include "bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Battery, after freedo (tado/battery.go, tado/config.go:298-349, Apache
 * 2.0; freedo 2f598cc). A device reports its battery in mV in tag 0x0162
 * of its d/<serial>/sen uplink. The level is linear per cell from
 * DEVICE_BATTERY_EMPTY_MV (0 %) to DEVICE_BATTERY_FULL_MV (100 %): 2 AA in a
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
 * reports only normal or low to its app. The level is kept with the readings
 * all the same: it needs the period's peaks and the low mark's hysteresis
 * as reports come in, and no consumer should work from the raw mV, which
 * dips under motor load. The peaks stay in struct bridge_device for one
 * that wants another curve. */
#define DEVICE_BATTERY_EMPTY_MV 1100u /* a cell */
#define DEVICE_BATTERY_FULL_MV  1500u
#define DEVICE_BATTERY_HYST_MV  50u
#define DEVICE_BATTERY_UNIT_MV  20u /* stored in a byte: up to 5100 mV */
#define DEVICE_BATTERY_PERIOD_S 10800u

/* No devices. */
void device_reset(void);

/* The device is of this kind and belongs to the zone (0: to none). Its
 * readings stay; its valve moves with it. False if dev >= BRIDGE_DEVICES_MAX. */
bool device_zone_set(uint8_t dev, uint8_t zone, enum bridge_device_kind kind);
/* Forget the device's kind, zone and readings: its slot now holds another
 * device (src/devlist.h, a slot reused). False if dev >= BRIDGE_DEVICES_MAX. */
bool device_clear(uint8_t dev);

/* A message of the device came, whatever it says. now_s: the framework's task's uptime. */
void device_heard(uint8_t dev, uint32_t now_s);
/* How long ago the last was. False if none came since the start. */
bool device_heard_get(uint8_t dev, uint32_t now_s, uint32_t *ago_s);
/* At every pass: looks once a minute for devices that became quiet (enum bridge_reach). */
void device_reach_update(uint32_t now_s);

/* From the reports. False if dev >= BRIDGE_DEVICES_MAX. */
bool device_temp_set(uint8_t dev, int16_t c100);
bool device_humidity_set(uint8_t dev, uint16_t p100);
/* Tag 0x0162 of the device's sen uplink, mV; now_s any clock in seconds
 * that runs on (the net task's uptime). */
bool device_battery_set(uint8_t dev, uint16_t mv, uint32_t now_s);
/* Tag 0x01a3 of the device's err uplink. */
bool device_fault_set(uint8_t dev, uint32_t word);
/* A new period (DEVICE_BATTERY_PERIOD_S) starts once now_s reaches it; also
 * done by device_battery_set(). */
void device_battery_update(uint32_t now_s);
/* Tag 40a0 of a report of the device, 0-100 % (above 100 reads as 100).
 * The zone's demand and heating follow it if the device is the zone's
 * measuring device, or the zone has none known. */
bool device_demand_set(uint8_t dev, uint8_t pct);

/* tado's serial, as the device names itself in its own d/<serial>/...
 * requests: VA, RU or SU and 9 to 11 of 0-9 A-Z (freedo tado/tlv.go:60),
 * or BP, the wireless receiver's, as the tado app lists it (fork owner's
 * home, 2026-12-23); whether it names itself so on the air is not known.
 * Packed into 8 bytes and handed to the board's device list
 * (model/device_slot.h), which keeps it over a restart (src/store.h, device list version 3). False
 * for one of another form, which is not kept, or one already
 * kept. The serial is part of the configuration
 * (bridge_layout_hash_get()), as a protocol shows it in the device's name, so it changes the
 * configuration once per device: when it is first heard, not after every restart. */
bool device_serial_set(uint8_t dev, const char *serial);

#endif
