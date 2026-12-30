#ifndef DEVICE_SLOT_H
#define DEVICE_SLOT_H

/* The devices behind the model's slots: the board's device list
 * (board_device_get() in bridge/include/board_interface.h), and noticing that a slot
 * went to another device. Framework's task only; host test
 * tests/host/test_bridge.c. */

#include <stdbool.h>
#include <stdint.h>

/* The slot of the device with this interface identifier, or -1 if it has
 * none, was removed, or the model still holds the slot's device before
 * (device_slot_is_gone()). */
int device_slot_find(const uint8_t iid[8]);
/* The slot of one that the board's list still has as removed, or -1. It can be out of date for a
 * moment: a device that pairs again during a write of the list is put back after it. */
int device_slot_find_removed(const uint8_t iid[8]);
/* The device that the model holds in this slot was removed, or the slot went
 * to another: what is held of it has to go (bridge/bridge_network.c). */
bool device_slot_is_gone(uint8_t dev);
/* The interface identifier of the device in this slot, false if it has none
 * or was removed. */
bool device_slot_iid_get(uint8_t dev, uint8_t iid[8]);

/* The packed serial kept for the slot (all 0 for none), and a new one to
 * keep. A read just after may still give the old one. */
void device_slot_serial_get(uint8_t dev, uint8_t packed[8]);
void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]);

/* The id of the device that the model's slot is about, to keep over a
 * restart (storage/snapshot.h): the end of its interface identifier, whose
 * first three bytes are the maker's and the same for every device. All 0 if
 * the slot is empty, or went to another device that has not spoken yet. A
 * device that left keeps its slot, and its id here. */
#define DEVICE_SLOT_ID_LEN 5u
void device_slot_id_get(uint8_t dev, uint8_t id[DEVICE_SLOT_ID_LEN]);
/* From now on the model notices when the slot goes to another device, though
 * its device has not spoken yet. */
void device_slot_watch(uint8_t dev);
/* What the model holds of the slot's device goes. */
void device_slot_clear(uint8_t dev);

/* Whether the server has offline schedules on for this device (02b3 of its
 * document, or its own GET h/<home>/z/<N>/sched, which it sends only with
 * them on). A device with them on fetches its zone's schedule through the
 * bridge (docs/bridge.md "Schedules"). Called each time it is seen;
 * the first and each change are logged. */
void device_slot_offline_set(uint8_t dev, bool on);

#endif
