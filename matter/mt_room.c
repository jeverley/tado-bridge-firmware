/* The home as an app sees it: each room of the framework is a thermostat with a
 * sensor of humidity. What a room can be set to, and whether it can be, is for
 * the framework to say (bridge.h). Devices and hot water come in later steps. */
#include "bridge.h"
#include "mt.h"

#include <string.h>

_Static_assert(MT_ROOMS == BRIDGE_ZONES_MAX && MT_DEVICES == BRIDGE_DEVICES_MAX, "as bridge.h");

struct mt_place mt_places[MT_PLACES];
uint16_t        mt_next_endpoint = 2;

/* What the framework has no change bit for. */
static struct {
    uint16_t name;    /* a sum over it */
    int16_t  planned; /* the schedule's target, 0.01 C, or NO_PLAN */
} seen[MT_ROOMS];
#define NO_PLAN INT16_MIN

/* tado takes 5 to 25 C. An app is told, so that it offers no others. */
#define TARGET_MIN 500
#define TARGET_MAX 2500

/* --- Which rooms there are --------------------------------------------------- */
uint16_t mt_endpoint_at(unsigned spot) {
    if (spot < 2u) {
        return (uint16_t)spot;
    }
    const struct mt_place *p = &mt_places[spot - 2u];
    return p->endpoint != 0u && (p->who & MT_SHOWN) != 0u ? p->endpoint : MT_ANY_EP;
}

uint8_t mt_spot_of(uint16_t endpoint) {
    for (uint8_t i = 0; i < MT_SPOTS && endpoint != MT_ANY_EP; i++) {
        if (mt_endpoint_at(i) == endpoint) {
            return i;
        }
    }
    return MT_NO_SPOT;
}

static uint16_t endpoint_new(void) {
    for (;;) {
        uint16_t e     = mt_next_endpoint;
        bool     taken = false;
        /* It starts again after 65532 of them. */
        mt_next_endpoint = e >= 0xFFFDu ? 2u : (uint16_t)(e + 1u);
        for (unsigned i = 0; i < MT_PLACES; i++) {
            taken |= mt_places[i].endpoint == e;
        }
        if (!taken) {
            return e;
        }
    }
}

static uint16_t sum(const char *s) {
    uint32_t h = 2166136261u;
    while (*s != '\0') {
        h = (h ^ (uint8_t)*s++) * 16777619u;
    }
    return (uint16_t)(h ^ h >> 16);
}

/* What the schedule sets the room to at this time; NO_PLAN if it has none. Off
 * is shown as the least that can be set. */
static int16_t planned(const struct bridge_zone *z) {
    struct bridge_schedule_now s;
    bool                       until_changed;
    if (bridge_schedule_until_changed_get(z->zone, &until_changed) == BRIDGE_NO_SCHEDULE) {
        return NO_PLAN;
    }
    if (bridge_schedule_now_get(z->zone, &s) != BRIDGE_OK || (s.on && !s.c100_known)) {
        return z->target_c100;
    }
    return s.on ? s.c100 : TARGET_MIN;
}

void mt_rooms_poll(void) {
    static const uint8_t bits[][2] = {{BRIDGE_CHANGE_TEMP, MT_C_TEMP},
                                      {BRIDGE_CHANGE_HUMIDITY, MT_C_HUMIDITY},
                                      {BRIDGE_CHANGE_TARGET, MT_C_TARGET},
                                      {BRIDGE_CHANGE_MODE, MT_C_MODE},
                                      {BRIDGE_CHANGE_HEATING, MT_C_HEATING}};
    static uint32_t      plans_at;
    bool                 parts = false, plans = mt_due(plans_at);
    if (plans) {
        plans_at = mt_now + 1000u;
    }
    for (unsigned i = 0; i < MT_ROOMS; i++) {
        const struct bridge_zone *z     = bridge_zone_slot_get(i);
        struct mt_place          *p     = &mt_places[i];
        uint16_t                  who   = (uint16_t)(z->zone | (z->gen & 1u) << 8);
        bool                      shown = z->used && bridge_zone_is_shown(i);
        /* Another room took the slot, or none has it. */
        if (p->endpoint != 0u && (!z->used || (p->who & ~MT_SHOWN) != who)) {
            parts |= (p->who & MT_SHOWN) != 0u;
            *p = (struct mt_place){0, 0};
        }
        uint8_t changed = bridge_zone_changes_take(i);
        if (!shown) {
            /* It keeps its endpoint until it is seen again. */
            parts |= (p->who & MT_SHOWN) != 0u;
            p->who &= (uint16_t)~MT_SHOWN;
            continue;
        }
        if (p->endpoint == 0u) {
            *p = (struct mt_place){endpoint_new(), who};
        }
        if ((p->who & MT_SHOWN) == 0u) {
            p->who |= MT_SHOWN;
            parts           = true;
            seen[i].name    = sum(z->name);
            seen[i].planned = planned(z);
            mt_touch(2u + i, MT_C_NEW);
            continue;
        }
        for (unsigned k = 0; k < sizeof bits / sizeof bits[0]; k++) {
            if ((changed & bits[k][0]) != 0u) {
                mt_touch(2u + i, bits[k][1]);
            }
        }
        uint16_t name = sum(z->name);
        if (name != seen[i].name) {
            seen[i].name = name;
            mt_touch(2u + i, MT_C_NAME);
        }
        int16_t plan = plans ? planned(z) : seen[i].planned;
        if (plan != seen[i].planned) {
            seen[i].planned = plan;
            mt_touch(2u + i, MT_C_PLAN);
        }
    }
    if (parts) {
        mt_touch(0, MT_C_PARTS);
        mt_touch(1, MT_C_PARTS);
    }
}

static const struct bridge_zone *room_of(const struct mt_ask *a) {
    return bridge_zone_slot_get(a->spot - 2u);
}

static enum mt_status sent(bool ok) {
    return ok ? MT_S_OK : MT_S_FAILURE;
}

/* --- Identify: a room has nothing to show itself with ------------------------ */
static const uint16_t identify_a[] = {0 | MT_WRITE(MT_OPERATE), 1};
static const uint8_t  identify_c[] = {0};
static enum mt_status identify(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    (void)id;
    (void)i;
    mt_put_uint(a->w, tag, 0);
    return MT_S_OK;
}
static enum mt_status
identify_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v) {
    (void)a;
    (void)id;
    return mt_is_uint(v, 0xFFFF) ? MT_S_OK : MT_S_WRONG_TYPE;
}
static enum mt_status identify_do(struct mt_command *c, uint8_t command) {
    struct mt_reader r;
    (void)command;
    return mt_field(c, 0, &r) && mt_is_uint(&r, 0xFFFF) ? MT_S_OK : MT_S_INVALID_COMMAND;
}

/* --- Its name ---------------------------------------------------------------- */
#define LABEL_MAX 32u
/* The name has room for 40 bytes, an app for 32: no letter is cut in two. */
static size_t label(const struct bridge_zone *z) {
    size_t n = strlen(z->name);
    if (n > LABEL_MAX) {
        n = LABEL_MAX;
        while (n > 0u && ((uint8_t)z->name[n] & 0xC0u) == 0x80u) {
            n--;
        }
    }
    return n;
}

static const uint16_t about_a[] = {3, 5 | MT_WRITE(MT_MANAGE) | MT_TELLS(MT_C_NAME), 0x11, 0x12};
static enum mt_status about(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    const struct bridge_zone *z = room_of(a);
    char                      text[17];
    (void)i;
    if (id == 3u) {
        mt_put_string(a->w, tag, "Room");
    } else if (id == 5u) {
        mt_put_text(a->w, tag, z->name, label(z));
    } else if (id == 0x11u) {
        /* Whether its devices are heard is still to come (docs/matter.md). */
        mt_put_bool(a->w, tag, true);
    } else {
        mt_unique(text, mt_endpoint_at(a->spot));
        mt_put_string(a->w, tag, text);
    }
    return MT_S_OK;
}

static enum mt_status about_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v) {
    const struct bridge_zone *z = room_of(a);
    char                      name[LABEL_MAX + 1u];
    (void)id;
    if (v->type != MT_STRING) {
        return MT_S_WRONG_TYPE;
    }
    if (v->len > LABEL_MAX || memchr(v->data, 0, v->len) != NULL) {
        return MT_S_CONSTRAINT;
    }
    if (v->len == label(z) && memcmp(v->data, z->name, v->len) == 0) {
        return MT_S_OK; /* the end of a long name is not lost by writing back what was read */
    }
    memcpy(name, v->data, v->len);
    name[v->len] = '\0';
    switch (bridge_zone_name_set(z->zone, name)) {
        case BRIDGE_OK:
            return MT_S_OK;
        case BRIDGE_INVALID:
            return MT_S_CONSTRAINT;
        default:
            return MT_S_FAILURE;
    }
}

/* --- Thermostat --------------------------------------------------------------- */
#define HAS_HEAT 0x001u
#define HAS_PLAN 0x100u /* "presets": what an app offers next to a target */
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
                                        0x4A,
                                        0x4E | MT_TELLS(MT_C_MODE),
                                        0x50 | MT_IS_LIST | MT_TELLS(MT_C_PLAN)};
static const uint8_t  thermostat_c[] = {0, 6};

static int16_t target_of(const struct bridge_zone *z) {
    return z->target_c100 < TARGET_MIN   ? TARGET_MIN
           : z->target_c100 > TARGET_MAX ? TARGET_MAX
                                         : z->target_c100;
}

static enum mt_status thermostat(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    const struct bridge_zone *z = room_of(a);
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
            mt_put_int(w, tag, TARGET_MIN);
            break;
        case 4:
            mt_put_int(w, tag, TARGET_MAX);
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
        default: { /* 0x50; none in a room that has no schedule */
            int16_t plan = seen[a->spot - 2u].planned;
            if (i != 0u || plan == NO_PLAN) {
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
    const struct bridge_zone *z = room_of(a);
    if (id == 0x12u) {
        if (v->type != MT_INT) {
            return MT_S_WRONG_TYPE;
        }
        int64_t c100 = (int64_t)v->value;
        if (c100 < TARGET_MIN || c100 > TARGET_MAX) {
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
    const struct bridge_zone *z = room_of(&c->ask);
    struct mt_reader          r;
    if (command == 0u) { /* warmer or colder, by tenths */
        if (!mt_field(c, 0, &r) || !mt_is_uint(&r, 2) || r.value == 1u) {
            return MT_S_INVALID_COMMAND; /* 1 is to cool */
        }
        if (!mt_field(c, 1, &r) || r.type != MT_INT || (int64_t)r.value < INT8_MIN
            || (int64_t)r.value > INT8_MAX) {
            return MT_S_INVALID_COMMAND;
        }
        int32_t c100 = target_of(z) + 10 * (int32_t)(int64_t)r.value;
        c100         = c100 < TARGET_MIN ? TARGET_MIN : c100 > TARGET_MAX ? TARGET_MAX : c100;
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
        || planned(z) == NO_PLAN) {
        return MT_S_INVALID_COMMAND;
    }
    return z->follows ? MT_S_OK : sent(bridge_command_send(z->zone, BRIDGE_COMMAND_RESUME, 0));
}

/* --- Humidity ------------------------------------------------------------------ */
static const uint16_t humidity_a[] = {0 | MT_TELLS(MT_C_HUMIDITY), 1, 2};
static enum mt_status humidity(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    const struct bridge_zone *z = room_of(a);
    (void)i;
    if (id == 0u && (z->flags & BRIDGE_ZONE_HAS_HUMIDITY) == 0u) {
        mt_put_null(a->w, tag);
    } else {
        mt_put_uint(a->w, tag, id == 0u ? z->humidity_p100 : id == 1u ? 0u : 10000u);
    }
    return MT_S_OK;
}

/* The bridge's own has a list of parts that changes, by a number that means
 * something else here. */
static const uint16_t descriptor_a[] = {
    0 | MT_IS_LIST, 1 | MT_IS_LIST, 2 | MT_IS_LIST, 3 | MT_IS_LIST};

#define WITH(id, rev, feat, who, a, cmd, rd, inv, wr) \
    {id, feat, rev, who, a, cmd, NULL, MT_N(a), sizeof(cmd), 0, rd, inv, wr}
static const struct mt_cluster room[] = {
    MT_ONLY_READ(0x001D, 2, 0, descriptor_a, mt_descriptor),
    WITH(0x0003, 4, 0, MT_MANAGE, identify_a, identify_c, identify, identify_do, identify_write),
    {0x0039, 0, 4, 0, about_a, NULL, NULL, MT_N(about_a), 0, 0, about, NULL, about_write},
    WITH(0x0201,
         7,
         HAS_HEAT | HAS_PLAN,
         MT_OPERATE,
         thermostat_a,
         thermostat_c,
         thermostat,
         thermostat_do,
         thermostat_write),
    MT_ONLY_READ(0x0405, 3, 0, humidity_a, humidity),
};

const struct mt_cluster *mt_clusters_at(unsigned spot, unsigned *n) {
    if (mt_endpoint_at(spot) == MT_ANY_EP) {
        *n = 0;
        return NULL;
    }
    *n = spot == 0u ? mt_root_n : spot == 1u ? mt_aggregator_n : MT_N(room);
    return spot == 0u ? mt_root : spot == 1u ? mt_aggregator : room;
}
