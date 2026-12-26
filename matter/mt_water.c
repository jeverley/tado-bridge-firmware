/* The hot water as an app sees it: a water heater, with a thermostat that no app can set a
 * target of, its week (mt_week.c), a boost and three modes. How warm the water is nobody measures,
 * so that value stays empty. */
#include "mt_home.h"

/* A boost: the water is on for a time, and then as it was before. The byte is kept in the flash
 * before the water goes on, as a power cut would otherwise leave it on. After a restart nothing
 * is left of its time, which ends it.
 *
 * That its end was sent does not mean that the device got it. If the framework gave it up, it is
 * sent again a few times, with a longer pause each time as nobody knows what the water is on. If
 * the device says that it is still on, the pause stays short. */
uint8_t         mt_boost;
static uint32_t boost_left;    /* seconds */
static uint16_t boost_over;    /* 1 once its end was sent, and seconds since that was given up */
static uint8_t  boost_again;   /* so often its end was sent again */
static uint32_t boost_tick_at; /* the next second */
static bool     seen;          /* the hot water, since the start */
#define AGAIN_S   300u
#define AGAIN_MAX 5u

static bool is_boosted(void) {
    return mt_boost != 0u && boost_over == 0u;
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

/* A relay has the one target. A boiler with OpenTherm takes a temperature, though the framework
 * has only the schedule's for it. */
#define OPENTHERM      71u
#define WATER_C100_MIN 3000 /* bridge.h, "Configure: schedules" */
#define WATER_C100_MAX 6500
static bool has_opentherm(void) {
    uint8_t  dev;
    uint16_t id;
    return bridge_hot_water_device_get(&dev) == BRIDGE_OK && dev != BRIDGE_DEVICE_NONE
           && bridge_controller_interface_get(dev, &id) == BRIDGE_OK && id == OPENTHERM;
}

/* A relay's stays the same, also with a week that was made for OpenTherm. */
static int16_t target(void) {
    struct bridge_schedule_now s;
    return has_opentherm() && bridge_schedule_now_get(0, &s) == BRIDGE_OK && s.c100_known
               ? s.c100
               : MT_WATER_C100;
}

void mt_water_limits(int16_t *least, int16_t *most) {
    bool any = has_opentherm();
    *least   = any ? WATER_C100_MIN : target();
    *most    = any ? WATER_C100_MAX : target();
}

/* A boost is no mode: it goes over the one that there was, which it leaves as it is. */
enum { MODE_OFF, MODE_MANUAL, MODE_SCHEDULE, MODES };
static uint8_t mode_now(void) {
    if (is_boosted()) {
        return (mt_boost & MT_BOOST_ON) != 0u                       ? MODE_MANUAL
               : (mt_boost & MT_BOOST_OFF) != 0u || !has_schedule() ? MODE_OFF
                                                                    : MODE_SCHEDULE;
    }
    return follows() ? MODE_SCHEDULE : bridge_hot_water_get()->on ? MODE_MANUAL : MODE_OFF;
}
bool mt_water_follows(void) {
    return mode_now() == MODE_SCHEDULE;
}

/* On by hand, as a boost has it. */
static bool is_held_on(void) {
    bool manual;
    return is_manual(&manual) && manual && bridge_hot_water_get()->on;
}

/* What the app that has it asked for, and whether it is still being written to the flash. */
static uint8_t boost_flags;
static bool    boost_waits;
static void    boost_begun(void) {
    struct mt_event *e = mt_event_add(MT_E_BOOST, MT_WATER_AT);
    e->value           = boost_left;
    e->more            = (uint32_t)target();
    e->flags           = boost_flags & 31u;
    boost_waits        = false;
}
static void boost_ended(void) {
    if (is_boosted() && !boost_waits) {
        (void)mt_event_add(MT_E_BOOST_ENDED, MT_WATER_AT);
    }
}

static void boost_is(uint8_t is) {
    boost_ended();
    if (mt_boost != is) {
        mt_boost = is;
        mt_keep_table();
    }
    boost_over    = 0;
    boost_again   = 0;
    boost_tick_at = mt_now + 1000u;
    mt_touch(MT_WATER_AT, MT_C_ON);
}
static void boost_forget(void) {
    if (mt_boost != 0u) {
        boost_is(0);
    }
}

/* By hand from now on, whatever the schedule says. That ends a boost. */
static enum mt_status turn(bool on) {
    if (!bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, on ? 1 : 0)) {
        return MT_S_FAILURE;
    }
    boost_forget();
    return MT_S_OK;
}

enum mt_status mt_water_resume(void) {
    if (follows()) {
        if (is_boosted()) {
            boost_forget();
        }
        return MT_S_OK; /* the end of a boost can still turn out to be lost */
    }
    if (!bridge_command_send(0, BRIDGE_COMMAND_RESUME, 0)) {
        return MT_S_FAILURE;
    }
    boost_forget();
    return MT_S_OK;
}

/* A block that has begun meanwhile ends the manual change, once its device can be told. Matter's
 * own end would be a newer change by hand, and the hot water off until the block after it. */
static bool block_is_due(void) {
    struct bridge_schedule_now s;
    return bridge_schedule_now_get(0, &s) == BRIDGE_OK && s.due;
}

/* On by hand before, it goes back to its schedule all the same: Home Assistant turns it on before
 * it asks for a boost. */
static enum mt_status boost_end(void) {
    if (block_is_due()) {
        boost_forget();
        return MT_S_OK;
    }
    bool plan = has_schedule(), off = (mt_boost & MT_BOOST_OFF) != 0u || !plan;
    if (!plan && (mt_boost & MT_BOOST_STAYS) != 0u) {
        boost_forget();
        return MT_S_OK;
    }
    if (!bridge_command_send(0, off ? BRIDGE_COMMAND_HOT_WATER : BRIDGE_COMMAND_RESUME, 0)) {
        return MT_S_FAILURE;
    }
    boost_ended();
    boost_over = 1;
    mt_touch(MT_WATER_AT, MT_C_ON);
    return MT_S_OK;
}

/* Its end was sent: until the device has it, or something newer than that end. Nobody but Matter
 * turns the hot water on through the bridge, which forgets the boost. So "on" by hand that has
 * arrived is a block of the schedule, which goes out with the manual change that the device still
 * has: the end was lost. */
static void boost_end_second(void) {
    enum bridge_command_state s  = bridge_command_state_get(0);
    bool                      on = is_held_on();
    bool     lost  = s == BRIDGE_COMMAND_GIVEN_UP || (s == BRIDGE_COMMAND_ARRIVED && on);
    uint32_t pause = on ? AGAIN_S : AGAIN_S << boost_again;
    if (s == BRIDGE_COMMAND_SENDING) {
        boost_over = 1;
    } else if (!lost || boost_again == AGAIN_MAX
               || ((mt_boost & MT_BOOST_OFF) != 0u && follows())) {
        boost_forget();
    } else if (boost_over <= pause) {
        boost_over++;
    } else if (boost_end() == MT_S_OK) {
        boost_again++;
    }
}

static void boost_second(void) {
    bool manual;
    if (!is_manual(&manual)) {
        return;
    }
    if (boost_over == 0u) {
        if (!is_held_on()) {
            boost_forget(); /* its schedule or someone at home had the last word */
        } else if (boost_left == 0u || --boost_left == 0u) {
            (void)boost_end(); /* if it cannot be sent, again in a second */
        }
    } else {
        boost_end_second();
    }
}

void mt_water_gone(void) {
    if (seen) { /* else it may only not be known yet */
        boost_forget();
    }
}

/* What an app sees is worked out when it asks. Here is whether it changed. */
void mt_water_poll(void) {
    static uint16_t was;
    seen = true;
    /* Not between the steps of the command that begins it. The count of steps stays as it is once
     * a message is done, until the next one comes. */
    bool begins = mt_rx.n != 0u && mt_rx.step != 0u;
    if (mt_boost != 0u && !begins && mt_due(boost_tick_at)) {
        boost_tick_at += 1000u;
        boost_second();
    }
    uint16_t is =
        (uint16_t)((uint16_t)target() << 3 | mode_now() << 1 | (has_opentherm() ? 1u : 0u));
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
static const uint16_t thermostat_a[] = {0,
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
            mt_put_null(a->w, tag);
            break;
        case 3:
        case 4:
            mt_water_limits(&least, &most);
            mt_put_int(a->w, tag, id == 3u ? least : most);
            break;
        case 0x12: /* no app can change it */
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
               : c100 != target()            ? MT_S_FAILURE /* the framework has no call for it */
                                             : MT_S_OK;
    }
    if (v->type != MT_UINT) {
        return MT_S_WRONG_TYPE;
    }
    if (v->value != OFF && v->value != HEAT) {
        return MT_S_CONSTRAINT;
    }
    /* As with a room, what it already is does not end its schedule, nor a boost. After a start
     * it is not known until its device has spoken, though the framework has it as off. */
    bool on = v->value == HEAT, manual;
    return is_manual(&manual) && on == bridge_hot_water_get()->on ? MT_S_OK : turn(on);
}

/* Warmer or colder: it stays at the one target that it has. */
static enum mt_status thermostat_do(struct mt_command *c, uint8_t command) {
    struct mt_reader r;
    if (command != 0u) {
        return mt_week_do(c, command);
    }
    if (!mt_field(c, 0, &r) || !mt_is_uint(&r, 2) || r.value == 1u) {
        return MT_S_INVALID_COMMAND; /* 1 is to cool */
    }
    return mt_field(c, 1, &r) && r.type == MT_INT && (int64_t)r.value >= INT8_MIN
                   && (int64_t)r.value <= INT8_MAX
               ? MT_S_OK
               : MT_S_INVALID_COMMAND;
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

/* The water goes on once the flash has it that there is a boost. */
static enum mt_status boost_kept(void) {
    enum mt_status s = mt_keep_result(MT_APPS); /* of the table */
    if (s == MT_S_OK && !bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1)) {
        s = MT_S_FAILURE;
    }
    if (s == MT_S_FAILURE) {
        boost_forget();
    }
    if (s == MT_S_OK) {
        boost_begun();
    }
    boost_tick_at = mt_now + 1000u;
    return s;
}

static enum mt_status boost_do(struct mt_command *c, uint8_t command) {
    struct mt_reader in, f;
    uint32_t         seconds = 0;
    uint8_t          flags   = 0;
    if (command == 1u) {
        return is_boosted() ? boost_end() : MT_S_OK;
    }
    if (mt_rx.step != 0u) {
        return boost_kept();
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
            if ((int64_t)f.value != target()) {
                return MT_S_CONSTRAINT;
            }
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
    if (is_boosted() && is_held_on()) {
        boost_left  = seconds; /* from now on */
        boost_flags = flags;
        boost_begun();
        return MT_S_OK;
    }
    bool manual;
    if (!is_manual(&manual)) {
        return MT_S_FAILURE;
    }
    if (!mt_keep_boosts_have_turn()) {
        return MT_S_BUSY;
    }
    /* On while there is a schedule, it does not stay on if that is deleted meanwhile. */
    uint8_t before = follows()                     ? 0u
                     : !bridge_hot_water_get()->on ? MT_BOOST_OFF
                     : has_schedule()              ? MT_BOOST_ON
                                                   : MT_BOOST_ON | MT_BOOST_STAYS;
    boost_is(MT_BOOST | before);
    boost_left  = seconds;
    boost_flags = flags;
    boost_waits = true;
    return MT_S_AGAIN;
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
