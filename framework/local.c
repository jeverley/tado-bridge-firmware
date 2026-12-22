/* The reads of the interface (framework/include/local.h) that put together more than
 * one part of the local model. The others are the model's own. */
#include "local.h"

#include "messaging/exchange.h"
#include "model/devices.h"
#include "storage/kvs.h"
#include "storage/snapshot.h"

bool local_device_is_present(uint8_t dev) {
    uint8_t iid[8];
    return device_iid_get(dev, iid);
}

bool local_is_saved(void) {
    return kvs_is_saved() && snapshot_is_saved();
}

enum local_rc local_schedule_now_get(uint8_t zone, struct local_schedule_now *s) {
    struct exchange_program p;
    *s = (struct local_schedule_now){0};
    if (zone == 0 ? local_hot_water_get() == NULL : local_zone_get(zone) == NULL) {
        return LOCAL_NO_ZONE;
    }
    if (!exchange_program_get(zone, &p)) {
        return LOCAL_NOT_KNOWN;
    }
    *s = (struct local_schedule_now){
        .on = p.on, .c100_known = p.c100_known, .c100 = p.c100, .manual = p.manual};
    return LOCAL_OK;
}
