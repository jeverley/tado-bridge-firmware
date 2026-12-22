/* The devices behind the model's slots (framework/model/device_slot.h). */
#include "model/device_slot.h"

#include "framework_internal.h"
#include "framework_port.h"
#include "model/device.h"
#include "model/system.h"

#include <string.h>

/* Each slot's generation as the model knows it, for the slots in seen_valid. */
static uint64_t seen_gen, seen_valid;
/* The offline schedule enable last logged, for the slots in offline_known. */
static uint64_t offline_on, offline_known;

int device_slot_find(const uint8_t iid[8]) {
    for (unsigned i = 0; i < LOCAL_DEVICES_MAX; i++) {
        struct port_device d;
        if (!port_device_get(i, &d) || memcmp(d.iid, iid, 8) != 0) {
            continue;
        }
        if (d.removed) {
            return -1;
        }
        uint64_t bit = (uint64_t)1 << i;
        if ((seen_valid & bit) && ((seen_gen & bit) != 0) != d.gen) {
            device_clear((uint8_t)i);
            system_device_clear((uint8_t)i);
            offline_known &= ~bit;
        }
        seen_valid |= bit;
        seen_gen = d.gen ? seen_gen | bit : seen_gen & ~bit;
        return (int)i;
    }
    return -1;
}

bool device_slot_iid_get(uint8_t dev, uint8_t iid[8]) {
    struct port_device d;
    if (dev >= LOCAL_DEVICES_MAX || !port_device_get(dev, &d) || d.removed) {
        return false;
    }
    /* The slot went to another device, which has not spoken yet: what the
     * model holds is still the old one's, so nothing may go to the new one. */
    const uint64_t bit = (uint64_t)1 << dev;
    if ((seen_valid & bit) && ((seen_gen & bit) != 0) != d.gen) {
        return false;
    }
    memcpy(iid, d.iid, 8);
    return true;
}

void device_slot_serial_get(uint8_t dev, uint8_t packed[8]) {
    struct port_device d;
    if (dev < LOCAL_DEVICES_MAX && port_device_get(dev, &d)) {
        memcpy(packed, d.serial, 8);
    } else {
        memset(packed, 0, 8);
    }
}

void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]) {
    uint8_t iid[8];
    if (device_slot_iid_get(dev, iid)) {
        port_device_serial_set(dev, iid, packed);
    }
}

void device_slot_generations_get(uint8_t out[8]) {
    for (unsigned i = 0; i < 8u; i++) {
        out[i] = (uint8_t)(seen_gen >> (8u * i));
    }
}

void device_slot_generations_set(const uint8_t in[8]) {
    seen_gen = 0;
    for (unsigned i = 0; i < 8u; i++) {
        seen_gen |= (uint64_t)in[i] << (8u * i);
    }
    seen_valid = ~(uint64_t)0;
}

void device_slot_offline_set(uint8_t dev, bool on) {
    if (dev >= LOCAL_DEVICES_MAX) {
        return;
    }
    uint64_t bit = (uint64_t)1 << dev;
    if ((offline_known & bit) && ((offline_on & bit) != 0) == on) {
        return;
    }
    offline_known |= bit;
    offline_on = on ? offline_on | bit : offline_on & ~bit;
    framework_log("local: device %u (zone %u): offline schedules (02b3) %s",
                  (unsigned)dev,
                  (unsigned)local_device_get(dev)->zone,
                  on ? "on" : "off");
}
