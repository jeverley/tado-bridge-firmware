#ifndef ZONE_VIEW_H
#define ZONE_VIEW_H

/* The zone view of the local model (docs/local-framework.md "The local
 * framework"): what the rooms and devices of the facts
 * (framework/model/zone_model.h) show to a local protocol. A room's temperature,
 * humidity, demand and heating are worked out here from its devices, each
 * time one of them reports, and kept in struct zone_room, so a read costs
 * nothing and a change sets the room's change bits. Here too: which rooms
 * and devices are shown, the devices' names, the layout kept over a
 * restart (framework/model/local_keep.h) and a hash of what is shown.
 *
 * Nothing here knows the protocol: HomeKit could show a thermostat for each room
 * shown and sensors for each device shown, and another protocol could show
 * the same view, or read the facts and make its own.
 *
 * What a protocol may read of it is declared in framework/include/local.h.
 *
 * Net task only. Hardware independent (tests/host/test_zone_model.c). */

#include "zone_model.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- Layout ----------------------------------------------------------------------- */
/* What is shown, kept over a restart (framework/model/local_keep.h) so that a
 * start does not drop what the reports have not filled in yet: a version
 * byte, the hot water (0 or 1), each room slot's zone and its generation
 * (bit 0) and use (bit 1), then each device's zone and kind. Rooms come
 * back in their slots, named as zone_model_room_ensure() names them.
 * Version 1 had no rooms and is not loaded. */
#define ZONE_VIEW_LAYOUT_VERSION 2u
#define ZONE_VIEW_LAYOUT_LEN     (2u + 2u * ZONE_ROOMS_MAX + 2u * ZONE_DEVICES_MAX)
void zone_view_layout_save(uint8_t out[ZONE_VIEW_LAYOUT_LEN]);
/* False, changing nothing, if it is not a layout of this version. */
bool zone_view_layout_load(const uint8_t *in, size_t len);

#endif
