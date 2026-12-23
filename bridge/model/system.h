#ifndef SYSTEM_H
#define SYSTEM_H

/* What the bridge must know of its network before it can run it with no
 * server (docs/coordinator.md, stage H6.0), learned from the messages it
 * relays while a server still runs. Nothing is sent. bridge/messaging/exchange.c
 * finds the messages and hands them over; bridge/storage/snapshot.h keeps what
 * is learned over a restart and an update, as a device's document passes
 * only when it changes.
 *
 *   The home's number: 015c of a device's document, else the h/<home>/...
 *     path of a report. A device can still name a home it was in before, so
 *     a document's number is not replaced by a path's.
 *   Each device's temperature offset, 0140 of its document, 0.01 C. Writing
 *     0 would clear one the owner set (freedo docs/PROTOCOL.md:770-771), and
 *     so would leaving it out, as a new document first empties the device's
 *     store (:2697-2699). A document without it: none is set. Else from the
 *     device's own readings: 012d less 012e, the temperature with the offset
 *     and without (:2115, :2506), when three in a row agree on a tenth of a
 *     degree. Not a sensor's: its two differ by up to 0.22 C with none set
 *     (:2634). A device that reads its document with no ETag holds none: its
 *     offset is the one known before, else none.
 *   Each wall thermostat's boiler interface, 015d of its document or of its
 *     h/<home>/hvac/codes report. A document with a wrong one stops the
 *     boiler (PROTOCOL.md:635-690), so 0, 112, 200 and 7fff, which name no
 *     boiler, are not learned (freedo refuses them too).
 *   The circuit's document, h/<home>/c/<N>/config, as it is, since not all
 *     its tags are known. The lowest numbered circuit only.
 *   The heat source, which drives the boiler: the device that reads the
 *     circuit's document or reports h/<home>/c/<N>/act.
 *   The device that switches the hot water, zone 0: a document that names the
 *     zone, or the device's own requests for it. None, if the heat source's
 *     document does not name it, or the heat source has read its documents
 *     again, as it does each hour (:2004), and never the hot water's.
 *     A home can have a second device in that zone, to control it from. A
 *     wireless sensor switches
 *     nothing, so it is only ever that one, and so is a wall thermostat
 *     beside a wireless receiver.
 *   The zones the heat source heats: it reads h/<home>/z/<N>/config of each,
 *     in the same hourly round. A zone it reads is one at once. That it does
 *     not heat the others is taken from two rounds in a row that read the
 *     same ones, as a round can stop halfway when the server is away, and
 *     never from a round that read none, or one of which it holds no document:
 *     such a round may stop there each time.
 *
 * Hardware independent; net task only; host test
 * tests/host/test_exchange.c. */

#include "model/device.h"

#include "bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SYSTEM_WALLS_MAX   8u
#define SYSTEM_CIRCUIT_MAX 48u

void system_reset(void);

/* The home in a report's path, decimal. */
void system_home_read(const char *path);
/* The first block of a device's document. */
void system_document_read(uint8_t dev, const uint8_t *tlv, size_t n);
/* It holds none: it was reset, or is new. */
void system_blank_set(uint8_t dev);
/* 012d and 012e of one report of a valve or a wall thermostat. */
void system_readings_read(uint8_t dev, int16_t with_c100, int16_t without_c100);
/* Set here, not learned. */
void system_offset_set(uint8_t dev, int16_t c100);
/* The device drives the boiler; the device drives the hot water; the device
 * has read its own document with nothing else to tell. */
#define SYSTEM_CYCLE_S 3000u
void system_heat_source_set(uint8_t dev);
/* The owner removed it: the home has none until a device says that it drives it. */
void system_heat_source_none(void);
/* The home has one, though its slot may be gone. */
bool system_heat_source_is_expected(void);
void system_hot_water_device_set(uint8_t dev);
/* The device reads the zone's document; held: it has one already. */
void system_zone_read(uint8_t dev, uint8_t zone, bool held);
/* Its device was removed: known to have none, until one reports it. */
void system_hot_water_none(void);
void system_cycle_read(uint8_t dev, uint32_t now_s);
/* The device's hvac/codes report. */
void system_codes_read(uint8_t dev, const uint8_t *tlv, size_t n);
/* The first block of a circuit's document; more: others follow it. */
void system_circuit_read(uint8_t circuit, const uint8_t *tlv, size_t n, bool more);
/* The slot now holds another device. */
void system_device_clear(uint8_t dev);

/* False if not learned. */
bool system_home_get(uint32_t *home); /* home may be NULL */
bool system_is_blank(uint8_t dev);
/* The others, and what is still missing: bridge/include/bridge.h. */

/* Every pass of the net task's loop. True when *out should be logged: a
 * minute after the start, then when it changed (looked at each minute),
 * and every hour. */
#define SYSTEM_LOOK_MS 60000u
#define SYSTEM_LOOKS   60u
bool system_missing_is_due(uint32_t now_ms, struct bridge_system_missing *out);

/* "3 5 7", ending in "..." if out is too short for all; "none" for 0. */
void system_slots_format(uint64_t bits, char *out, size_t n);

/* --- Kept over a restart ----------------------------------------------------
 * version u8 | bit 0 home known, bit 1 from a document, bit 2 the zones the heat
 * source heats known, bit 3 the home has a heat source | home u32 | circuit
 * u8 (0 none) | its length u8 | its document | SYSTEM_WALLS_MAX times
 * slot u8 (ff unused) and interface u16 | offsets known, a bit per slot,
 * u64 | offset i16 per slot | the heat source's slot u8 (ff unknown) | the
 * hot water's (ff unknown, fe none) | the one to control the hot water from
 * (ff none) | the zones the heat source heats, a bit per zone slot, u16.
 * Little endian. */
#define SYSTEM_SAVE_VERSION 2u
#define SYSTEM_SAVE_LEN \
    (8u + SYSTEM_CIRCUIT_MAX + 3u * SYSTEM_WALLS_MAX + 8u + 2u * BRIDGE_DEVICES_MAX + 5u)
void system_save(uint8_t out[SYSTEM_SAVE_LEN]);
/* False, changing nothing, if it is not a record of this version or does
 * not hold together. */
bool system_load(const uint8_t *in, size_t len);

#endif
