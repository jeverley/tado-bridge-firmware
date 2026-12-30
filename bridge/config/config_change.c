#include "config/config_change.h"

#include "bridge.h"
#include "bridge_apps.h"
#include "bridge_listener.h"
#include "config/config_access.h"

#include <string.h>

const char *config_change_word(enum bridge_rc rc) {
    static const char *const WORDS[] = {
        [BRIDGE_OK]                   = "ok",
        [BRIDGE_NOT_HERE]             = "not_here",
        [BRIDGE_NOT_KNOWN]            = "not_known",
        [BRIDGE_BUSY]                 = "busy",
        [BRIDGE_NO_ZONE]              = "no_zone",
        [BRIDGE_NO_SCHEDULE]          = "no_schedule",
        [BRIDGE_NO_DEVICE]            = "no_device",
        [BRIDGE_NO_TIME_ZONE]         = "no_time_zone",
        [BRIDGE_INVALID]              = "invalid",
        [BRIDGE_NOT_KEPT]             = "not_kept",
        [BRIDGE_NOT_IN_ZONE]          = "not_in_zone",
        [BRIDGE_FULL]                 = "full",
        [BRIDGE_HAS_DEVICES]          = "has_devices",
        [BRIDGE_HAS_THERMOSTAT]       = "has_thermostat",
        [BRIDGE_CONTROLLERS_FULL]     = "controllers_full",
        [BRIDGE_NEEDS_ZONE]           = "needs_zone",
        [BRIDGE_UNKNOWN_KIND]         = "unknown_kind",
        [BRIDGE_NO_NETWORK]           = "no_network",
        [BRIDGE_NOT_FOR_ZONE]         = "not_for_zone",
        [BRIDGE_CONTROLLER_NOT_KNOWN] = "controller_not_known",
        [BRIDGE_CONTROLLER_NOT_READY] = "controller_not_ready",
        [BRIDGE_NO_APP]               = "no_app",
    };
    return WORDS[rc];
}

static enum bridge_rc app_window(bool open) {
    const struct bridge_apps *apps = bridge_apps_get();
    if (apps == NULL) {
        return BRIDGE_NOT_HERE;
    }
    if (open) {
        return apps->window_open();
    }
    apps->window_close();
    return BRIDGE_OK;
}

static enum bridge_rc app_remove(uint16_t id) {
    const struct bridge_apps *apps = bridge_apps_get();
    return apps != NULL ? apps->remove(id) : BRIDGE_NOT_HERE;
}

/* What is not saved yet would go with the restart. */
static enum bridge_rc listen(bool on) {
    const struct bridge_listener *l = bridge_listener_get();
    return l == NULL ? BRIDGE_NOT_HERE : on && !bridge_is_saved() ? BRIDGE_BUSY : l->is_on_set(on);
}

bool config_change_is_off(enum change_what what) {
    const struct bridge_listener *l = bridge_listener_get();
    return what != LISTENER_SWITCH && what != LISTENER_FORGET && l != NULL && l->is_on();
}

/* The framework says only that it was not sent. A build that sends none is not worth asking again.
 */
static enum bridge_rc sent(bool is) {
    return is ? BRIDGE_OK : BRIDGE_SEND ? BRIDGE_BUSY : BRIDGE_NOT_HERE;
}

/* With no schedule only a change with a duration can be ended: the zone is then as before it. */
static enum bridge_rc manual_end(uint8_t zone) {
    uint32_t             ends;
    const enum bridge_rc rc = bridge_schedule_ends_get(zone, &ends);
    if (rc == BRIDGE_NO_ZONE || rc == BRIDGE_NO_SCHEDULE) {
        return rc == BRIDGE_NO_SCHEDULE && bridge_manual_end(zone) ? BRIDGE_OK : rc;
    }
    return sent(bridge_command_send(zone, BRIDGE_COMMAND_RESUME, 0));
}

static enum bridge_rc manual_set(uint8_t zone, const struct change_with *w) {
    const struct bridge_hot_water *h = bridge_hot_water_get();
    const int32_t min   = zone != 0 ? BRIDGE_TARGET_C100_MIN : BRIDGE_HOT_WATER_C100_MIN;
    const int32_t max   = zone != 0 ? BRIDGE_TARGET_C100_MAX : h != NULL ? h->max_c100 : 0;
    const bool    takes = w->yes && max != 0; /* a relay's hot water is only on or off */
    struct bridge_schedule_now now;
    uint32_t                   ends;
    if (w->has_target != takes || (takes && (w->target < min || w->target > max))) {
        return BRIDGE_INVALID;
    }
    const enum bridge_rc rc = bridge_schedule_ends_get(zone, &ends);
    if (rc == BRIDGE_NO_ZONE || (rc == BRIDGE_NO_SCHEDULE && w->ends == BRIDGE_ENDS_NEXT)) {
        return rc;
    }
    if (BRIDGE_SEND && bridge_schedule_now_get(zone, &now) != BRIDGE_OK) {
        return BRIDGE_NOT_KNOWN;
    }
    return sent(bridge_command_ends_send(zone,
                                         takes       ? BRIDGE_COMMAND_TARGET
                                         : zone == 0 ? BRIDGE_COMMAND_HOT_WATER
                                                     : BRIDGE_COMMAND_MODE,
                                         takes ? w->target : w->yes,
                                         w->ends));
}

enum bridge_rc config_change_do(enum change_what          what,
                                const struct change_with *w,
                                uint32_t                  now_ms,
                                uint8_t                  *made) {
    const uint8_t zone = (uint8_t)w->v;
    switch (what) {
        case ZONE_NAME: /* zone 0 is the hot water */
            return zone == 0 ? bridge_hot_water_name_set(w->name)
                             : bridge_zone_name_set(zone, w->name);
        case ZONE_MEASURING:
            return bridge_zone_measuring_set(zone, w->dev);
        case ZONE_CONTROLLER:
            return bridge_zone_controller_set(zone, w->dev);
        case ZONE_NEW:
            return bridge_zone_create(w->name, w->dev, made);
        case ZONE_DONE:
            return bridge_zone_new_clear((uint8_t)w->v);
        case CONTROLLER_QUESTION:
            return bridge_controller_question_answer(w->dev, w->yes);
        case DEVICE_ZONE:
            return bridge_device_zone_set(w->dev, zone);
        case DEVICE_OFFSET:
            return bridge_device_offset_set(w->dev, (int16_t)w->v);
        case DEVICE_REMOVE:
            return bridge_device_remove(w->dev);
        case DEVICE_CONTROLS:
            return bridge_device_controls_set(w->dev, w->yes);
        case BOILER_INTERFACE:
            return bridge_controller_interface_set(w->dev, (uint16_t)w->v);
        case BOILER_WATER_MAX:
            return bridge_controller_water_max_set(w->dev, (uint8_t)w->v);
        case HOT_WATER_DEVICE:
            return bridge_hot_water_device_set(w->dev);
        case HOT_WATER_CONTROL:
            return bridge_hot_water_control_set(w->dev);
        case APP_WINDOW:
            return app_window(w->yes);
        case SCHEDULE_SET:
            return bridge_schedule_set(zone, w->week, w->week_n);
        case SCHEDULE_CLEAR:
            return bridge_schedule_clear(zone);
        case SCHEDULE_ENDS:
            return bridge_schedule_ends_set(zone, w->ends);
        case MANUAL_SET:
            return manual_set(zone, w);
        case MANUAL_END:
            return manual_end(zone);
        case LISTENER_SWITCH:
            return listen(w->yes);
        case LISTENER_FORGET:
            return bridge_listener_get() != NULL ? bridge_listener_get()->key_forget()
                                                 : BRIDGE_NOT_HERE;
        case ACCESS_NEW:
            return config_access_make(now_ms) ? BRIDGE_OK : BRIDGE_NOT_KEPT;
        case ACCESS_REMOVE:
            return config_access_remove(now_ms) ? BRIDGE_OK : BRIDGE_NOT_KEPT;
        case TIME_ZONE:
            return bridge_time_zone_set(w->name, now_ms);
        default:
            return app_remove((uint16_t)w->v);
    }
}
