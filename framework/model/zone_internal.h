#ifndef ZONE_INTERNAL_H
#define ZONE_INTERNAL_H

/* Shared by the facts (framework/model/zone_model.c) and the zone view
 * (framework/model/zone_view.c) only: the storage the facts keep, which the view
 * reads and fills in its part of, and the calls between the two. Not for
 * a local protocol, which uses zone_model.h and zone_view.h. */

#include "zone_model.h"

extern struct zone_room      zone_rooms[ZONE_ROOMS_MAX];
extern struct zone_device    zone_devs[ZONE_DEVICES_MAX];
extern struct zone_hot_water zone_hw;

/* The used room of the zone, or NULL. */
struct zone_room *zone_find(uint8_t zone);
/* The slot now holds the zone, under this generation, with the facts'
 * defaults. */
void zone_take_slot(struct zone_room *r, uint8_t zone, uint8_t gen);
void zone_set_name(struct zone_room *r, const char *name);

/* The view works out the room's values again (framework/model/zone_view.h): the
 * facts call it after each change to the room or one of its devices. */
void zone_view_refresh(struct zone_room *r);

#endif
