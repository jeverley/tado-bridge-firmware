/* The reads of the interface (bridge/include/bridge.h) that put together more than
 * one part. The others are in the model. */
#include "bridge.h"

#include "bridge_apps.h"
#include "bridge_internal.h"
#include "bridge_listener.h"
#include "coordinator/schedule.h"
#include "messaging/exchange.h"
#include "model/device.h"
#include "model/device_slot.h"
#include "storage/kvs.h"
#include "storage/snapshot.h"

static const struct bridge_apps     *protocol;
static const struct bridge_listener *board_listener;

void bridge_apps_set(const struct bridge_apps *apps) {
    protocol = apps;
}

void bridge_listener_set(const struct bridge_listener *listener) {
    board_listener = listener;
}

const struct bridge_listener *bridge_listener_get(void) {
    return board_listener;
}

const struct bridge_apps *bridge_apps_get(void) {
    return protocol;
}

bool bridge_device_is_present(uint8_t dev) {
    uint8_t iid[8];
    return device_slot_iid_get(dev, iid);
}

bool bridge_device_heard_get(uint8_t dev, uint32_t *ago_s) {
    return device_heard_get(dev, bridge_seconds_get(), ago_s);
}

bool bridge_is_saved(void) {
    return kvs_is_saved() && snapshot_is_saved();
}

enum bridge_command_state bridge_command_state_get(uint8_t zone) {
    return exchange_command_state_get(zone);
}

enum bridge_rc bridge_schedule_now_get(uint8_t zone, struct bridge_schedule_now *s) {
    struct exchange_program p;
    *s = (struct bridge_schedule_now){0};
    if (zone == 0 ? bridge_hot_water_get() == NULL : bridge_zone_get(zone) == NULL) {
        return BRIDGE_NO_ZONE;
    }
    if (!exchange_program_get(zone, &p)) {
        return BRIDGE_NOT_KNOWN;
    }
    *s = (struct bridge_schedule_now){
        .on = p.on, .c100_known = p.c100_known, .c100 = p.c100, .manual = p.manual};
#if BRIDGE_CONFIGURABLE
    s->due = schedule_is_due(zone);
#endif
    return BRIDGE_OK;
}
