#ifndef HK_DEVICE_DB_H
#define HK_DEVICE_DB_H

/* The zone, device and hot water accessories (docs/homekit.md "One model
 * of zones and devices"). Each zone of the model (bridge/include/bridge.h)
 * has a thermostat: its measuring device's temperature and humidity, its
 * setpoint, mode, heating and heating demand. Each device has a sensor:
 * its own temperature and humidity, and its battery. HomeKit's instance
 * IDs need only be unique within an accessory, so every zone shares the
 * same const services, and every device too, and the accessories
 * themselves are const: one for each zone slot and each device list slot,
 * under each generation, in flash. Only the bridged accessory list
 * (src/homekit/hk_app.c) is in RAM, a pointer for each accessory shown.
 * The callbacks find the zone or device from the accessory's aid, and the
 * values, the name, the model and the serial number come from the model
 * and the ports below; nothing is copied here.
 *
 * aid: 1 the bridge, HK_AID_HOT_WATER the hot water, HK_AID_DEVICE(slot +
 * 64 * generation) a device, HK_AID_ZONE(zone slot + 16 * generation) a
 * zone. The device list never moves a device to another slot, and gives a
 * removed device its own slot back if it pairs again (src/devlist.h), so a
 * device keeps its aid, and the Home app its room and name for it, while
 * other devices come and go. A slot moves to another device only under its
 * other generation, so the new device gets another aid and never the old
 * one's room and name. Zone slots work the same way: a zone keeps its slot
 * over restarts, and a slot given to another zone flips its generation
 * (bridge/model/zone.h, zone_add()). */

#include "HAP.h"
#include "bridge.h"

#include <stddef.h>
#include <stdint.h>

#define HK_AID_HOT_WATER 2u
#define HK_AID_DEVICE0   16u
#define HK_AID_DEVICE(i) (HK_AID_DEVICE0 + (uint32_t)(i))
/* The accessory of a slot under a generation: an index of
 * hk_device_accessories[]. */
#define HK_DEVICE_ACCESSORY(dev, gen) ((size_t)(dev) + ((gen) ? (size_t)BRIDGE_DEVICES_MAX : 0u))
#define HK_AID_ZONE0                  160u
#define HK_AID_ZONE(i)                (HK_AID_ZONE0 + (uint32_t)(i))
/* ... and of a zone slot: an index of hk_zone_accessories[]. */
#define HK_ZONE_ACCESSORY(slot, gen) ((size_t)(slot) + ((gen) ? (size_t)BRIDGE_ZONES_MAX : 0u))
_Static_assert(HK_AID_DEVICE(2u * BRIDGE_DEVICES_MAX) <= HK_AID_ZONE0,
               "device and zone aids apart");

/* Attributes (services and characteristics) of one accessory, and how many
 * of them notify; src/homekit/hk_app.c sizes the ADK's storage from these
 * (tests/host/test_hk_accessories.c counts them from the services). */
#define HK_DEVICE_ATTRIBUTES    (9u + 2u + 2u + 4u) /* information, temperature, humidity, battery */
#define HK_DEVICE_NOTIFYING     4u
#define HK_ZONE_ATTRIBUTES      (9u + 8u) /* information, thermostat with the demand */
#define HK_ZONE_NOTIFYING       6u
#define HK_HOT_WATER_ATTRIBUTES (9u + 2u) /* information, switch */
#define HK_HOT_WATER_NOTIFYING  1u

/* The accessory of each device list slot under each generation; hk_app.c
 * lists those shown. */
extern const HAPAccessory      hk_device_accessories[2u * BRIDGE_DEVICES_MAX];
extern const HAPAccessory      hk_zone_accessories[2u * BRIDGE_ZONES_MAX];
extern const HAPService *const hk_hot_water_services[];

/* The slot of a device accessory, of either generation, or -1 (any other
 * accessory). */
int hk_device_db_dev(const HAPAccessory *accessory);
/* The zone slot of a zone accessory, of either generation, or -1. */
int hk_device_db_zone(const HAPAccessory *accessory);

/* Port: a serial number for a device whose tado serial is not known yet
 * (bridge_device_serial_get()), NUL ended within n; false if it has none
 * (src/homekit/hk_app.c: from the device list). */
bool hk_device_db_port_serial(uint8_t dev, char *buf, size_t n);
/* Port: a zone's serial number, made from the bridge's and the zone
 * number, NUL ended within n. */
bool hk_device_db_port_zone_serial(uint8_t zone, char *buf, size_t n);

/* Raises HomeKit events on the accessory for the change bits of
 * bridge_zone_changes_take() (a zone accessory), bridge_device_changes_take() (a
 * device's) or bridge_hot_water_changes_take(). */
void hk_device_db_raise(HAPAccessoryServerRef *server,
                        const HAPAccessory    *accessory,
                        uint8_t                changed);

#endif
