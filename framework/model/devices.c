/* The devices behind the model's slots (framework/model/devices.h). */
#include "devices.h"

#include "framework_internal.h"
#include "framework_port.h"
#include "local_learn.h"
#include "zone_model.h"

#include <string.h>

/* Each slot's generation as the model knows it, for the slots in seen_valid. */
static uint64_t seen_gen, seen_valid;
/* The offline schedule enable last logged, for the slots in offline_known. */
static uint64_t offline_on, offline_known;

int device_slot(const uint8_t iid[8]) {
    for (unsigned i = 0; i < ZONE_DEVICES_MAX; i++) {
        struct port_device d;
        if (!port_device(i, &d) || memcmp(d.iid, iid, 8) != 0) {
            continue;
        }
        if (d.removed) {
            return -1;
        }
        uint64_t bit = (uint64_t)1 << i;
        if ((seen_valid & bit) && ((seen_gen & bit) != 0) != d.gen) {
            zone_model_device_clear((uint8_t)i);
            local_learn_device_clear((uint8_t)i);
            offline_known &= ~bit;
        }
        seen_valid |= bit;
        seen_gen = d.gen ? seen_gen | bit : seen_gen & ~bit;
        return (int)i;
    }
    return -1;
}

bool device_iid(uint8_t dev, uint8_t iid[8]) {
    struct port_device d;
    if (dev >= ZONE_DEVICES_MAX || !port_device(dev, &d) || d.removed) {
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

void device_serial_get(uint8_t dev, uint8_t packed[8]) {
    struct port_device d;
    if (dev < ZONE_DEVICES_MAX && port_device(dev, &d)) {
        memcpy(packed, d.serial, 8);
    } else {
        memset(packed, 0, 8);
    }
}

void device_serial_set(uint8_t dev, const uint8_t packed[8]) {
    uint8_t iid[8];
    if (device_iid(dev, iid)) {
        port_device_serial(dev, iid, packed);
    }
}

void device_gens_get(uint8_t out[8]) {
    for (unsigned i = 0; i < 8u; i++) {
        out[i] = (uint8_t)(seen_gen >> (8u * i));
    }
}

void device_gens_set(const uint8_t in[8]) {
    seen_gen = 0;
    for (unsigned i = 0; i < 8u; i++) {
        seen_gen |= (uint64_t)in[i] << (8u * i);
    }
    seen_valid = ~(uint64_t)0;
}

void device_offline(uint8_t dev, bool on) {
    if (dev >= ZONE_DEVICES_MAX) {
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
                  (unsigned)zone_model_device(dev)->zone,
                  on ? "on" : "off");
}
