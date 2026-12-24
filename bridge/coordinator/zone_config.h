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
 * A new document first empties the device's store, so it must hold all the
 * device had. An edit is refused until that is known of each device it
 * reaches: its offset (bridge/model/system.h). A wireless sensor's cannot be
 * learned, and is taken as 0.
 *
 * The bridge decides how the home is set up. Which device drives the boiler,
 * its interface, the highest water temperature, the hot water and each zone's
 * controller are settings here. What was seen of a server's gives each its first
 * value, once. The device that drives the boiler has a record for every zone it
 * heats, so every edit reaches it, and its boiler pauses for the seconds it takes
 * to read. Without its interface it would drive no boiler, and with a wrong one
 * it stops (PROTOCOL.md:626-645). So while one of its settings is missing it alone
 * is held back, with the documents it has, and the zones can still be edited:
 * all but an edit that takes a heated zone's measuring device from it, as it
 * would go on with that one's last call for heat.
 *
 * A zone's controller is what calls the boiler for it: the device that
 * drives the boiler, or none, and then no document of the zone names one.
 *
 * A wireless receiver does the job of a wall thermostat that drives the boiler,
 * and gets the same documents, as tanoclo has it (lib/db-zones/state.js). That is not
 * proven: no capture has its own. It measures nothing, so it is in no zone and has no
 * offset. Not possible here: to edit a zone with a wall thermostat that does not
 * drive the boiler, as no capture has the documents of one.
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
    ZONE_CONFIG_NO_DEVICE,    /* not in the network, or not of a known kind */
    ZONE_CONFIG_NOT_IN_ZONE,  /* the measuring device must be of the zone */
    ZONE_CONFIG_FULL,         /* BRIDGE_ZONES_MAX zones, or ZONE_CONFIG_MEMBERS_MAX devices */
    ZONE_CONFIG_NAME,         /* empty, too long, or with control characters */
    ZONE_CONFIG_HAS_DEVICES,  /* move them first: a device cannot be told to have no zone */
    ZONE_CONFIG_WALL,         /* the zone has a wall thermostat that does not drive the boiler */
    ZONE_CONFIG_UNKNOWN_KIND, /* a device has not said yet what it is */
    ZONE_CONFIG_NOT_LEARNED,  /* something a device would lose is not known yet */
    ZONE_CONFIG_OFFSET,       /* more than 10 C either way */
    ZONE_CONFIG_CONTROLLER, /* the device cannot be the zone's, or the zone keeps the one it has */
    ZONE_CONFIG_NOT_FOR_ZONE, /* it is never in one: a receiver, or the hot water's control */
    ZONE_CONFIG_NO_NETWORK,   /* no network since the start: which devices are left is not known */
    ZONE_CONFIG_BOILER_NOT_SET,   /* which device drives the boiler, or that none does */
    ZONE_CONFIG_BOILER_NOT_READY, /* that device cannot be told now */
    ZONE_CONFIG_BOILER_IN_USE,    /* another one drives it, and would go on */
    ZONE_CONFIG_INVALID,          /* a setting of the boiler's or the hot water's */
};
#define ZONE_CONFIG_MEMBERS_MAX 16u /* a device keeps 16 addresses (PROTOCOL.md:1440) */

/* --- Commands: what a local protocol reaches through bridge/include/bridge.h -------- */
enum zone_config_rc zone_config_create(const char *name, uint8_t *zone);
enum zone_config_rc zone_config_name_set(uint8_t zone, const char *name);
enum zone_config_rc zone_config_delete(uint8_t zone);
/* Puts the device in the zone, out of the one it is in. The first device of
 * a zone measures it until it leaves or the owner chooses another, as with
 * the cloud (PROTOCOL.md:1695): a wireless sensor that joins is a member,
 * and its readings do nothing for the zone until it is chosen. */
enum zone_config_rc zone_config_device_set(uint8_t dev, uint8_t zone);
enum zone_config_rc zone_config_measuring_set(uint8_t zone, uint8_t dev);
/* bridge/include/bridge.h, bridge_zone_controller_set(). */
enum zone_config_rc zone_config_controller_set(uint8_t zone, uint8_t dev);
enum zone_config_rc zone_config_controller_get(uint8_t zone, uint8_t *dev);
/* The device's temperature offset, 0.01 C, where it cannot be learned: a
 * wireless sensor's readings do not tell it. A device that has its documents
 * from here gets it; any other keeps what it has. */
enum zone_config_rc zone_config_offset_set(uint8_t dev, int16_t c100);

/* The boiler and the hot water: bridge/include/bridge.h. */
enum zone_config_rc zone_config_boiler_set(uint8_t dev);
enum zone_config_rc zone_config_boiler_get(uint8_t *dev);
enum zone_config_rc zone_config_boiler_effects_get(uint8_t dev, uint8_t *effects);
enum zone_config_rc zone_config_measuring_effects_get(uint8_t zone, uint8_t *effects);
enum zone_config_rc zone_config_interface_set(uint16_t id);
bool                zone_config_interface_get(uint16_t *id);
enum zone_config_rc zone_config_water_max_set(uint8_t c);
bool                zone_config_water_max_get(uint8_t *c);
enum zone_config_rc zone_config_hot_water_set(uint8_t dev);
bool                zone_config_hot_water_get(uint8_t *dev);
enum zone_config_rc zone_config_hot_water_control_set(uint8_t dev);
uint8_t             zone_config_hot_water_control_get(void);
/* BRIDGE_BOILER_NEEDS_*; 0 also if nothing drives a boiler. */
uint8_t zone_config_boiler_needs_get(void);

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

/* What follows if the owner removes the device, BRIDGE_EFFECT_* bits
 * (bridge/include/bridge.h). ZONE_CONFIG_NO_DEVICE or _NO_NETWORK: it cannot. */
enum zone_config_rc zone_config_removal_effects_get(uint8_t dev, uint8_t *effects);

/* Before what is known of this device goes, as its slot is not its own any
 * more: the next pass tells the others of its zone, if they have this
 * bridge's documents. by_owner: the owner removed it, so they get them as
 * soon as those can be made, also after a restart. If it drove the boiler, none
 * does from now on, and the zones it was the controller of hear of it too. Its slot
 * may read as removed already. */
void zone_config_device_drop(uint8_t dev, bool by_owner);

/* After snapshot_load(). */
void zone_config_boot(void);
/* Every pass of the net task's loop once the device list is loaded, as a
 * device that is not in it has left the network: tells the next device that its
 * documents have changed, and keeps an edit over a restart. */
#define ZONE_CONFIG_TELL_MS  60000u
#define ZONE_CONFIG_TELL_MAX 5u /* then its own hourly look */
void zone_config_poll(uint32_t now_ms);

/* Devices still to read their new documents, a bit per slot. */
uint64_t zone_config_due_get(void);

/* --- Kept over a restart -----------------------------------------------------------
 * In the bridge framework's domain, beside the layout and written with it:
 * version u8 | the devices whose documents are this file's, a bit per slot,
 * u64 little endian | those that have not read the newest, the same | the
 * interface identifier of the device that drives the boiler (all ff not set, all
 * 00 none) | its interface u16 (0 not known) | the highest water temperature u8, C
 * (0 not set) | the hot water u8: 0 not set, 1 none, 2 that device's | the end of
 * the identifier of the one to control it from, 5 bytes, as the other | u8: 1 if that device is
 * still to hear of a change once it is back | then for each zone: number u8 | measuring device's
 * slot u8 | flags u8: bit 0 its devices are still to hear of a change, bit 1 its controller is none
 * | the name's length u8 | the name. */
#define ZONE_CONFIG_KEY          0x03u
#define ZONE_CONFIG_SAVE_VERSION 6u
#define ZONE_CONFIG_SAVE_HEAD    35u
#define ZONE_CONFIG_SAVE_MAX \
    (ZONE_CONFIG_SAVE_HEAD + BRIDGE_ZONES_MAX * (4u + BRIDGE_ZONE_NAME_MAX - 1u))

#endif
