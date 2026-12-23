#ifndef SNAPSHOT_H
#define SNAPSHOT_H

/* The snapshot of the model, kept over a restart in its key-value store
 * (bridge/storage/kvs.h), whatever local protocol shows it:
 *   key 0  each zone's kind and the hot water's zone (bridge/messaging/exchange.h
 *          "Kept over a restart");
 *   key 1  the layout (bridge/model/zone.h), so that a start shows the
 *          last run's zones and devices before their reports come in again,
 *          then the id of each slot's device (model/device_slot.h). All
 *          that is kept names a device by its slot in the board's device
 *          list, which is written at other times: after a power cut a slot
 *          may be another device's. snapshot_devices_check() finds those;
 *   key 2  the system configuration, for running with no server
 *          (bridge/model/system.h). It is loaded only with the layout, whose
 *          ids tell whether a slot still holds the same device.
 *
 * Wear: the three are compared with the store every SNAPSHOT_LOOK_MS, and
 * written only when they differ from it and were the same at two looks in a
 * row, so a value still settling waits, and devices that come in one by one
 * after a start share a write. After SNAPSHOT_WRITES of these writes there
 * is one an hour at most, whatever a device keeps changing: 24 a day over two
 * sectors of 100,000 erases each is more than 20 years. An edit by the owner
 * is written at once (snapshot_save()). A power cut loses about the last
 * minute of what was learned, or the last hour once the writes are used up.
 *
 * A protocol keeps its own state under its own keys, as HomeKit would the
 * hash of what it last showed.
 *
 * Domain 0x01 is the bridge framework's. A protocol's own reset leaves it
 * alone, as these belong to the tado network, not of a pairing. A factory
 * reset, which ends that network, clears it
 * (local_protocol_reset_request()).
 *
 * Net task only. Hardware independent: the model, the messages and the store
 * alone; host test tests/host/test_exchange.c. */

#include "model/device_slot.h"
#include "model/zone.h"

#include <stdbool.h>
#include <stdint.h>

#define SNAPSHOT_KEY_ZONES  0x00u
#define SNAPSHOT_KEY_LAYOUT 0x01u
#define SNAPSHOT_KEY_SYSTEM 0x02u
#define SNAPSHOT_LAYOUT_LEN (ZONE_LAYOUT_LEN + DEVICE_SLOT_ID_LEN * BRIDGE_DEVICES_MAX)
#define SNAPSHOT_LOOK_MS    30000u
#define SNAPSHOT_WRITES     16u
#define SNAPSHOT_REFILL_MS  3600000u

/* What was loaded at the start. */
#define SNAPSHOT_LOADED_ZONES  0x01u
#define SNAPSHOT_LOADED_LAYOUT 0x02u
#define SNAPSHOT_LOADED_SYSTEM 0x04u

/* Once, after local_protocol_boot() (the store is loaded by then) and
 * before the first relayed message: empties the model and loads into it what
 * was kept. SNAPSHOT_LOADED_* bits. */
unsigned snapshot_load(void);

/* Before each message is read and each pass: once the board has its network
 * and the list of its devices, the slots that do not hold the device that was
 * kept for them, a bit each. What was loaded for those is for the caller to
 * drop. 0 before that and ever after. Until then nothing is written, so a
 * start without the network loses nothing. */
uint64_t snapshot_devices_check(void);
/* That is done: an empty slot now means that its device left. */
bool snapshot_is_checked(void);

/* Every pass of the net task's loop. */
void snapshot_poll(uint32_t now_ms);

/* All of it where it differs from the store, without waiting: an edit. */
void snapshot_save(uint32_t now_ms);

/* The store holds all of it. True before snapshot_devices_check() is done, as
 * nothing can be learned or edited until then. */
bool snapshot_is_saved(void);

#endif
