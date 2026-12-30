#include "config/config_edit.h"

#include "bridge.h"
#include "config/config_change.h"
#include "config/config_json.h"

#include <string.h>

_Static_assert(EDIT_WEEK_MAX == BRIDGE_SCHEDULE_MAX, "config_page.h");
_Static_assert(EDIT_NAME_MAX >= BRIDGE_TIME_ZONE_MAX && EDIT_NAME_MAX >= BRIDGE_ZONE_NAME_MAX,
               "a name and a time zone's rule fit");
_Static_assert(sizeof((struct config_json *)0)->text >= EDIT_NAME_MAX, "as they come in");

/* --- What each path takes ------------------------------------------------------------ */
enum method { PATCH, PUT, POST, DELETE };
static const char *const METHODS[] = {"PATCH", "PUT", "POST", "DELETE"};

enum with_what {
    WITH_NOTHING,
    WITH_NAME,
    WITH_DEVICE,
    WITH_DEVICE_OR_NULL,
    WITH_YES_OR_NO,
    WITH_NO, /* false alone */
    WITH_ZONE,
    WITH_OFFSET,
    WITH_NUMBER, /* of 16 bits */
    WITH_DEGREES,
    WITH_TARGET, /* 0.01 C */
    WITH_ENDS,
    WITH_WEEK,
};
/* Of the fields of a request there is one, but for the two of a new zone, "ends" beside a week, and
 * "target" and "ends" beside "on". */
static const struct {
    uint8_t     kind, method, with, what;
    const char *name;
} FIELDS[] = {
    {STATE_BRIDGE, PATCH, WITH_NAME, TIME_ZONE, "time_zone"},
    {STATE_BRIDGE, PATCH, WITH_YES_OR_NO, LISTENER_SWITCH, "listening"},
    {STATE_ZONES, POST, WITH_NAME, ZONE_NEW, "name"},
    {STATE_ZONES, POST, WITH_DEVICE, ZONE_NEW, "device"},
    {STATE_ZONE, PATCH, WITH_NAME, ZONE_NAME, "name"},
    {STATE_ZONE, PATCH, WITH_DEVICE, ZONE_MEASURING, "measuring"},
    {STATE_ZONE, PATCH, WITH_DEVICE_OR_NULL, ZONE_CONTROLLER, "controller"},
    {STATE_ZONE, PATCH, WITH_NO, ZONE_DONE, "new"},
    {STATE_DEVICE, PATCH, WITH_ZONE, DEVICE_ZONE, "zone"},
    {STATE_DEVICE, PATCH, WITH_OFFSET, DEVICE_OFFSET, "offset"},
    {STATE_DEVICE, PATCH, WITH_YES_OR_NO, DEVICE_CONTROLS, "controls"},
    {STATE_DEVICE, PATCH, WITH_NUMBER, BOILER_INTERFACE, "interface"},
    {STATE_DEVICE, PATCH, WITH_DEGREES, BOILER_WATER_MAX, "water_max"},
    {STATE_DEVICE, PATCH, WITH_YES_OR_NO, CONTROLLER_QUESTION, "take_zones"},
    {STATE_DEVICE, DELETE, WITH_NOTHING, DEVICE_REMOVE, NULL},
    {STATE_HOT_WATER, PATCH, WITH_NAME, ZONE_NAME, "name"},
    {STATE_HOT_WATER, PATCH, WITH_DEVICE_OR_NULL, HOT_WATER_DEVICE, "device"},
    {STATE_HOT_WATER, PATCH, WITH_DEVICE_OR_NULL, HOT_WATER_CONTROL, "control"},
    {STATE_SCHEDULE, PUT, WITH_WEEK, SCHEDULE_SET, "week"},
    {STATE_SCHEDULE, PUT, WITH_ENDS, SCHEDULE_SET, "ends"},
    {STATE_SCHEDULE, PATCH, WITH_ENDS, SCHEDULE_ENDS, "ends"},
    {STATE_SCHEDULE, DELETE, WITH_NOTHING, SCHEDULE_CLEAR, NULL},
    {STATE_MANUAL, PUT, WITH_YES_OR_NO, MANUAL_SET, "on"},
    {STATE_MANUAL, PUT, WITH_TARGET, MANUAL_SET, "target"},
    {STATE_MANUAL, PUT, WITH_ENDS, MANUAL_SET, "ends"},
    {STATE_MANUAL, DELETE, WITH_NOTHING, MANUAL_END, NULL},
    {STATE_APP, DELETE, WITH_NOTHING, APP_REMOVE, NULL},
    {STATE_APP_WINDOW, POST, WITH_NOTHING, APP_WINDOW, NULL},
    {STATE_APP_WINDOW, DELETE, WITH_NOTHING, APP_WINDOW, NULL},
    {STATE_LISTENER_KEY, DELETE, WITH_NOTHING, LISTENER_FORGET, NULL},
    {STATE_KEY, POST, WITH_NOTHING, ACCESS_NEW, NULL},
    {STATE_KEY, DELETE, WITH_NOTHING, ACCESS_REMOVE, NULL},
};
#define FIELDS_N (sizeof FIELDS / sizeof FIELDS[0])
_Static_assert(FIELDS_N <= 32u, "a bit for each in seen");

static bool takes(uint8_t kind, uint8_t method) {
    for (unsigned i = 0; i < FIELDS_N; i++) {
        if (FIELDS[i].kind == kind && FIELDS[i].method == method) {
            return true;
        }
    }
    return false;
}

void config_edit_methods_get(uint8_t kind, char out[EDIT_METHODS_MAX]) {
    out[0] = '\0';
    if (kind < STATE_READABLE) {
        strcpy(out, "GET");
    }
    for (uint8_t m = 0; m < sizeof METHODS / sizeof METHODS[0]; m++) {
        if (takes(kind, m)) {
            strcat(out, out[0] != '\0' ? ", " : "");
            strcat(out, METHODS[m]);
        }
    }
}

bool config_edit_start(struct config_edit *e, const struct state_of *of, const char *method) {
    memset(e, 0, sizeof *e);
    e->kind = of->kind;
    e->one  = of->one;
    for (uint8_t m = 0; m < sizeof METHODS / sizeof METHODS[0]; m++) {
        if (strcmp(method, METHODS[m]) == 0) {
            e->method = m;
            return takes(of->kind, m);
        }
    }
    return false;
}

/* --- The body --------------------------------------------------------------------------- */
enum in {
    IN_START,
    IN_BODY, /* the object that all is in */
    IN_WEEK,
    IN_PROGRAM, /* one of its objects */
    IN_DAYS,
    IN_BLOCKS,
    IN_BLOCK,
};

/* The field of this name. Each comes once: false for another one. */
static bool field_start(struct config_edit *e, const char *name) {
    for (uint8_t i = 0; i < FIELDS_N; i++) {
        if (FIELDS[i].kind == e->kind && FIELDS[i].method == e->method && FIELDS[i].name != NULL
            && strcmp(FIELDS[i].name, name) == 0) {
            const bool again = e->seen >> i & 1u;
            e->seen |= (uint32_t)1 << i;
            e->field = i;
            return !again;
        }
    }
    return false;
}

static bool field_device(struct config_edit *e, enum json_is is, const char *text, bool or_null) {
    uint8_t dev = BRIDGE_DEVICE_NONE;
    if (is == JSON_STRING) {
        e->is_gone = !config_state_device_find(text, &dev);
    } else if (is != JSON_NULL || !or_null) {
        return false;
    }
    e->dev = dev;
    return true;
}

static bool
field_number(struct config_edit *e, enum json_is is, int32_t v, int32_t min, int32_t max) {
    e->v = v;
    return is == JSON_NUMBER && v >= min && v <= max;
}

/* A word, or a duration in seconds. */
static bool field_ends(struct config_edit *e, enum json_is is, const char *text, int32_t v) {
    if (is == JSON_STRING) {
        e->ends = strcmp(text, "next") == 0 ? BRIDGE_ENDS_NEXT : BRIDGE_ENDS_NEVER;
        return e->ends == BRIDGE_ENDS_NEXT || strcmp(text, "indefinite") == 0;
    }
    e->ends = (uint32_t)v;
    return is == JSON_NUMBER && v >= 60 && v <= (int32_t)BRIDGE_ENDS_MAX_S && v % 60 == 0;
}

static bool field_value(struct config_edit *e, enum json_is is, const char *text, int32_t v) {
    switch (FIELDS[e->field].with) {
        case WITH_NAME:
            if (is != JSON_STRING || strlen(text) >= sizeof e->name) {
                return false;
            }
            strcpy(e->name, text);
            return true;
        case WITH_DEVICE:
            return field_device(e, is, text, false);
        case WITH_DEVICE_OR_NULL:
            return field_device(e, is, text, true);
        case WITH_YES_OR_NO:
            e->yes = is == JSON_TRUE;
            return is == JSON_TRUE || is == JSON_FALSE;
        case WITH_NO:
            return is == JSON_FALSE;
        case WITH_ZONE:
            return field_number(e, is, v, 1, (int32_t)BRIDGE_ZONE_NUMBER_MAX);
        case WITH_OFFSET:
            return field_number(e, is, v, INT16_MIN, INT16_MAX);
        case WITH_NUMBER:
            return field_number(e, is, v, 0, UINT16_MAX);
        case WITH_TARGET:
            return field_number(e, is, v, INT16_MIN, INT16_MAX);
        case WITH_DEGREES:
            return field_number(e, is, v, 0, UINT8_MAX);
        case WITH_ENDS:
            return field_ends(e, is, text, v);
        default:
            e->in = IN_WEEK;
            return is == JSON_ARRAY;
    }
}

/* --- A week ------------------------------------------------------------------------------- */
/* Which names a program or a block had. */
#define HAS_DAYS   1u
#define HAS_BLOCKS 2u
#define HAS_FROM   1u
#define HAS_ON     2u
#define HAS_TARGET 4u

static bool name_of(uint8_t *has, uint8_t *last, uint8_t bit) {
    const bool again = *has & bit;
    *has |= bit;
    *last = bit;
    return !again;
}

static bool program_take(struct config_edit *e, enum json_is is, const char *text) {
    if (is == JSON_NAME) {
        const uint8_t bit = strcmp(text, "days") == 0     ? HAS_DAYS
                            : strcmp(text, "blocks") == 0 ? HAS_BLOCKS
                                                          : 0u;
        return bit != 0 && name_of(&e->has, &e->last, bit);
    }
    if (is == JSON_OBJECT_END) {
        e->in = IN_WEEK;
        return e->has == (HAS_DAYS | HAS_BLOCKS);
    }
    e->in = e->last == HAS_DAYS ? IN_DAYS : IN_BLOCKS;
    return is == JSON_ARRAY;
}

static bool day_take(struct config_edit *e, enum json_is is, const char *text) {
    static const char DAYS[] = "mon tue wed thu fri sat sun";
    if (is == JSON_ARRAY_END) {
        e->in = IN_PROGRAM;
        return true;
    }
    if (is != JSON_STRING || strlen(text) != 3u || strchr(text, ' ') != NULL) {
        return false;
    }
    const char *at = strstr(DAYS, text);
    if (at == NULL || (at - DAYS) % 4 != 0) {
        return false;
    }
    const uint8_t bit = (uint8_t)(1u << (at - DAYS) / 4);
    if (e->week[e->program] & bit) {
        return false;
    }
    e->week[e->program] |= bit;
    return true;
}

/* "06:30" */
static bool time_read(const char *s, uint16_t *minute) {
    static const char MOST[] = "29:59";
    for (unsigned i = 0; i < 5u; i++) {
        if (i == 2u ? s[i] != ':' : s[i] < '0' || s[i] > MOST[i]) {
            return false;
        }
    }
    *minute = (uint16_t)(((s[0] - '0') * 10 + s[1] - '0') * 60 + (s[3] - '0') * 10 + s[4] - '0');
    return s[5] == '\0' && *minute < 24u * 60u;
}

/* What a block that is off has as target is not looked at. Hot water that is only on or off has
 * none: it then gets the 55 C that a tank should have. */
static bool block_end(struct config_edit *e) {
    const struct bridge_hot_water *h   = bridge_hot_water_get();
    uint16_t                       c10 = 0;
    e->in                              = IN_BLOCKS;
    if ((e->block_has & (HAS_FROM | HAS_ON)) != (HAS_FROM | HAS_ON)) {
        return false;
    }
    if (e->block_on && (e->block_has & HAS_TARGET)) {
        if (e->v <= 0 || e->v % 10 != 0 || e->v / 10 > 0x3FF) {
            return false;
        }
        c10 = (uint16_t)(e->v / 10);
    } else if (e->block_on) {
        if (e->one != 0 || (h != NULL && h->max_c100 != 0)) {
            return false;
        }
        c10 = 550;
    }
    bridge_schedule_block_put(e->week + e->n, e->minute, c10);
    e->n = (uint16_t)(e->n + 3u);
    e->week[e->program + 1u]++;
    return true;
}

static bool block_take(struct config_edit *e, enum json_is is, const char *text, int32_t v) {
    if (is == JSON_NAME) {
        const uint8_t bit = strcmp(text, "from") == 0     ? HAS_FROM
                            : strcmp(text, "on") == 0     ? HAS_ON
                            : strcmp(text, "target") == 0 ? HAS_TARGET
                                                          : 0u;
        return bit != 0 && name_of(&e->block_has, &e->block_last, bit);
    }
    if (is == JSON_OBJECT_END) {
        return block_end(e);
    }
    if (e->block_last == HAS_FROM) {
        return is == JSON_STRING && time_read(text, &e->minute);
    }
    if (e->block_last == HAS_TARGET) {
        e->v = v;
        return is == JSON_NUMBER;
    }
    e->block_on = is == JSON_TRUE;
    return is == JSON_TRUE || is == JSON_FALSE;
}

static bool week_take(struct config_edit *e, enum json_is is, const char *text, int32_t v) {
    switch (e->in) {
        case IN_WEEK:
            if (is == JSON_ARRAY_END) {
                e->in = IN_BODY;
                return e->n != 0;
            }
            if (is != JSON_OBJECT || e->n + 2u > sizeof e->week) {
                return false;
            }
            e->program = e->n;
            e->n       = (uint16_t)(e->n + 2u);
            e->has     = 0;
            e->in      = IN_PROGRAM;
            return true;
        case IN_PROGRAM:
            return program_take(e, is, text);
        case IN_DAYS:
            return day_take(e, is, text);
        case IN_BLOCKS:
            if (is == JSON_ARRAY_END) {
                e->in = IN_PROGRAM;
                return true;
            }
            if (is != JSON_OBJECT || e->n + 3u > sizeof e->week) {
                return false;
            }
            e->block_has = 0;
            e->in        = IN_BLOCK;
            return true;
        default:
            return block_take(e, is, text, v);
    }
}

static bool take(void *to, enum json_is is, const char *text, int32_t v) {
    struct config_edit *e = to;
    if (text == NULL) {
        return false;
    }
    if (e->in == IN_START) {
        e->in = IN_BODY;
        return is == JSON_OBJECT;
    }
    if (e->in != IN_BODY) {
        return week_take(e, is, text, v);
    }
    return is == JSON_OBJECT_END
           || (is == JSON_NAME ? field_start(e, text) : field_value(e, is, text, v));
}

void config_edit_put(struct config_edit *e, char c) {
    if (e->wrong == JSON_GOES_ON) {
        e->wrong = (uint8_t)config_json_put(&e->json, c, take, e);
    }
    e->has_body = true;
}

static bool says(const struct config_edit *e, enum with_what with) {
    for (unsigned i = 0; i < FIELDS_N; i++) {
        if (FIELDS[i].with == with && (e->seen >> i & 1u)) {
            return true;
        }
    }
    return false;
}

/* All that has to be there is, and nothing that is one too many. */
static bool is_all_there(const struct config_edit *e) {
    unsigned n = 0, of = 0;
    for (unsigned i = 0; i < FIELDS_N; i++) {
        if (FIELDS[i].kind == e->kind && FIELDS[i].method == e->method && FIELDS[i].name != NULL) {
            of++;
            n += e->seen >> i & 1u;
        }
    }
    return e->method == POST  ? n == of
           : e->method == PUT ? says(e, e->kind == STATE_MANUAL ? WITH_YES_OR_NO : WITH_WEEK)
                              : of == 0 || n == 1u;
}

/* --- The change ------------------------------------------------------------------------------ */
/* Setting it writes the flash, so one that is there already is left alone. */
static enum bridge_rc schedule_put(const struct config_edit *e, uint8_t *was) {
    const uint8_t  zone = (uint8_t)e->one;
    size_t         n;
    enum bridge_rc rc = bridge_schedule_get(zone, was, &n);
    if (rc == BRIDGE_BUSY) {
        return rc;
    }
    if (rc != BRIDGE_OK || n != e->n || memcmp(was, e->week, n) != 0) {
        rc = bridge_schedule_set(zone, e->week, e->n);
    }
    return rc == BRIDGE_OK && says(e, WITH_ENDS) ? bridge_schedule_ends_set(zone, e->ends) : rc;
}

uint16_t config_edit_code(enum bridge_rc rc) {
    return rc == BRIDGE_OK                                   ? 204u
           : rc == BRIDGE_BUSY                               ? 503u
           : rc == BRIDGE_INVALID                            ? 400u
           : rc == BRIDGE_NO_SCHEDULE || rc == BRIDGE_NO_APP ? 404u
                                                             : 409u;
}

static uint8_t what_of(const struct config_edit *e) {
    uint8_t what = 0;
    for (unsigned i = 0; i < FIELDS_N; i++) {
        if (FIELDS[i].kind == e->kind && FIELDS[i].method == e->method
            && (FIELDS[i].name == NULL || (e->seen >> i & 1u))) {
            what = FIELDS[i].what;
        }
    }
    return what;
}

void config_edit_make(
    struct config_edit *e, bool is_owner, uint32_t now_ms, uint8_t *week, struct edit_result *out) {
    *out = (struct edit_result){.code = 400, .word = "invalid"};
    if (e->wrong == JSON_BAD
        || (e->wrong == JSON_GOES_ON && e->has_body && !config_json_is_whole(&e->json))) {
        out->word = "not_json";
        return;
    }
    if (e->wrong != JSON_GOES_ON || !is_all_there(e)) {
        out->word = e->has_body ? "invalid" : "not_json";
        return;
    }
    const enum change_what what = (enum change_what)what_of(e);
    if (!is_owner
        && (what == ACCESS_NEW || what == ACCESS_REMOVE
            || (what == APP_WINDOW && e->method == POST))) {
        *out = (struct edit_result){.code = 403, .word = "needs_button"};
        return;
    }
    if (config_change_is_off(what)) {
        *out = (struct edit_result){.code = 409, .word = "listening"};
        return;
    }
    const bool         is_device = e->kind == STATE_DEVICE;
    struct change_with w         = {
                .dev        = is_device ? (uint8_t)e->one : e->dev,
                .v          = is_device ? e->v : (int32_t)e->one,
                .yes        = what == APP_WINDOW ? e->method == POST : e->yes,
                .name       = e->name,
                .has_target = says(e, WITH_TARGET),
                .target     = e->v,
                .ends       = says(e, WITH_ENDS) ? e->ends : BRIDGE_ENDS_DEFAULT,
    };
    const enum bridge_rc rc = e->is_gone ? BRIDGE_NO_DEVICE
                              : what == SCHEDULE_SET
                                  ? schedule_put(e, week)
                                  : config_change_do(what, &w, now_ms, &out->zone);
    /* The zone is there, and only its schedule is not. */
    out->code     = what == MANUAL_SET && rc == BRIDGE_NO_SCHEDULE ? 409u : config_edit_code(rc);
    out->word     = config_change_word(rc);
    out->made_key = rc == BRIDGE_OK && what == ACCESS_NEW;
    if (out->made_key || (rc == BRIDGE_OK && what == ZONE_NEW)) {
        out->code = 201;
    }
}
