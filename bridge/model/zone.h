#ifndef MODEL_ZONE_H
#define MODEL_ZONE_H

/* The zones and the hot water of the model (docs/bridge.md
 * "The bridge framework"). A zone holds what tado keeps for it: its target,
 * its mode, its owner (the measuring device) and its own temperature. The
 * messages the bridge relays fill it in (bridge/messaging/exchange.h).
 *
 * What a zone shows of its devices, its temperature, humidity, demand and
 * heating, is worked out here each time one of them reports, and kept in
 * struct bridge_zone, so a read costs nothing and a change sets the zone's
 * change bits. Here too: which zones are shown, the layout kept over a
 * restart and a hash of what is shown.
 *
 * Nothing here knows the protocol. What one may read and command is declared
 * in bridge/include/bridge.h; here is what fills it in.
 *
 * Net task only. Hardware independent (tests/host/test_model.c). */

#include "bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* No zones and no hot water. */
void zone_reset(void);

/* Adds the zone (or renames it, if known) and returns it; NULL if zone is
 * 0 or above BRIDGE_ZONE_NUMBER_MAX, or all BRIDGE_ZONES_MAX are taken by zones
 * that have devices. A zone keeps its slot (a local protocol's accessory id
 * may follow it); a zone with no device is given up when a new one needs its
 * slot, and the slot's generation then flips. */
struct bridge_zone *zone_add(uint8_t zone, const char *name);
/* A zone the bridge learned of by its number: "Room <N>" until its name is
 * known. NULL if BRIDGE_ZONES_MAX are used. */
struct bridge_zone *zone_ensure(uint8_t zone);
/* Gives the zone up. Its number may name another zone later, which is then
 * a new one to the local protocol. */
void zone_remove(uint8_t zone);

/* From the reports. A value that does not change sets no bit. False if the
 * zone is unknown. */
bool zone_target_set(uint8_t zone, int16_t c100);
bool zone_mode_set(uint8_t zone, bool heat);
/* Whether it follows its schedule: never with a server, which has the schedule. */
bool zone_follows_set(uint8_t zone, bool follows);
/* The zone's owner, which measures for it (bridge/messaging/exchange.h). */
bool zone_measuring_set(uint8_t zone, uint8_t dev);
/* The zone temperature 4060 of a report, 0.01 °C. */
bool zone_temp_set(uint8_t zone, int16_t c100);

/* Works out again what the zone shows of its devices: device.c calls it
 * after each change to one of them. Nothing for an unknown zone. */
void zone_climate_update(uint8_t zone);

void zone_hot_water_add(void);
void zone_hot_water_remove(void);
/* False with no hot water. */
bool zone_hot_water_set(bool on);
/* The highest temperature it can be set to, 0 if it is only on or off. */
void zone_hot_water_max_set(int16_t c100);
/* What it is on at, and what its schedule says. */
void zone_hot_water_target_set(int16_t c100);
void zone_hot_water_program_set(int16_t c100);
void zone_hot_water_temp_set(bool known, int16_t c100); /* 0 if not known */
/* At every pass: its reach is that of dev, which switches it, and that can be another one than
 * before. BRIDGE_DEVICE_NONE while it is not known. */
void zone_hot_water_reach_update(uint8_t dev);
void zone_hot_water_command_changed(void);

/* What is shown, kept over a restart (bridge/storage/snapshot.h) so that a
 * start does not drop what the reports have not filled in yet: a version
 * byte, the hot water (0 or 1), each zone slot's zone and its generation
 * (bit 0) and use (bit 1), then each device's zone and kind. Zones come
 * back in their slots, named as zone_ensure() names them.
 * Version 1 had no zones and is not loaded. */
#define ZONE_LAYOUT_VERSION 2u
#define ZONE_LAYOUT_LEN     (2u + 2u * BRIDGE_ZONES_MAX + 2u * BRIDGE_DEVICES_MAX)
void zone_layout_save(uint8_t out[ZONE_LAYOUT_LEN]);
/* False, changing nothing, if it is not a layout of this version. */
bool zone_layout_load(const uint8_t *in, size_t len);

#endif
