#ifndef LOCAL_KEEP_H
#define LOCAL_KEEP_H

/* What the local framework keeps over a restart in its key-value store
 * (src/local/model/local_kvs.h), whatever local protocol shows it:
 *   key 0  each zone's kind and the hot water's zone (src/local/model/zone_feed.h
 *          "Kept over a restart");
 *   key 1  the layout (src/local/model/zone_view.h), then each device list
 *          slot's generation (local_keep_port_gens()), so that a start shows
 *          the last run's rooms and devices before their reports come in
 *          again, and a slot that went to another device meanwhile is not
 *          shown with the old one's room;
 *   key 2  what was learned for running with no server
 *          (src/local/model/local_learn.h). It is loaded only with the layout, whose
 *          generations tell whether a slot still holds the same device.
 *
 * Wear: the three are compared with the store every LOCAL_KEEP_LOOK_MS, and
 * written only when they differ from it and were the same at two looks in a
 * row, so a value still settling waits, and devices that come in one by one
 * after a start share a write. After LOCAL_KEEP_WRITES of these writes there
 * is one an hour at most, whatever a device keeps changing: 24 a day over two
 * sectors of 100,000 erases each is more than 20 years. An edit by the owner
 * is written at once (local_keep_now()). A power cut loses about the last
 * minute of what was learned, or the last hour once the writes are used up.
 *
 * A protocol keeps its own state under its own keys, as HomeKit would the
 * hash of what it last showed.
 *
 * Domain 0x01 is the local framework's. A protocol's own reset leaves it
 * alone, as these are facts of the tado network, not of a pairing. A factory
 * reset, which ends that network, clears it
 * (local_protocol_reset_request()).
 *
 * Net task only. Hardware independent: the store, the feed and the view
 * alone, and the port below; host test tests/host/test_zone_feed.c. */

#include "zone_view.h"

#include <stdbool.h>
#include <stdint.h>

#define LOCAL_KEEP_KEY_ZONES  0x00u
#define LOCAL_KEEP_KEY_LAYOUT 0x01u
#define LOCAL_KEEP_KEY_LEARN  0x02u
#define LOCAL_KEEP_LAYOUT_LEN (ZONE_VIEW_LAYOUT_LEN + 8u)
#define LOCAL_KEEP_LOOK_MS    30000u
#define LOCAL_KEEP_WRITES     16u
#define LOCAL_KEEP_REFILL_MS  3600000u

/* What was loaded at the start. */
#define LOCAL_KEEP_LOADED_ZONES  0x01u
#define LOCAL_KEEP_LOADED_LAYOUT 0x02u
#define LOCAL_KEEP_LOADED_LEARN  0x04u

/* Once, after local_protocol_boot() (the store is loaded by then) and
 * before the first relayed message: empties the model and loads into it what
 * was kept. LOCAL_KEEP_LOADED_* bits. */
unsigned local_keep_boot(void);

/* Every pass of the net task's loop. */
void local_keep_poll(uint32_t now_ms);

/* All of it where it differs from the store, without waiting: an edit. */
void local_keep_now(uint32_t now_ms);

/* The store holds all of it. */
bool local_keep_saved(void);

/* Port: each device list slot's generation as the model knows it, 64 bits
 * little endian (src/local/local_port.c on the bridge), and the ones kept,
 * which then count for every slot. */
void local_keep_port_gens(uint8_t out[8]);
void local_keep_port_set_gens(const uint8_t in[8]);

#endif
