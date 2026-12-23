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
 * reaches (bridge/model/system.h): the offset, and of the wall thermostat
 * that drives the boiler its interface, the circuit's document and whether
 * it drives the hot water. That thermostat has a record for every zone, so
 * every edit reaches it, and its boiler pauses for the seconds it takes to
 * read. Without its interface it would drive no boiler, and with a wrong
 * one it stops (PROTOCOL.md:626-645).
 *
 * A zone's controller is what calls the boiler for it: the device that
 * drives the boiler, or none, and then no document of the zone names one.
 * What the server set is learned (bridge/model/system.h), and goes on until
 * the owner sets another.
 *
 * A wireless receiver does the job of a wall thermostat that drives the boiler,
 * and gets the same documents, as tanoclo has it (lib/db-zones/state.js). That is not
 * proven: no capture has its own. It measures nothing, so it is in no zone and has no
 * offset. Not possible here: a second device beside the one that drives the
 * boiler that could do so too, as a wall thermostat that only measures, whose
 * documents are not known either.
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
    ZONE_CONFIG_WALL,         /* a second device that could drive the boiler */
    ZONE_CONFIG_UNKNOWN_KIND, /* a device has not said yet what it is */
    ZONE_CONFIG_NOT_LEARNED,  /* something a device would lose is not known yet */
    ZONE_CONFIG_OFFSET,       /* more than 10 C either way */
    ZONE_CONFIG_CONTROLLER, /* the device cannot be the zone's, or the zone keeps the one it has */
    ZONE_CONFIG_NOT_FOR_ZONE, /* it is never in one: a receiver, or the hot water's control */
    ZONE_CONFIG_NO_NETWORK,   /* no network since the start: which devices are left is not known */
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

/* What follows if the owner removes the device, BRIDGE_REMOVAL_* bits
 * (bridge/include/bridge.h). ZONE_CONFIG_NO_DEVICE or _NO_NETWORK: it cannot. */
enum zone_config_rc zone_config_removal_effects_get(uint8_t dev, uint8_t *effects);

/* Before what is known of this device goes, as its slot is not its own any
 * more: the next pass tells the others of its zone, if they have this
 * bridge's documents. by_owner: the owner removed it, so they get them as
 * soon as those can be made, also after a restart. If it drove the boiler, the
 * zones it was the controller of have none, and hear of it too. */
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
 * u64 little endian | then for each zone: number u8 | measuring device's slot u8
 * | flags u8: bit 0 its devices are still to hear that the owner removed one, bit 1
 * its controller was set here, bit 2 to none | the name's length u8 | the name. */
#define ZONE_CONFIG_KEY          0x03u
#define ZONE_CONFIG_SAVE_VERSION 4u
#define ZONE_CONFIG_SAVE_MAX     (9u + BRIDGE_ZONES_MAX * (4u + BRIDGE_ZONE_NAME_MAX - 1u))

#endif
