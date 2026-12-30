/* The hot water as an app sees it: a water heater, with a thermostat, its week (mt_week.c), a
 * boost and three modes. Its target can be set only over OpenTherm, and only there can be known
 * how warm the water is. */
#include "mt_home.h"

/* A boost is the water on by hand with a duration of its own, which the framework ends
 * (bridge.h, struct bridge_manual), whoever began it. */
static bool is_a_boost(const struct bridge_manual *m) {
    return m->own && m->ends != BRIDGE_ENDS_NEXT && m->ends != BRIDGE_ENDS_NEVER;
}
static bool boost_get(struct bridge_manual *m) {
    return bridge_manual_get(0, m) && is_a_boost(m);
}
static bool is_boosted(void) {
    struct bridge_manual m;
    return boost_get(&m) && !m.is_over && bridge_hot_water_get()->on;
}

static bool has_schedule(void) {
    return mt_week_is_there(0);
}

/* False until its device has said what it is on. */
static bool is_manual(bool *manual) {
    struct bridge_schedule_now s;
    bool                       known = bridge_schedule_now_get(0, &s) == BRIDGE_OK;
    *manual                          = s.manual;
    return known;
}

static bool follows(void) {
    bool manual;
    return has_schedule() && is_manual(&manual) && !manual;
}

/* The highest target, or 0 if there is the one target of a relay. It can change at any time. */
static int16_t top(void) {
    return bridge_hot_water_get()->max_c100;
}

/* A boost can have a temperature of its own. The target that an app sees stays the one from before
 * it. */
static int16_t target(void) {
    struct bridge_manual m;
    int16_t              most = top();
    int16_t              c100 =
        boost_get(&m) && m.was_c100 != 0 ? m.was_c100 : bridge_hot_water_get()->target_c100;
    return most == 0 ? MT_WATER_C100 : c100 > most ? most : c100;
}

void mt_water_limits(int16_t *least, int16_t *most) {
    bool any = top() != 0;
    *least   = any ? BRIDGE_HOT_WATER_C100_MIN : MT_WATER_C100;
    *most    = any ? top() : MT_WATER_C100;
}

static bool on_at(int16_t c100) {
    return top() != 0 ? bridge_command_send(0, BRIDGE_COMMAND_TARGET, c100)
                      : bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1);
}

/* A boost is no mode: it goes over the one that there was, which it leaves as it is. */
enum { MODE_OFF, MODE_MANUAL, MODE_SCHEDULE, MODES };
static uint8_t mode_now(void) {
    struct bridge_manual m;
    if (bridge_hot_water_get()->on && boost_get(&m)) { /* also until its end has arrived */
        return m.then == BRIDGE_THEN_OFF                                  ? MODE_OFF
               : m.then == BRIDGE_THEN_ON || (m.was_manual && !m.is_over) ? MODE_MANUAL
                                                                          : MODE_SCHEDULE;
    }
    return follows() ? MODE_SCHEDULE : bridge_hot_water_get()->on ? MODE_MANUAL : MODE_OFF;
}
bool mt_water_follows(void) {
    return mode_now() == MODE_SCHEDULE;
}

/* --- Its events ------------------------------------------------------------------- */
static bool known; /* what it is on, since the start */
static bool told;  /* that there is a boost */
static void boost_begun(uint32_t seconds, int16_t c100, uint8_t flags) {
    struct mt_event *e = mt_event_add(MT_E_BOOST, MT_WATER_AT);
    e->value           = seconds;
    e->more            = (uint32_t)c100;
    e->flags           = flags & 31u;
    told               = true;
}
static void boost_ended(void) {
    if (told) {
        (void)mt_event_add(MT_E_BOOST_ENDED, MT_WATER_AT);
    }
    told = false;
}

/* By hand from now on, whatever the schedule says. That ends a boost. */
static enum mt_status turn(bool on) {
    return (on ? on_at(target()) : bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0))
               ? MT_S_OK
               : MT_S_FAILURE;
}

/* The tado app has whole degrees only, so that is what a device is known to take. The present
 * target and the boiler's limit are what they are. */
static int16_t whole(int32_t c100) {
    int32_t near = (c100 + 50) / 100 * 100;
    return (int16_t)(c100 == target() ? c100 : near > top() ? top() : near);
}
/* A new target turns it on, as in a zone. The present one changes nothing. */
static enum mt_status target_set(int32_t c100) {
    c100 = whole(c100);
    if (c100 == target()) {
        return MT_S_OK;
    }
    return on_at((int16_t)c100) ? MT_S_OK : MT_S_FAILURE;
}

enum mt_status mt_water_resume(void) {
    return follows() || bridge_command_send(0, BRIDGE_COMMAND_RESUME, 0) ? MT_S_OK : MT_S_FAILURE;
}

void mt_water_gone(void) {
    if (known) { /* else it may only not be known yet */
        boost_ended();
    }
}

/* What an app sees is worked out when it asks. Here is whether it changed. A boost from before a
 * restart was told of then, and its end is still to be told. */
void mt_water_poll(void) {
    static uint32_t      was;
    struct bridge_manual m;
    bool                 manual, boosted = is_boosted();
    (void)bridge_manual_get(0, &m);
    if (!known && is_a_boost(&m) && !m.is_over) {
        told = true;
    }
    if (m.is_open && m.is_over) {
        boost_ended(); /* stopped before its device has spoken: another restart may come first */
    }
    if (is_manual(&manual) && !m.is_open) {
        if (boosted && !told) {
            boost_begun(m.left_s, bridge_hot_water_get()->target_c100, MT_E_HAS_TARGET);
        } else if (!boosted) {
            boost_ended();
        }
        known = true;
    }
    uint32_t is =
        (uint32_t)top() << 16 | (uint32_t)target() << 3 | (boosted ? 4u : 0u) | mode_now();
    if (is != was) {
        was = is;
        mt_touch(MT_WATER_AT, MT_C_ON);
    }
}

/* --- Thermostat ------------------------------------------------------------------- */
#define OFF      0u
#define HEAT     4u
#define HAS_HEAT 0x001u
#define HAS_WEEK 0x080u
static const uint16_t thermostat_a[] = {0 | MT_TELLS(MT_C_TEMP),
                                        3 | MT_TELLS(MT_C_ON),
                                        4 | MT_TELLS(MT_C_ON),
                                        0x12 | MT_WRITE(MT_OPERATE) | MT_TELLS(MT_C_ON),
                                        0x1B,
                                        0x1C | MT_WRITE(MT_MANAGE) | MT_TELLS(MT_C_ON),
                                        0x49 | MT_IS_LIST,
                                        0x4B,
                                        0x4C,
                                        0x4D,
                                        0x4F | MT_TELLS(MT_C_ON),
                                        MT_SCHEDULES | MT_IS_WHOLE | MT_WRITE(MT_MANAGE)
                                            | MT_TELLS(MT_C_PLAN)};
static const uint8_t  thermostat_c[] = {0, 5, MT_ATOMIC}, thermostat_r[] = {0xFD};

static enum mt_status thermostat(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    int16_t least, most;
    switch (id) {
        case 0:
            if (bridge_hot_water_get()->has_temp) {
                mt_put_int(a->w, tag, bridge_hot_water_get()->temp_c100);
            } else {
                mt_put_null(a->w, tag);
            }
            break;
        case 3:
        case 4:
            mt_water_limits(&least, &most);
            mt_put_int(a->w, tag, id == 3u ? least : most);
            break;
        case 0x12:
            mt_put_int(a->w, tag, target());
            break;
        case 0x1B:
            mt_put_uint(a->w, tag, 2); /* it only heats */
            break;
        case 0x1C:
            mt_put_uint(a->w, tag, bridge_hot_water_get()->on ? HEAT : OFF);
            break;
        default: /* the schedule's */
            return mt_week(a, id, tag, i);
    }
    return MT_S_OK;
}

static enum mt_status
thermostat_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v) {
    if (id == MT_SCHEDULES) {
        return mt_week_write(a, v);
    }
    if (id == 0x12u) {
        int64_t c100 = (int64_t)v->value;
        int16_t least, most;
        mt_water_limits(&least, &most);
        return v->type != MT_INT             ? MT_S_WRONG_TYPE
               : c100 < least || c100 > most ? MT_S_CONSTRAINT
                                             : target_set((int32_t)c100);
    }
    if (v->type != MT_UINT) {
        return MT_S_WRONG_TYPE;
    }
    if (v->value != OFF && v->value != HEAT) {
        return MT_S_CONSTRAINT;
    }
    /* As with a zone, what it already is does not end its schedule, nor a boost. After a start
     * it is not known until its device has spoken, though the framework has it as off. */
    bool on = v->value == HEAT, manual;
    return is_manual(&manual) && on == bridge_hot_water_get()->on ? MT_S_OK : turn(on);
}

/* Warmer or colder, by tenths, and by one degree at least. A relay's stays at its one target, and
 * water that is off stays off: this can be a message to all zones of a group. */
static enum mt_status thermostat_do(struct mt_command *c, uint8_t command) {
    struct mt_reader r;
    if (command != 0u) {
        return mt_week_do(c, command);
    }
    if (!mt_field(c, 0, &r) || !mt_is_uint(&r, 2) || r.value == 1u) {
        return MT_S_INVALID_COMMAND; /* 1 is to cool */
    }
    if (!mt_field(c, 1, &r) || r.type != MT_INT || (int64_t)r.value < INT8_MIN
        || (int64_t)r.value > INT8_MAX) {
        return MT_S_INVALID_COMMAND;
    }
    int32_t by = (int32_t)(int64_t)r.value, c100 = whole(target() + 10 * by);
    int16_t least, most;
    if (by == 0 || !bridge_hot_water_get()->on) {
        return MT_S_OK;
    }
    if (c100 == target()) {
        c100 += by > 0 ? 100 : -100;
    }
    mt_water_limits(&least, &most);
    return target_set(c100 < least ? least : c100 > most ? most : c100);
}

/* --- Boost ------------------------------------------------------------------------- */
#define BOILER 0x08u
static const uint16_t boost_a[] = {0, 1 | MT_TELLS(MT_C_ON), 5 | MT_TELLS(MT_C_ON)};
static const uint8_t  boost_c[] = {0, 1};

static enum mt_status boost(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    (void)i;
    mt_put_uint(a->w,
                tag,
                id == 0u   ? BOILER
                : id == 1u ? (bridge_hot_water_get()->on ? BOILER : 0u)
                           : (is_boosted() ? 1u : 0u));
    return MT_S_OK;
}

static enum mt_status boost_do(struct mt_command *c, uint8_t command) {
    struct mt_reader in, f;
    uint32_t         seconds = 0;
    bool             manual;
    uint8_t          flags = 0;
    int16_t          c100  = target(), least, most;
    if (command == 1u) {
        struct bridge_manual m; /* one from before a restart may still stand */
        (void)bridge_manual_get(0, &m);
        return !(is_boosted() || (m.is_open && is_a_boost(&m))) || bridge_manual_end(0)
                   ? MT_S_OK
                   : MT_S_FAILURE;
    }
    if (!mt_field(c, 0, &in) || in.type != MT_STRUCT || !mt_enter(&in, &f)) {
        return MT_S_INVALID_COMMAND;
    }
    while (mt_next(&f)) {
        if (f.tag == 0 && mt_is_uint(&f, UINT32_MAX)) {
            if (f.value == 0u) {
                return MT_S_CONSTRAINT;
            }
            seconds = (uint32_t)f.value;
        } else if (f.tag == 3 && f.type != MT_NULL) {
            if (f.type != MT_INT) {
                return MT_S_INVALID_COMMAND;
            }
            mt_water_limits(&least, &most);
            if ((int64_t)f.value < least || (int64_t)f.value > most) {
                return MT_S_CONSTRAINT;
            }
            c100 = whole((int32_t)f.value);
            flags |= MT_E_HAS_TARGET;
        } else if (f.tag == 0 || f.tag == 4 || f.tag == 5 || (f.tag < 3 && f.type != MT_BOOL)) {
            return MT_S_INVALID_COMMAND; /* 4 and 5 are of a tank that knows how full it is */
        } else if (f.tag == 1) {
            flags |= MT_E_HAS_ONE_SHOT | (f.value != 0u ? MT_E_ONE_SHOT : 0u);
        } else if (f.tag == 2) {
            flags |= MT_E_HAS_EMERGENCY | (f.value != 0u ? MT_E_EMERGENCY : 0u);
        }
    }
    if (f.bad || seconds == 0u) {
        return MT_S_INVALID_COMMAND;
    }
    /* Longer than this no clock here can count, and it is 68 years. */
    uint32_t most_s = INT32_MAX, ends = seconds < most_s ? seconds : most_s;
    if (!is_manual(&manual)
        || !bridge_command_ends_send(0,
                                     top() != 0 ? BRIDGE_COMMAND_TARGET : BRIDGE_COMMAND_HOT_WATER,
                                     top() != 0 ? c100 : 1,
                                     ends)) {
        return MT_S_FAILURE;
    }
    boost_begun(seconds, c100, flags);
    return MT_S_OK;
}

/* --- Mode ---------------------------------------------------------------------------- */
static const uint16_t mode_a[] = {0 | MT_IS_LIST, 1 | MT_TELLS(MT_C_ON)};
static const uint8_t  mode_c[] = {0}, mode_r[] = {1};

static enum mt_status mode(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    static const char *const names[MODES] = {"Off", "Manual", "Schedule"};
    struct mt_writer        *w            = a->w;
    if (id == 1u) {
        mt_put_uint(w, tag, mode_now());
        return MT_S_OK;
    }
    if (i >= MODES) {
        return MT_S_END;
    }
    mt_put_start(w, tag, MT_STRUCT);
    mt_put_string(w, 0, names[i]);
    mt_put_uint(w, 1, i);
    mt_put_start(w, 2, MT_ARRAY);
    mt_put_start(w, MT_ANON, MT_STRUCT);
    mt_put_uint(w, 1, 0x4000u + i); /* the standard's own: off, by hand, by time */
    mt_put_end(w);
    mt_put_end(w);
    mt_put_end(w);
    return MT_S_OK;
}

static enum mt_status mode_do(struct mt_command *c, uint8_t command) {
    enum { DONE, NO_SUCH_MODE, FAILED, NOT_NOW };
    static const char *const why[] = {NULL, "No such mode", "Not sent", "No schedule is set"};
    struct mt_reader         r;
    unsigned                 how;
    (void)command;
    if (!mt_field(c, 0, &r) || !mt_is_uint(&r, 0xFF)) {
        return MT_S_INVALID_COMMAND;
    }
    if (r.value >= MODES) {
        how = NO_SUCH_MODE;
    } else if (r.value == MODE_SCHEDULE && !has_schedule()) {
        how = NOT_NOW;
    } else {
        how =
            (r.value == MODE_SCHEDULE ? mt_water_resume() : turn(r.value == MODE_MANUAL)) == MT_S_OK
                ? DONE
                : FAILED;
    }
    mt_put_uint(c->ask.w, 0, how);
    if (how != DONE) {
        mt_put_string(c->ask.w, 1, why[how]);
    }
    c->answer = 1;
    return MT_S_OK;
}

static const uint16_t about_a[] = {
    3, 5 | MT_WRITE(MT_MANAGE) | MT_TELLS(MT_C_ABOUT), MT_ABOUT_REST};

const struct mt_cluster mt_water[] = {
    MT_HOME_FIRST,
    MT_IN_GROUPS,
    MT_ABOUT(about_a, mt_about_write),
    {0x0094,
     0,
     2,
     MT_MANAGE,
     boost_a,
     boost_c,
     NULL,
     MT_N(boost_a),
     sizeof boost_c,
     0,
     boost,
     boost_do,
     NULL},
    {0x009E,
     0,
     1,
     MT_OPERATE,
     mode_a,
     mode_c,
     mode_r,
     MT_N(mode_a),
     sizeof mode_c,
     sizeof mode_r,
     mode,
     mode_do,
     NULL},
    {0x0201,
     HAS_HEAT | HAS_WEEK,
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
};
const uint8_t mt_water_n = MT_N(mt_water);
