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
 *   Which devices drive a boiler or a zone valve: each that reads a circuit's
 *     document or reports h/<home>/c/<N>/act. A home can have several, each with a
 *     circuit of its own.
 *   Of each of those its circuit's number, which it asks with, and that circuit's
 *     document, h/<home>/c/<N>/config, as it is, since not all its tags are known.
 *     The one captured has 5 bytes.
 *   The zones each of them heats: its own document has a record for each. A wall
 *     thermostat whose document has records, and none that heats, only measures.
 *   The device that switches the hot water, zone 0: a document that names the
 *     zone, or the device's own requests for it. None, if of each device that
 *     could the document does not name it, or it has read its documents
 *     again, as it does each hour (:2004), and never the hot water's.
 *     A home can have a second device in that zone, to control it from. A
 *     wireless sensor switches
 *     nothing, so it is only ever that one, and so is a wall thermostat
 *     beside a wireless receiver.
 *
 * With no server these are first values and no more: the owner's settings stand
 * over them (bridge/coordinator/zone_config.h).
 *
 * Hardware independent; net task only; host test
 * tests/host/test_exchange.c. */

#include "model/device.h"

#include "bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Wall thermostats and wireless receivers, and how many of them can heat zones. With no server:
 * all 25 devices that tado's help allows in a home (3752262), and 10, as a device's table of
 * circuits ends there (docs/coordinator.md). A server knows its home itself. */
#if BRIDGE_COORDINATOR
#define SYSTEM_RELAYS_MAX 25u
#define SYSTEM_HEATS_MAX  10u
#else
#define SYSTEM_RELAYS_MAX SYSTEM_SAVE_RELAYS_5
#define SYSTEM_HEATS_MAX  SYSTEM_SAVE_RELAYS_5
#endif
#define SYSTEM_SAVE_RELAYS_5 8u /* as many as version 5 of the record has */
#define SYSTEM_CIRCUIT_MAX   24u
#define SYSTEM_HEATED_MAX    BRIDGE_ZONES_MAX

void system_reset(void);

/* The home in a report's path, decimal. */
void system_home_read(const char *path);
/* The first block of a device's document. */
void system_document_read(uint8_t dev, const uint8_t *tlv, size_t n);
/* It holds none: it was reset, or is new. */
void system_blank_set(uint8_t dev);
/* A wall thermostat that the coordinator has measure only: nothing of a controller is missing. */
void system_measures_only_set(uint8_t dev, bool is);
/* 012d and 012e of one report of a valve or a wall thermostat. */
void system_readings_read(uint8_t dev, int16_t with_c100, int16_t without_c100);
/* Set here, not learned. */
void system_offset_set(uint8_t dev, int16_t c100);
/* The device drives a boiler, with this circuit's number (0: not told); the device
 * drives the hot water; the device has read its own document with nothing else to tell. */
#define SYSTEM_CYCLE_S 3000u
void system_heats_set(uint8_t dev, uint8_t circuit);
void system_hot_water_device_set(uint8_t dev);
/* Its device was removed: known to have none, until one reports it. */
void system_hot_water_none(void);
void system_cycle_read(uint8_t dev, uint32_t now_s);
/* What it says of its boiler, h/<home>/hvac/config: 0471, the highest temperature that the boiler
 * takes for the hot water, and 046c, that it has a tank. */
void system_boiler_read(uint8_t dev, const uint8_t *tlv, size_t n);
/* The highest temperature that the device can set the hot water to, 0.01 C; 0 if it can only turn
 * it on and off, or did not say yet how it is connected. */
int16_t system_hot_water_max_get(uint8_t dev);
/* The device's hvac/codes report. */
void system_codes_read(uint8_t dev, const uint8_t *tlv, size_t n);
/* The first block of the document of the device's circuit; more: others follow it. */
void system_circuit_read(uint8_t dev, uint8_t circuit, const uint8_t *tlv, size_t n, bool more);
/* The slot now holds another device. */
void system_device_clear(uint8_t dev);

/* False if not learned. */
bool system_home_get(uint32_t *home); /* home may be NULL */
bool system_is_blank(uint8_t dev);
/* The number of the circuit it drives, 0 if none was seen. */
uint8_t system_circuit_number_get(uint8_t dev);
/* Whether the device controls the heating by a server's set-up. False if that was not seen. */
bool system_controls_get(uint8_t dev, bool *controls);
/* It was seen to switch no hot water. */
bool system_has_no_hot_water(uint8_t dev);
/* Its document was seen to have it heat the zone with this number, which the model need not have:
 * bridge_device_zones_heated_get() leaves such a one out. */
bool system_heats_zone(uint8_t dev, uint8_t zone);
/* The owner gave the zone up: none of them was seen to heat it any more. */
void system_zone_forget(uint8_t zone);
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
 * version u8 | bit 0 home known, bit 1 from a document | home u32 | the hot water's
 * slot u8 (ff unknown, fe none) | the one to control the hot water from (ff none) |
 * offsets known, a bit per slot, u64 | offset i16 per slot | then, in version 5, 8 times: slot u8
 * (ff unused) | interface u16 (0 not seen) | the boiler's 0471 u16 (0 not seen) | what was seen of
 * it u8, SEEN_* in system.c | the numbers of the zones it heats, SYSTEM_HEATED_MAX bytes, 0 for
 * none | its circuit u8 (0 none) | the length of that one's document u8 (0 not seen) | the
 * document. Little endian. A home with more thermostats and receivers than that has version 6:
 * after the offsets, SYSTEM_RELAYS_MAX times slot | interface | 0471 | what was seen | circuit, and
 * then SYSTEM_HEATS_MAX times slot | the zones it heats | the length of its circuit's document |
 * that one. Any other home has version 5, which an older image reads too. */
#define SYSTEM_SAVE_VERSION_5 5u
#define SYSTEM_SAVE_VERSION   6u
#define SYSTEM_SAVE_HEAD      (1u + 1u + 4u + 2u + 8u + 2u * BRIDGE_DEVICES_MAX)
#define SYSTEM_SAVE_RELAY     (8u + SYSTEM_HEATED_MAX + SYSTEM_CIRCUIT_MAX)
#define SYSTEM_SAVE_LEN_5     (SYSTEM_SAVE_HEAD + SYSTEM_SAVE_RELAYS_5 * SYSTEM_SAVE_RELAY)
#define SYSTEM_SAVE_SEEN      7u
#define SYSTEM_SAVE_HEATS     (2u + SYSTEM_HEATED_MAX + SYSTEM_CIRCUIT_MAX)
#define SYSTEM_SAVE_LEN_6 \
    (SYSTEM_SAVE_HEAD + SYSTEM_RELAYS_MAX * SYSTEM_SAVE_SEEN + SYSTEM_HEATS_MAX * SYSTEM_SAVE_HEATS)
#define SYSTEM_SAVE_LEN \
    (SYSTEM_RELAYS_MAX > SYSTEM_SAVE_RELAYS_5 ? SYSTEM_SAVE_LEN_6 : SYSTEM_SAVE_LEN_5)
/* The length of the record. */
size_t system_save(uint8_t out[SYSTEM_SAVE_LEN]);
/* False, changing nothing, if it is not a record of either version or does
 * not hold together. */
bool system_load(const uint8_t *in, size_t len);

#endif
