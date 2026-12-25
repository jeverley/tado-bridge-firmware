/* The hot water as an app sees it: a water heater, with a thermostat that has one target, a boost
 * and three modes. How warm the water is nobody measures, so that value stays empty. */
#include "mt_home.h"

/* A boost: the water is on for a time, and then as it was before. The byte is kept in the flash
 * before the water goes on, as a power cut would otherwise leave it on. After a restart nothing
 * is left of its time, which ends it.
 *
 * That the last command was sent does not mean that the device got it. The framework tries for
 * nearly four minutes, and then asks the device. So the boost is watched for a while after its
 * end: water that is on again by hand after that time never heard of it, and is told again. On
 * again before, it is someone at home. */
uint8_t         mt_boost;
static uint32_t boost_left;    /* seconds */
static uint16_t boost_over;    /* seconds since its end was sent, and 1 at once; 0: it goes on */
static uint32_t boost_tick_at; /* the next second */
static bool     seen;          /* the hot water, since the start */
#define LOST_S  200u
#define WATCH_S 600u

static bool is_boosted(void) {
    return mt_boost != 0u && boost_over == 0u;
}

static bool has_schedule(void) {
    bool until_changed;
    return bridge_schedule_until_changed_get(0, &until_changed) != BRIDGE_NO_SCHEDULE;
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

static int16_t target(void) {
    struct bridge_schedule_now s;
    return bridge_schedule_now_get(0, &s) == BRIDGE_OK && s.c100_known ? s.c100 : MT_WATER_C100;
}

/* On by hand, as a boost has it. */
static bool is_held_on(void) {
    bool manual;
    return is_manual(&manual) && manual && bridge_hot_water_get()->on;
}

static void boost_is(uint8_t is) {
    if (mt_boost != is) {
        mt_boost = is;
        mt_keep_table();
    }
    boost_over    = 0;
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

static enum mt_status resume(void) {
    if (!follows() && !bridge_command_send(0, BRIDGE_COMMAND_RESUME, 0)) {
        return MT_S_FAILURE;
    }
    boost_forget();
    return MT_S_OK;
}

static enum mt_status boost_end(void) {
    if (!has_schedule() && (mt_boost & MT_BOOST_WAS_ON) != 0u) {
        boost_forget();
        return MT_S_OK;
    }
    if (!bridge_command_send(
            0, has_schedule() ? BRIDGE_COMMAND_RESUME : BRIDGE_COMMAND_HOT_WATER, 0)) {
        return MT_S_FAILURE;
    }
    boost_over = 1;
    mt_touch(MT_WATER_AT, MT_C_ON);
    return MT_S_OK;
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
    } else if (is_held_on()) {
        if (boost_over < LOST_S) {
            boost_forget();
        } else {
            (void)boost_end();
        }
    } else if (++boost_over > WATCH_S) {
        boost_forget();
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
    uint16_t is = (uint16_t)((uint16_t)target() << 1 | (follows() ? 1u : 0u));
    if (is != was) {
        was = is;
        mt_touch(MT_WATER_AT, MT_C_ON);
    }
}

/* --- Thermostat ------------------------------------------------------------------- */
#define OFF  0u
#define HEAT 4u
static const uint16_t thermostat_a[] = {0,
                                        3 | MT_TELLS(MT_C_ON),
                                        4 | MT_TELLS(MT_C_ON),
                                        0x12 | MT_WRITE(MT_OPERATE) | MT_TELLS(MT_C_ON),
                                        0x1B,
                                        0x1C | MT_WRITE(MT_MANAGE) | MT_TELLS(MT_C_ON)};
static const uint8_t  thermostat_c[] = {0};

static enum mt_status thermostat(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    (void)i;
    switch (id) {
        case 0:
            mt_put_null(a->w, tag);
            break;
        case 0x1B:
            mt_put_uint(a->w, tag, 2); /* it only heats */
            break;
        case 0x1C:
            mt_put_uint(a->w, tag, bridge_hot_water_get()->on ? HEAT : OFF);
            break;
        default: /* the target, and the least and the most that it can be: no app can change it */
            mt_put_int(a->w, tag, target());
            break;
    }
    return MT_S_OK;
}

static enum mt_status
thermostat_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v) {
    (void)a;
    if (id == 0x12u) {
        return v->type != MT_INT               ? MT_S_WRONG_TYPE
               : (int64_t)v->value != target() ? MT_S_CONSTRAINT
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
    (void)command;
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
    boost_tick_at = mt_now + 1000u;
    return s;
}

static enum mt_status boost_do(struct mt_command *c, uint8_t command) {
    struct mt_reader in, f;
    uint32_t         seconds = 0;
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
        } else if (f.tag == 0 || f.tag == 4 || f.tag == 5 || (f.tag < 3 && f.type != MT_BOOL)) {
            return MT_S_INVALID_COMMAND; /* 4 and 5 are of a tank that knows how full it is */
        }
    }
    if (f.bad || seconds == 0u) {
        return MT_S_INVALID_COMMAND;
    }
    if (is_boosted() && is_held_on()) {
        boost_left = seconds; /* from now on */
        return MT_S_OK;
    }
    bool manual;
    if (!is_manual(&manual)) {
        return MT_S_FAILURE;
    }
    if (!mt_keep_boosts_have_turn()) {
        return MT_S_BUSY;
    }
    /* What a schedule has it on for is not what it goes back to if that is deleted meanwhile. */
    bool was_on = bridge_hot_water_get()->on && !has_schedule();
    boost_is(MT_BOOST | (was_on ? MT_BOOST_WAS_ON : 0u));
    boost_left = seconds;
    return MT_S_AGAIN;
}

/* --- Mode ---------------------------------------------------------------------------- */
enum { MODE_OFF, MODE_ON, MODE_SCHEDULE, MODES };
static const uint16_t mode_a[] = {0 | MT_IS_LIST, 1 | MT_TELLS(MT_C_ON)};
static const uint8_t  mode_c[] = {0}, mode_r[] = {1};

static enum mt_status mode(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    static const char *const names[MODES] = {"Off", "On", "Schedule"};
    struct mt_writer        *w            = a->w;
    if (id == 1u) {
        mt_put_uint(w,
                    tag,
                    follows()                    ? MODE_SCHEDULE
                    : bridge_hot_water_get()->on ? MODE_ON
                                                 : MODE_OFF);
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
        how = (r.value == MODE_SCHEDULE ? resume() : turn(r.value == MODE_ON)) == MT_S_OK ? DONE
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
     1,
     7,
     MT_OPERATE,
     thermostat_a,
     thermostat_c,
     NULL,
     MT_N(thermostat_a),
     sizeof thermostat_c,
     0,
     thermostat,
     thermostat_do,
     thermostat_write},
};
const uint8_t mt_water_n = MT_N(mt_water);
