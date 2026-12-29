#ifndef ZONE_CONFIG_H
#define ZONE_CONFIG_H

/* Setting up zones with no server (docs/coordinator.md "Zones and devices",
 * stage H6c). A device never chooses its zone or the zone's owner: two
 * documents tell it, which a server writes otherwise, and from then on the
 * zone's devices run it between themselves (freedo docs/PROTOCOL.md:
 * 1670-1725):
 *   d/<serial>/config      its zone and its role in it: the owner, which
 *                          measures and controls, or a member;
 *   h/<home>/z/<N>/config  where the zone's devices reach each other.
 * So creating a zone, moving a device and choosing the measuring device are
 * edits of these two. The names stay in the bridge.
 *
 * Built on freedo's builders (tado/build_zone_config.go, build_resources.go,
 * Apache-2.0; copyright 2026 The freedo contributors), which match the
 * cloud's documents byte for byte. Here in C, made as they are sent.
 *
 * Adopted devices keep the documents they hold until an edit touches their
 * zone; every device of a zone that was edited then gets this file's. Such
 * a valve homes its motor once, so they are told one a minute; each also
 * looks by itself every hour.
 *
 * An edit that is valid is always taken and saved. A new document first empties
 * the device's store, so it must hold all the device had: while something of
 * that is not known, as its offset (bridge/model/system.h), or its zone's
 * controller, the device keeps the documents it has, and hears of the edit once
 * nothing is missing. zone_config_device_needs_get() says what is. A wireless
 * sensor's offset cannot be learned, and is taken as 0.
 *
 * The bridge decides how the home is set up (docs/heating-setup.md). Each wireless receiver is a
 * zone controller, and each wall thermostat that controls the heating, with a circuit, an interface
 * and a highest water temperature of its own. Whether a thermostat does is for the owner to say; it
 * is taken to unless the home has a receiver, or a server had it otherwise. One that does not is as
 * a wireless sensor is, with a role of its own (tanoclo docs/coap_tlv.md, 6.1b), and its interface
 * handed back. A zone has one controller, which calls the boiler for it, or none, and then no
 * document of the zone names one. Which it is, the first that applies:
 *   1. the thermostat in the zone that controls the heating;
 *   2. what the owner set, or none;
 *   3. what the documents of a server that ran the home before say, but not of a zone
 *      created here;
 *   4. the home's only one, or none if it has none.
 * Else it is not known, and the owner is asked for that zone alone. Once this file has made
 * a zone's documents they say which it is, so it is kept as if it were set.
 *
 * A controller has a record for every zone it heats, so every edit of those reaches it, and
 * its boiler pauses for the seconds it takes to read. Without its interface it would drive no
 * boiler, and with a wrong one it stops (PROTOCOL.md:626-645). So while one of its settings
 * is missing it alone is held back.
 *
 * A wireless receiver does the job of such a thermostat, and gets the same documents, as
 * tanoclo has it (lib/db-zones/state.js). That is not proven: no capture has its own, nor a
 * home with two circuits, nor a thermostat that controls nothing. A receiver measures nothing, so
 * it is in no zone and has no offset.
 *
 * Net task only. Hardware independent; host test
 * tests/host/test_zone_config.c. */

#include "coap.h"
#include "model/device.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum zone_config_rc {
    ZONE_CONFIG_OK,
    ZONE_CONFIG_NO_ZONE,
    ZONE_CONFIG_NO_DEVICE,      /* not in the network, or not of a known kind */
    ZONE_CONFIG_NOT_IN_ZONE,    /* the measuring device must be of the zone */
    ZONE_CONFIG_FULL,           /* BRIDGE_ZONES_MAX zones, or ZONE_CONFIG_MEMBERS_MAX devices */
    ZONE_CONFIG_NAME,           /* empty, too long, or with control characters */
    ZONE_CONFIG_HAS_DEVICES,    /* move them first: a device cannot be told to have no zone */
    ZONE_CONFIG_HAS_THERMOSTAT, /* the zone has a wall thermostat or a wireless sensor already */
    ZONE_CONFIG_NEEDS_ZONE,     /* the device has no zone yet, which comes before its settings */
    ZONE_CONFIG_UNKNOWN_KIND,   /* the device to move has not said yet what it is */
    ZONE_CONFIG_OFFSET,         /* more than 10 C either way */
    ZONE_CONFIG_CONTROLLER, /* the device cannot be the zone's, or the zone keeps the one it has */
    ZONE_CONFIG_NOT_FOR_ZONE, /* it is never in one: a receiver */
    ZONE_CONFIG_NO_NETWORK,   /* no network since the start: which devices are left is not known */
    ZONE_CONFIG_CONTROLLER_NOT_KNOWN, /* the zone's, which can be set */
    ZONE_CONFIG_CONTROLLER_NOT_READY, /* it is not in the network */
    ZONE_CONFIG_INVALID,              /* a setting of a controller's or the hot water's */
    ZONE_CONFIG_CONTROLLERS_FULL,     /* ZONE_CONFIG_CIRCUITS control the heating already */
};
#define ZONE_CONFIG_MEMBERS_MAX 7u /* as the tado app has it. A server's zone can have more */

/* --- Commands: what a local protocol reaches through bridge/include/bridge.h -------- */
/* A zone is made with its first device, and goes with its schedule once its last is moved or
 * removed. One whose devices are all lost stays, and can be deleted. */
enum zone_config_rc zone_config_create(const char *name, uint8_t dev, uint8_t *zone);
enum zone_config_rc zone_config_name_set(uint8_t zone, const char *name);
enum zone_config_rc zone_config_delete(uint8_t zone);
/* Puts the device in the zone, out of the one it is in. The first device of
 * a zone measures it until it leaves or the owner chooses another, as with
 * the cloud (PROTOCOL.md:1695): a wireless sensor that joins is a member,
 * and its readings do nothing for the zone until it is chosen. When the one that measures leaves,
 * a sensor takes over, else a wall thermostat, else the first. */
enum zone_config_rc zone_config_device_set(uint8_t dev, uint8_t zone);
enum zone_config_rc zone_config_measuring_set(uint8_t zone, uint8_t dev);
/* bridge/include/bridge.h, bridge_zone_controller_set(). */
enum zone_config_rc zone_config_controller_set(uint8_t zone, uint8_t dev);
enum zone_config_rc zone_config_controller_get(uint8_t zone, uint8_t *dev);
/* bridge/include/bridge.h, bridge_controller_question_get(). */
#define ZONE_CONFIG_CONTROLLER_ZONES 10u /* as tado's help has it. The owner can set more */
uint16_t            zone_config_question_get(uint8_t *dev);
enum zone_config_rc zone_config_question_answer(uint8_t dev, bool yes);
/* bridge/include/bridge.h, bridge_device_wait_get(). */
enum bridge_wait    zone_config_device_wait_get(uint8_t dev);
bool                zone_config_is_unplaced(uint8_t dev);
bool                zone_config_is_new(uint8_t zone);
enum zone_config_rc zone_config_new_clear(uint8_t zone);
/* The device's temperature offset, 0.01 C, where it cannot be learned: a
 * wireless sensor's readings do not tell it. A device that has its documents
 * from here gets it; any other keeps what it has. */
enum zone_config_rc zone_config_offset_set(uint8_t dev, int16_t c100);

/* The controllers and the hot water: bridge/include/bridge.h. */
#define ZONE_CONFIG_CONTROLLERS_MAX 25u /* as SYSTEM_RELAYS_MAX: controlling or not */
/* The numbers of circuits, from 1, and so how many can control the heating: a device's table of
 * them has 11 entries, by the number (freedo tado/config.go:781-783). */
#define ZONE_CONFIG_CIRCUITS 10u
enum zone_config_rc zone_config_controls_set(uint8_t dev, bool controls);
enum zone_config_rc zone_config_controls_get(uint8_t dev, bool *controls);
enum zone_config_rc zone_config_interface_set(uint8_t dev, uint16_t id);
bool                zone_config_interface_get(uint8_t dev, uint16_t *id);
enum zone_config_rc zone_config_water_max_set(uint8_t dev, uint8_t c);
bool                zone_config_water_max_get(uint8_t dev, uint8_t *c);
enum zone_config_rc zone_config_hot_water_set(uint8_t dev);
bool                zone_config_hot_water_get(uint8_t *dev);
enum zone_config_rc zone_config_hot_water_control_set(uint8_t dev);
uint8_t             zone_config_hot_water_control_get(void);
enum zone_config_rc zone_config_hot_water_name_set(const char *name);
const char         *zone_config_hot_water_name_get(void);
/* BRIDGE_DEVICE_NEEDS_*. */
uint8_t zone_config_device_needs_get(uint8_t dev);

/* What an edit is refused with whatever its zone, or ZONE_CONFIG_OK. */
enum zone_config_rc zone_config_check(void);

/* --- The devices' side ------------------------------------------------------------ */
/* Header 4, token 8, ETag 1 + 8, Block2 2 + 3, marker 1, a block of 128. */
#define ZONE_CONFIG_ANSWER_MAX 155u
/* The answer to a read of one of the documents, or of a zone's state by a
 * device that has just been told its zone. False if it is not one, or the
 * device keeps what it has: bridge/coordinator/request.h answers then. */
bool zone_config_document_answer(uint8_t                dev,
                                 const struct coap_msg *m,
                                 uint8_t                out[ZONE_CONFIG_ANSWER_MAX],
                                 size_t                *len);

/* A device speaks of the hot water, though the owner said that the home has none: with its factory
 * settings, or as it has not read its documents yet. The model is not to take it, so that no app
 * shows a hot water that is not there. If it has this bridge's documents it is told to read them,
 * as they have none, at most this often, as one that goes on with it would never rest. */
#define ZONE_CONFIG_REFUSE_MS 3600000u
bool zone_config_hot_water_refuse(uint8_t dev, const struct coap_msg *m, uint32_t now_ms);

/* The device has just paired. If it is in no zone, zone_config_poll() makes it one of its own, now
 * or once nothing is in the way any more (docs/pairing-journey.md). One of a network that was taken
 * over did not pair with this bridge, and gets none by itself: that could split a real one. */
void zone_config_device_paired(uint8_t dev);

/* Before what is known of this device goes, as its slot is not its own any
 * more: the next pass tells the others of its zone, if they have this
 * bridge's documents. by_owner: the owner removed it, so they get them in any
 * case. If it was a controller, its zones have
 * none from now on, and hear of it too; else they stay its own until it is back. Its slot
 * may read as removed already. */
void zone_config_device_drop(uint8_t dev, bool by_owner);

/* After snapshot_load(). */
void zone_config_boot(void);
/* Every pass of the net task's loop once the device list is loaded, as a
 * device that is not in it has left the network: tells the next device that its
 * documents have changed, makes the zones of devices that have paired, and keeps an edit over a
 * restart. */
#define ZONE_CONFIG_TELL_MS  60000u
#define ZONE_CONFIG_TELL_MAX 5u /* then its own hourly look */
void zone_config_poll(uint32_t now_ms);

/* Devices still to read their new documents, a bit per slot. */
uint64_t zone_config_due_get(void);

/* --- Kept over a restart -----------------------------------------------------------
 * In the bridge framework's domain, beside the layout and written with it. The home:
 * version u8 | the devices whose documents are this file's, a bit per slot,
 * u64 little endian | those that have not read the newest, the same | the hot
 * water u8: 0 not set, 1 none, 2 and up that controller's place | the end of the interface
 * identifier of the one to control it from, 5 bytes (all ff not set, all 00 none) | the slot
 * it was last in u8 | the number that a new zone's comes after u8 | then for each zone: number u8 |
 * measuring device's slot u8 | flags u8: bit 0 its devices are still to hear of a change, bit 1 it
 * was created here, bit 2 its controller is none, bit 3 it is the one at the place in bits 4 to 6,
 * bit 7 its measuring device has yet to read that it is | the name's length u8, and in its bits 6
 * and 7 the rest of the place: an image that knows 8 places refuses a record with a higher one |
 * the name; and one with number 0 for the hot water, if it was given a name. The controllers:
 * version u8 | then each place up to the last in use, at least 8: interface identifier, 8 bytes
 * (all ff: free) | interface u16 (0 not known) | the highest water temperature u8, C (0 not set) |
 * its circuit's number u8 (0 none yet) | flags u8, in zone_config.c | the slot it was last in u8
 * (ff: lost) | its kind u8. The question, and what follows a pairing: version u8 | the place of the
 * controller that it is about u8, ff for none | the devices that have paired and have no zone yet,
 * a bit per slot, u64 | the zones that are new, a bit per slot of the model, u16. Version 1 ends
 * after the question. An image with version 1 takes this one for damaged, and writes its own over
 * it with its next change of the zones: then nobody waits. An older one leaves it alone. */
#define ZONE_CONFIG_KEY             0x03u
#define ZONE_CONFIG_CONTROLLERS_KEY 0x05u
#define ZONE_CONFIG_QUESTION_KEY    0x06u
#define ZONE_CONFIG_SAVE_VERSION    11u
#define ZONE_CONFIG_SAVE_HEAD       25u
#define ZONE_CONFIG_SAVE_ZONE       4u /* and its name */
#define ZONE_CONFIG_SAVE_MAX \
    (ZONE_CONFIG_SAVE_HEAD   \
     + (BRIDGE_ZONES_MAX + 1u) * (ZONE_CONFIG_SAVE_ZONE + BRIDGE_ZONE_NAME_MAX - 1u))
#define ZONE_CONFIG_CONTROLLER_LEN   15u
#define ZONE_CONFIG_QUESTION_VERSION 2u
#define ZONE_CONFIG_QUESTION_LEN     12u
#define ZONE_CONFIG_QUESTION_LEN_1   2u /* version 1's */
/* The record has as many places as are in use, but at least the 8 that an older image has. */
#define ZONE_CONFIG_CONTROLLERS_MIN 8u
#define ZONE_CONFIG_CONTROLLERS_LEN (1u + ZONE_CONFIG_CONTROLLERS_MAX * ZONE_CONFIG_CONTROLLER_LEN)

#endif
