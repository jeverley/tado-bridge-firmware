/* The reads of the interface (framework/include/local.h) that put together more than
 * one part of the local model. The others are the model's own. */
#include "local.h"

#include "model/devices.h"
#include "model/local_keep.h"
#include "model/local_kvs.h"
#include "model/zone_feed.h"

bool local_device_present(uint8_t dev) {
    uint8_t iid[8];
    return device_iid(dev, iid);
}

bool local_saved(void) {
    return local_kvs_saved() && local_keep_saved();
}

enum local_rc local_schedule_now(uint8_t zone, struct local_schedule_now *s) {
    struct zone_feed_program p;
    *s = (struct local_schedule_now){0};
    if (zone == 0 ? zone_model_hot_water() == NULL : zone_model_room(zone) == NULL) {
        return LOCAL_NO_ZONE;
    }
    if (!zone_feed_program_get(zone, &p)) {
        return LOCAL_NOT_KNOWN;
    }
    *s = (struct local_schedule_now){
        .on = p.on, .c100_known = p.c100_known, .c100 = p.c100, .manual = p.manual};
    return LOCAL_OK;
}
