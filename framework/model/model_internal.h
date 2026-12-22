#ifndef ZONE_INTERNAL_H
#define ZONE_INTERNAL_H

/* Shared by the facts (framework/model/device.c) and the zone view
 * (framework/model/zone.c) only: the storage the facts keep, which the view
 * reads and fills in its part of, and the calls between the two. Not for
 * a local protocol, which uses model/device.h and model/zone.h. */

#include "model/device.h"

extern struct local_zone      zone_list[LOCAL_ZONES_MAX];
extern struct local_device    device_list[LOCAL_DEVICES_MAX];
extern struct local_hot_water hot_water;

/* The used room of the zone, or NULL. */
struct local_zone *zone_find(uint8_t zone);
/* The slot now holds the zone, under this generation, with the facts'
 * defaults. */
void zone_slot_init(struct local_zone *r, uint8_t zone, uint8_t gen);
void zone_name_set(struct local_zone *r, const char *name);

/* The view works out the room's values again (framework/model/zone.h): the
 * facts call it after each change to the room or one of its devices. */
void zone_climate_update(struct local_zone *r);

#endif
