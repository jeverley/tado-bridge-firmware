/* A room as an app sees it: a thermostat with a sensor of humidity. What it can
 * be set to, and whether it can be, is for the framework to say (bridge.h). */
#include "mt_home.h"

#include <string.h>

static enum mt_status sent(bool ok) {
    return ok ? MT_S_OK : MT_S_FAILURE;
}

/* What the schedule sets the room to at this time; MT_NO_PLAN if it has none. Off
 * is shown as the least that can be set. */
int16_t mt_planned(const struct bridge_zone *z) {
    struct bridge_schedule_now s;
    if (!mt_week_is_there(z)) {
        return MT_NO_PLAN;
    }
    if (bridge_schedule_now_get(z->zone, &s) != BRIDGE_OK || (s.on && !s.c100_known)) {
        return z->target_c100;
    }
    return s.on ? s.c100 : BRIDGE_TARGET_C100_MIN;
}

/* --- Thermostat --------------------------------------------------------------- */
#define HAS_HEAT 0x001u
#define HAS_PLAN 0x100u /* "presets": what an app offers next to a target */
#define HAS_WEEK 0x080u
#define OFF      0u
#define HEAT     4u
/* The one preset, which is to follow the schedule. */
#define PRESET      "schedule"
#define PRESET_N    8u
#define PRESET_KIND 254u /* one with a name of its own */

static const uint16_t thermostat_a[] = {0 | MT_TELLS(MT_C_TEMP),
                                        3,
                                        4,
                                        0x12 | MT_WRITE(MT_OPERATE) | MT_TELLS(MT_C_TARGET),
                                        0x1B,
                                        0x1C | MT_WRITE(MT_MANAGE) | MT_TELLS(MT_C_MODE),
                                        0x29 | MT_TELLS(MT_C_HEATING),
                                        0x48 | MT_IS_LIST,
                                        0x49 | MT_IS_LIST,
                                        0x4A,
                                        0x4B,
                                        0x4C,
                                        0x4D,
                                        0x4E | MT_TELLS(MT_C_MODE),
                                        0x4F | MT_TELLS(MT_C_MODE),
                                        0x50 | MT_IS_LIST | MT_TELLS(MT_C_PLAN),
                                        MT_SCHEDULES | MT_IS_WHOLE | MT_WRITE(MT_MANAGE)
                                            | MT_TELLS(MT_C_PLAN)};
static const uint8_t  thermostat_c[] = {0, 5, 6, MT_ATOMIC}, thermostat_r[] = {0xFD};

unsigned mt_thermostat_place(uint16_t attribute) {
    for (unsigned i = 0; i < MT_N(thermostat_a); i++) {
        if (MT_ID(thermostat_a[i]) == attribute) {
            return i;
        }
    }
    return 32u;
}

static int16_t target_of(const struct bridge_zone *z) {
    return z->target_c100 < BRIDGE_TARGET_C100_MIN   ? BRIDGE_TARGET_C100_MIN
           : z->target_c100 > BRIDGE_TARGET_C100_MAX ? BRIDGE_TARGET_C100_MAX
                                                     : z->target_c100;
}

static enum mt_status thermostat(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    const struct bridge_zone *z = mt_room_at(a->spot);
    struct mt_writer         *w = a->w;
    switch (id) {
        case 0:
            if ((z->flags & BRIDGE_ZONE_HAS_TEMP) != 0u) {
                mt_put_int(w, tag, z->temp_c100);
            } else {
                mt_put_null(w, tag);
            }
            break;
        case 3:
            mt_put_int(w, tag, BRIDGE_TARGET_C100_MIN);
            break;
        case 4:
            mt_put_int(w, tag, BRIDGE_TARGET_C100_MAX);
            break;
        case 0x12:
            mt_put_int(w, tag, target_of(z));
            break;
        case 0x1B:
            mt_put_uint(w, tag, 2); /* it only heats */
            break;
        case 0x1C:
            mt_put_uint(w, tag, z->heat ? HEAT : OFF);
            break;
        case 0x29:
            mt_put_uint(w, tag, z->heating ? 1u : 0u);
            break;
        case 0x48:
            if (i != 0u) {
                return MT_S_END;
            }
            mt_put_start(w, tag, MT_STRUCT);
            mt_put_uint(w, 0, PRESET_KIND);
            mt_put_uint(w, 1, 1);
            mt_put_uint(w, 2, 2); /* it can have a name */
            mt_put_end(w);
            break;
        case 0x4A:
            mt_put_uint(w, tag, 1);
            break;
        case 0x4E:
            if (z->follows) {
                mt_put_bytes(w, tag, PRESET, PRESET_N);
            } else {
                mt_put_null(w, tag);
            }
            break;
        default: /* the schedule's */
            return mt_week(a, id, tag, i);
        case 0x50: { /* none in a room that has no schedule */
            int16_t plan = mt_plans[a->spot - MT_ROOMS_AT];
            if (i != 0u || plan == MT_NO_PLAN) {
                return MT_S_END;
            }
            mt_put_start(w, tag, MT_STRUCT);
            mt_put_bytes(w, 0, PRESET, PRESET_N);
            mt_put_uint(w, 1, PRESET_KIND);
            mt_put_string(w, 2, "Schedule");
            mt_put_int(w, 4, plan);
            mt_put_bool(w, 5, true);
            mt_put_end(w);
            break;
        }
    }
    return MT_S_OK;
}

static enum mt_status
thermostat_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v) {
    const struct bridge_zone *z = mt_room_at(a->spot);
    if (id == MT_SCHEDULES) {
        return mt_week_write(a, v);
    }
    if (id == 0x12u) {
        if (v->type != MT_INT) {
            return MT_S_WRONG_TYPE;
        }
        int64_t c100 = (int64_t)v->value;
        if (c100 < BRIDGE_TARGET_C100_MIN || c100 > BRIDGE_TARGET_C100_MAX) {
            return MT_S_CONSTRAINT;
        }
        return sent(bridge_command_send(z->zone, BRIDGE_COMMAND_TARGET, (int32_t)c100));
    }
    if (v->type != MT_UINT) {
        return MT_S_WRONG_TYPE;
    }
    if (v->value != OFF && v->value != HEAT) {
        return MT_S_CONSTRAINT;
    }
    /* What it is already changes nothing: a room that follows its schedule goes
     * on doing so when a scene of the app writes all that it knows. */
    bool heat = v->value == HEAT;
    return heat == z->heat || bridge_command_send(z->zone, BRIDGE_COMMAND_MODE, heat ? 1 : 0)
               ? MT_S_OK
               : MT_S_FAILURE;
}

static enum mt_status thermostat_do(struct mt_command *c, uint8_t command) {
    const struct bridge_zone *z = mt_room_at(c->ask.spot);
    struct mt_reader          r;
    if (command == 5u || command == MT_ATOMIC) {
        return mt_week_do(c, command);
    }
    if (command == 0u) { /* warmer or colder, by tenths */
        if (!mt_field(c, 0, &r) || !mt_is_uint(&r, 2) || r.value == 1u) {
            return MT_S_INVALID_COMMAND; /* 1 is to cool */
        }
        if (!mt_field(c, 1, &r) || r.type != MT_INT || (int64_t)r.value < INT8_MIN
            || (int64_t)r.value > INT8_MAX) {
            return MT_S_INVALID_COMMAND;
        }
        int32_t c100 = target_of(z) + 10 * (int32_t)(int64_t)r.value;
        c100         = c100 < BRIDGE_TARGET_C100_MIN   ? BRIDGE_TARGET_C100_MIN
                       : c100 > BRIDGE_TARGET_C100_MAX ? BRIDGE_TARGET_C100_MAX
                                                       : c100;
        return sent(bridge_command_send(z->zone, BRIDGE_COMMAND_TARGET, c100));
    }
    if (!mt_field(c, 0, &r)) {
        return MT_S_INVALID_COMMAND;
    }
    if (r.type == MT_NULL) {
        /* No longer the schedule: the room stays as it is until it is changed. */
        return !z->follows ? MT_S_OK
               : z->heat   ? sent(bridge_command_send(z->zone, BRIDGE_COMMAND_TARGET, target_of(z)))
                           : sent(bridge_command_send(z->zone, BRIDGE_COMMAND_MODE, 0));
    }
    if (!mt_is_bytes(&r, PRESET_N, PRESET_N) || memcmp(r.data, PRESET, PRESET_N) != 0
        || mt_planned(z) == MT_NO_PLAN) {
        return MT_S_INVALID_COMMAND;
    }
    return z->follows ? MT_S_OK : sent(bridge_command_send(z->zone, BRIDGE_COMMAND_RESUME, 0));
}

static const uint16_t about_a[] = {
    3, 5 | MT_WRITE(MT_MANAGE) | MT_TELLS(MT_C_ABOUT), MT_ABOUT_REST};

const struct mt_cluster mt_room[] = {
    MT_HOME_FIRST,
    MT_IN_GROUPS,
    MT_ABOUT(about_a, mt_about_write),
    {0x0201,
     HAS_HEAT | HAS_PLAN | HAS_WEEK,
     7,
     MT_OPERATE,
     thermostat_a,
     thermostat_c,
     thermostat_r,
     MT_N(thermostat_a),
     sizeof thermostat_c,
     sizeof thermostat_r,
     thermostat,
     thermostat_do,
     thermostat_write},
    MT_HUMIDITY,
};
const uint8_t mt_room_n = MT_N(mt_room);
