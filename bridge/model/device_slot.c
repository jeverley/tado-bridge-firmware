/* The devices behind the model's slots (bridge/model/device_slot.h). */
#include "model/device_slot.h"

#include "board_interface.h"
#include "bridge_internal.h"
#include "model/device.h"
#include "model/system.h"

#include <string.h>

/* Each slot's generation as the model knows it, for the slots in seen_valid. */
static uint64_t seen_gen, seen_valid;
/* The offline schedule enable last logged, for the slots in offline_known. */
static uint64_t offline_on, offline_known;

/* The slot went to another device since the model last heard its device. */
static bool is_reused(uint8_t dev, bool gen) {
    const uint64_t bit = (uint64_t)1 << dev;
    return (seen_valid & bit) && ((seen_gen & bit) != 0) != gen;
}

static void watch(uint8_t dev, bool gen) {
    const uint64_t bit = (uint64_t)1 << dev;
    seen_valid |= bit;
    seen_gen = gen ? seen_gen | bit : seen_gen & ~bit;
}

void device_slot_watch(uint8_t dev) {
    struct board_device d;
    if (dev < BRIDGE_DEVICES_MAX && board_device_get(dev, &d)) {
        watch(dev, d.gen);
    }
}

void device_slot_clear(uint8_t dev) {
    if (dev >= BRIDGE_DEVICES_MAX) {
        return;
    }
    const uint64_t bit = (uint64_t)1 << dev;
    device_clear(dev);
    system_device_clear(dev);
    offline_known &= ~bit;
    seen_valid &= ~bit;
}

bool device_slot_is_gone(uint8_t dev) {
    struct board_device d;
    return dev < BRIDGE_DEVICES_MAX && (seen_valid >> dev & 1u) && board_device_get(dev, &d)
           && (d.removed || is_reused(dev, d.gen));
}

int device_slot_find(const uint8_t iid[8]) {
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        struct board_device d;
        if (!board_device_get(i, &d) || memcmp(d.iid, iid, 8) != 0) {
            continue;
        }
        if (d.removed || is_reused((uint8_t)i, d.gen)) {
            return -1;
        }
        watch((uint8_t)i, d.gen);
        return (int)i;
    }
    return -1;
}

bool device_slot_iid_get(uint8_t dev, uint8_t iid[8]) {
    struct board_device d;
    if (dev >= BRIDGE_DEVICES_MAX || !board_device_get(dev, &d) || d.removed) {
        return false;
    }
    /* The slot went to another device, which has not spoken yet: what the
     * model holds is still the old one's, so nothing may go to the new one. */
    if (is_reused(dev, d.gen)) {
        return false;
    }
    memcpy(iid, d.iid, 8);
    return true;
}

void device_slot_serial_get(uint8_t dev, uint8_t packed[8]) {
    struct board_device d;
    if (dev < BRIDGE_DEVICES_MAX && board_device_get(dev, &d)) {
        memcpy(packed, d.serial, 8);
    } else {
        memset(packed, 0, 8);
    }
}

void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]) {
    uint8_t iid[8];
    if (device_slot_iid_get(dev, iid)) {
        board_device_serial_set(dev, iid, packed);
    }
}

void device_slot_id_get(uint8_t dev, uint8_t id[DEVICE_SLOT_ID_LEN]) {
    struct board_device d;
    if (dev < BRIDGE_DEVICES_MAX && board_device_get(dev, &d) && !is_reused(dev, d.gen)) {
        memcpy(id, d.iid + sizeof d.iid - DEVICE_SLOT_ID_LEN, DEVICE_SLOT_ID_LEN);
    } else {
        memset(id, 0, DEVICE_SLOT_ID_LEN);
    }
}

void device_slot_offline_set(uint8_t dev, bool on) {
    if (dev >= BRIDGE_DEVICES_MAX) {
        return;
    }
    uint64_t bit = (uint64_t)1 << dev;
    if ((offline_known & bit) && ((offline_on & bit) != 0) == on) {
        return;
    }
    offline_known |= bit;
    offline_on = on ? offline_on | bit : offline_on & ~bit;
    bridge_log("bridge: device %u (zone %u): offline schedules (02b3) %s",
               (unsigned)dev,
               (unsigned)bridge_device_get(dev)->zone,
               on ? "on" : "off");
}
