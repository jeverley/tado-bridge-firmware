#ifndef DEVICE_SLOT_H
#define DEVICE_SLOT_H

/* The devices behind the model's slots: the board's device list
 * (port_device_get() in framework/include/framework_port.h), and noticing that a slot
 * went to another device. Framework's task only; host test
 * tests/host/test_framework.c. */

#include <stdbool.h>
#include <stdint.h>

/* The slot of the device with this interface identifier, or -1 if it has
 * none or was removed. If the slot had another device before, what the model
 * holds of that one goes first. */
int device_slot_find(const uint8_t iid[8]);
/* The interface identifier of the device in this slot, false if it has none
 * or was removed. */
bool device_slot_iid_get(uint8_t dev, uint8_t iid[8]);

/* The packed serial kept for the slot (all 0 for none), and a new one to
 * keep. A read just after may still give the old one. */
void device_slot_serial_get(uint8_t dev, uint8_t packed[8]);
void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]);

/* Each slot's generation as the model knows it, 64 bits little endian, and
 * the ones kept over a restart (storage/snapshot.h), which then count for every
 * slot: one that went to another device while the bridge was off is
 * noticed too. */
void device_slot_generations_get(uint8_t out[8]);
void device_slot_generations_set(const uint8_t in[8]);

/* Whether the server has offline schedules on for this device (02b3 of its
 * document, or its own GET h/<home>/z/<N>/sched, which it sends only with
 * them on). A device with them on fetches its zone's schedule through the
 * bridge (docs/local-framework.md "Schedules"). Called each time it is seen;
 * the first and each change are logged. */
void device_slot_offline_set(uint8_t dev, bool on);

#endif
