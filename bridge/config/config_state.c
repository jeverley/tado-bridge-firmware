#include "config/config_state.h"

#include "bridge.h"
#include "bridge_apps.h"
#include "bridge_listener.h"
#include "bridge_manage.h"
#include "config/config_access.h"
#include "config/config_schedule.h"

#include "config_page.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

struct text {
    char    *at;
    size_t   n;
    uint32_t sum; /* of what was added */
};

uint32_t config_state_sum(uint32_t sum, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        sum = (sum ^ (uint8_t)s[i]) * 16777619u;
    }
    return sum;
}

static void add_va(struct text *t, const char *fmt, va_list args) {
    const int k = vsnprintf(t->at + t->n, PAGE_PIECE_MAX - t->n, fmt, args);
    if (k > 0) {
        t->n += (size_t)k;
        t->n = t->n < PAGE_PIECE_MAX ? t->n : PAGE_PIECE_MAX - 1u;
    }
}

static void add(struct text *t, const char *fmt, ...) {
    const size_t from = t->n;
    va_list      args;
    va_start(args, fmt);
    add_va(t, fmt, args);
    va_end(args);
    t->sum = config_state_sum(t->sum, t->at + from, t->n - from);
}

/* What changes by itself is not in the checksum. */
static void add_unsummed(struct text *t, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    add_va(t, fmt, args);
    va_end(args);
}

/* A name has no control characters (bridge_zone_name_set()), but one from a server may. */
static void add_text(struct text *t, const char *name, const char *s) {
    add(t, "\"%s\":\"", name);
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        add(t, c == '"' || c == '\\' ? "\\%c" : "%c", c < 0x20u || c == 0x7Fu ? ' ' : c);
    }
    add(t, "\"");
}

static const char *yes_no(bool is) {
    return is ? "true" : "false";
}

/* A device by its serial, or by its slot until it has said that: "slot5". */
#define ID_MAX (BRIDGE_SERIAL_MAX > 8u ? BRIDGE_SERIAL_MAX : 8u)
static void id_get(uint8_t dev, char out[ID_MAX]) {
    if (!bridge_device_serial_get(dev, out, BRIDGE_SERIAL_MAX)) {
        snprintf(out, ID_MAX, "slot%u", dev);
    }
}

static void add_device(struct text *t, const char *name, uint8_t dev) {
    char id[ID_MAX];
    if (dev == BRIDGE_DEVICE_NONE) {
        add(t, "\"%s\":null", name);
    } else {
        id_get(dev, id);
        add_text(t, name, id);
    }
}

static void add_reach(struct text *t, uint8_t reach) {
    add(t,
        "\"reach\":\"%s\"",
        reach == BRIDGE_REACH_HEARD   ? "heard"
        : reach == BRIDGE_REACH_QUIET ? "quiet"
                                      : "unknown");
}

/* --- What is set ------------------------------------------------------------------- */
/* on and target. A heating zone that is off has its frost protection as target. Hot water has none
 * while it is off, nor if it is a relay. */
static void add_set(struct text *t, uint8_t zone, bool on, bool has_target, int16_t target) {
    add(t, "\"on\":%s", yes_no(on));
    if (!on && zone != 0) {
        add(t, ",\"target\":%d", BRIDGE_TARGET_C100_MIN);
    } else if (on && has_target) {
        add(t, ",\"target\":%d", target);
    }
}

/* How the manual change ends, and what became of the last command. */
static void add_manual(struct text *t, uint8_t zone) {
    static const char *const STATES[] = {
        [BRIDGE_COMMAND_SENDING]  = "sending",
        [BRIDGE_COMMAND_ARRIVED]  = "arrived",
        [BRIDGE_COMMAND_GIVEN_UP] = "given_up",
    };
    const enum bridge_command_state is = bridge_command_state_get(zone);
    struct bridge_manual            m;
    char                            text[CONFIG_ENDS_MAX];
    if (bridge_manual_get(zone, &m)) {
        add(t, ",\"ends\":%s", config_ends_get(m.ends, text));
        if (m.ends != BRIDGE_ENDS_NEXT && m.ends != BRIDGE_ENDS_NEVER) {
            add_unsummed(t, ",\"left_s\":%lu", (unsigned long)m.left_s);
        }
    }
    if (is != BRIDGE_COMMAND_NOT_KNOWN) {
        add(t, ",\"command\":\"%s\"", STATES[is]);
    }
}

/* Whether there is a schedule, what is set, what the schedule says and how a manual change ends. */
static void add_state(struct text *t, uint8_t zone, bool on, bool has_target, int16_t target) {
    struct bridge_schedule_now now;
    uint32_t                   ends;
    const enum bridge_rc       has = bridge_schedule_ends_get(zone, &ends);
    if (has != BRIDGE_BUSY) { /* else the flash was not read yet */
        add(t, ",\"schedule\":%s", yes_no(has != BRIDGE_NO_SCHEDULE && has != BRIDGE_NO_ZONE));
    }
    if (bridge_schedule_now_get(zone, &now) != BRIDGE_OK) {
        return; /* its devices did not report yet */
    }
    add(t, ",");
    add_set(t, zone, on, has_target, target);
    if (has == BRIDGE_NO_SCHEDULE || has == BRIDGE_NO_ZONE) {
        add(t, ",\"follows\":false");
    } else {
        add(t, ",\"follows\":%s,\"scheduled\":{", yes_no(!now.manual));
        add_set(t, zone, now.on, now.c100_known && has_target, now.c100);
        add(t, "}");
    }
    add_manual(t, zone);
}

/* --- Each of them -------------------------------------------------------------------- */
/* The zone's is its measuring device's, or any device's if that is not known (model/zone.c). */
static bool has_demand(const struct bridge_zone *z) {
    const struct bridge_device *m =
        z->measuring < BRIDGE_DEVICES_MAX ? bridge_device_get(z->measuring) : NULL;
    if (m != NULL && m->zone == z->zone) {
        return m->demand != BRIDGE_DEMAND_NONE;
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        const struct bridge_device *d = bridge_device_get(i);
        if (d->zone == z->zone && d->demand != BRIDGE_DEMAND_NONE && bridge_device_is_present(i)) {
            return true;
        }
    }
    return false;
}

static void zone(struct text *t, const struct bridge_zone *z) {
    uint8_t              dev = BRIDGE_DEVICE_NONE;
    const enum bridge_rc rc  = bridge_zone_controller_get(z->zone, &dev);
    add(t, "{\"id\":%u,", z->zone);
    add_text(t, "name", z->name);
    if (z->flags & BRIDGE_ZONE_HAS_TEMP) {
        add(t, ",\"temp\":%d", z->temp_c100);
    }
    if (z->flags & BRIDGE_ZONE_HAS_HUMIDITY) {
        add(t, ",\"humidity\":%u", z->humidity_p100);
    }
    add_state(t, z->zone, z->heat, true, z->target_c100);
    add(t, ",\"min\":%d,\"max\":%d", BRIDGE_TARGET_C100_MIN, BRIDGE_TARGET_C100_MAX);
    if (has_demand(z)) {
        add(t, ",\"demand\":%u", z->demand);
    }
    add(t, ",");
    add_reach(t, z->reach);
    add(t, ",");
    add_device(t, "measuring", z->measuring);
    if (rc == BRIDGE_OK) {
        add(t, ",");
        add_device(t, "controller", dev);
    } else if (rc == BRIDGE_CONTROLLER_NOT_READY) {
        add(t, ",\"controller_lost\":true");
    }
    if (bridge_zone_is_new(z->zone)) {
        add(t, ",\"new\":true");
    }
    add(t, "}");
}

static void needs(struct text *t, uint8_t dev) {
    static const struct {
        uint8_t     bit;
        const char *name;
    } NEEDS[] = {
        {BRIDGE_DEVICE_NEEDS_INTERFACE, "interface"},
        {BRIDGE_DEVICE_NEEDS_WATER_MAX, "water_max"},
        {BRIDGE_DEVICE_NEEDS_HOT_WATER, "hot_water"},
        {BRIDGE_DEVICE_NEEDS_REPORTS, "reports"},
        {BRIDGE_DEVICE_NEEDS_CONTROLLER, "controller"},
        {BRIDGE_DEVICE_NEEDS_PLACE, "place"},
        {BRIDGE_DEVICE_NEEDS_CIRCUIT, "circuit"},
    };
    uint8_t     bits  = 0;
    const char *comma = "";
    (void)bridge_device_needs_get(dev, &bits);
    add(t, ",\"needs\":[");
    for (unsigned i = 0; i < sizeof NEEDS / sizeof NEEDS[0]; i++) {
        if (bits & NEEDS[i].bit) {
            add(t, "%s\"%s\"", comma, NEEDS[i].name);
            comma = ",";
        }
    }
    add(t, "]");
}

/* Why it has no zone yet, and whether others wait for it. */
static void waits(struct text *t, uint8_t dev) {
    static const char *const WAITS[] = {
        [BRIDGE_WAIT_NOT_KNOWN]       = "kind",
        [BRIDGE_WAIT_CONTROLLER_FULL] = "controller_full",
        [BRIDGE_WAIT_CONTROLLERS]     = "controllers",
        [BRIDGE_WAIT_NO_ZONE]         = "no_zone",
        [BRIDGE_WAIT_HOME_NOT_KNOWN]  = "home",
    };
    const enum bridge_wait why = bridge_device_wait_get(dev);
    if (why != BRIDGE_WAIT_NONE) {
        add(t, ",\"wait\":\"%s\"", WAITS[why]);
    }
    if (bridge_device_is_unplaced(dev)) {
        add(t, ",\"unplaced\":true");
    }
}

/* The zones that call no Zone Controller, on the one that came since. */
static void zones_to_take(struct text *t, uint8_t dev) {
    uint8_t        asks;
    const uint16_t zones = bridge_controller_question_get(&asks);
    const char    *comma = "";
    if (zones == 0 || asks != dev) {
        return;
    }
    add(t, ",\"zones_to_take\":[");
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (zones >> i & 1u) {
            add(t, "%s%u", comma, bridge_zone_slot_get(i)->zone);
            comma = ",";
        }
    }
    add(t, "]");
}

static void device(struct text *t, uint8_t dev) {
    static const char *const KINDS[] = {
        [BRIDGE_KIND_NONE]     = "unknown",
        [BRIDGE_KIND_VALVE]    = "valve",
        [BRIDGE_KIND_WALL]     = "thermostat",
        [BRIDGE_KIND_SENSOR]   = "sensor",
        [BRIDGE_KIND_RECEIVER] = "receiver",
    };
    const struct bridge_device *d = bridge_device_get(dev);
    uint32_t                    ago_s;
    int16_t                     offset;
    bool                        controls;
    uint16_t                    interface;
    uint8_t                     water_c;
    add(t, "{");
    add_device(t, "id", dev);
    add(t, ",\"kind\":\"%s\"", KINDS[d->kind]);
    if (d->kind != BRIDGE_KIND_RECEIVER && bridge_zone_get(d->zone) != NULL) {
        add(t, ",\"zone\":%u", d->zone);
    }
    if (d->flags & BRIDGE_DEVICE_HAS_TEMP) {
        add(t, ",\"temp\":%d", d->temp_c100);
    }
    if (d->flags & BRIDGE_DEVICE_HAS_HUMIDITY) {
        add(t, ",\"humidity\":%u", d->humidity_p100);
    }
    if (d->demand != BRIDGE_DEMAND_NONE) {
        add(t, ",\"demand\":%u", d->demand);
    }
    /* Before the first reading the framework says 100 %. */
    if (d->battery[0] != 0 || d->battery[1] != 0 || (d->flags & BRIDGE_DEVICE_LOW)) {
        add(t,
            ",\"battery\":%u,\"low\":%s",
            bridge_device_battery_get(dev),
            yes_no(d->flags & BRIDGE_DEVICE_LOW));
    }
    add(t, ",");
    add_reach(t, d->reach);
    if (bridge_device_heard_get(dev, &ago_s)) {
        add_unsummed(t, ",\"heard_s\":%lu", (unsigned long)ago_s);
    }
    if (bridge_device_offset_get(dev, &offset)) {
        add(t, ",\"offset\":%d", offset);
    }
    add(t, ",\"due\":%s", yes_no(bridge_device_is_due(dev)));
    needs(t, dev);
    waits(t, dev);
    if (d->kind == BRIDGE_KIND_WALL || d->kind == BRIDGE_KIND_RECEIVER) {
        if (bridge_device_controls_get(dev, &controls) == BRIDGE_OK) {
            add(t, ",\"controls\":%s", yes_no(controls));
        }
        if (bridge_controller_interface_get(dev, &interface) == BRIDGE_OK) {
            add(t, ",\"interface\":%u", interface);
        }
        if (bridge_controller_water_max_get(dev, &water_c) == BRIDGE_OK) {
            add(t, ",\"water_max\":%u", water_c);
        }
    }
    zones_to_take(t, dev);
    add(t, "}");
}

static void hot_water(struct text *t) {
    const struct bridge_hot_water *h   = bridge_hot_water_get();
    uint8_t                        dev = BRIDGE_DEVICE_NONE;
    const bool                     has = bridge_hot_water_device_get(&dev) == BRIDGE_OK;
    add(t, "{");
    add_text(t, "name", bridge_hot_water_name_get());
    if (has) {
        add(t, ",");
        add_device(t, "device", dev);
    }
    if (h != NULL && (!has || dev != BRIDGE_DEVICE_NONE)) {
        const bool is_digital = h->max_c100 != 0;
        if (is_digital) {
            add(t, ",\"min\":%d,\"max\":%d", BRIDGE_HOT_WATER_C100_MIN, h->max_c100);
            add(t, ",\"tank\":%s", yes_no(has && bridge_device_has_tank(dev)));
        }
        if (h->has_temp) {
            add(t, ",\"temp\":%d", h->temp_c100);
        }
        add_state(t, 0, h->on, is_digital, h->target_c100);
        add(t, ",");
        add_reach(t, h->reach);
    }
    if (bridge_hot_water_control_get(&dev) == BRIDGE_OK) {
        add(t, ",");
        add_device(t, "control", dev);
    }
    add(t, "}");
}

/* Its form has no quotes (time_zone_parse()). */
static void add_time(struct text *t, uint32_t now_ms) {
    char     rule[BRIDGE_TIME_ZONE_MAX];
    uint8_t  day;
    uint16_t minute;
    if (bridge_time_zone_get(rule) == BRIDGE_OK) {
        add(t, ",");
        add_text(t, "time_zone", rule);
    }
    if (bridge_time_local_get(now_ms, &day, &minute)) {
        add_unsummed(t, ",\"day\":%u,\"time\":\"%02u:%02u\"", day, minute / 60u, minute % 60u);
    }
}

static void bridge(struct text *t, uint32_t now_ms) {
    const struct bridge_listener *l = bridge_listener_get();
    struct bridge_info            info;
    uint8_t                       key[ACCESS_KEY_LEN];
    uint32_t                      ago_s;
    bridge_info_get(&info);
    add(t, "{\"api\":1,\"firmware\":\"%.*s\"", (int)sizeof info.build, info.build);
    if (info.serial[0] != '\0') {
        add(t, ",");
        add_text(t, "serial", info.serial);
    }
    add(t,
        ",\"can\":[\"read\",\"change\"],\"ready\":%s",
        yes_no(bridge_zones_check() == BRIDGE_OK));
    if (l != NULL) { /* only a board that can */
        add(t, ",\"listening\":%s", yes_no(l->is_on()));
    }
    add_time(t, now_ms);
    const bool has_key = config_access_get(key);
    add(t, ",\"key\":%s", has_key ? "{" : "null");
    if (has_key && config_access_used_get(&ago_s)) {
        add_unsummed(t, "\"used_s\":%lu", (unsigned long)ago_s);
    }
    add(t, has_key ? "}}" : "}");
}

/* --- The apps ----------------------------------------------------------------------- */
/* The code to add one is for the owner at the page: an app that has it stays, whatever becomes of
 * the key. */
static void apps_start(struct text *t, const struct bridge_apps *apps, bool is_owner) {
    char           code[BRIDGE_APP_CODE_MAX] = "";
    const uint32_t open_s                    = apps->window_get(code);
    add(t, "{");
    add_text(t, "name", apps->name);
    if (open_s != 0) {
        add(t, ",\"open_s\":");
        add_unsummed(t, "%lu", (unsigned long)open_s);
        if (is_owner) {
            add(t, ",");
            add_text(t, "code", code);
        }
    }
    add(t, ",\"list\":[");
}

static void app(struct text *t, const struct bridge_app *a) {
    add(t, "{\"id\":%u,", a->id);
    add_text(t, "name", a->name);
    add(t, "}");
}

/* --- The pieces --------------------------------------------------------------------- */
/* What is asked for by itself can go before it is read: then there is nothing. */
static void one(struct text *t, const struct state_of *of) {
    if (of->kind == STATE_BRIDGE) {
        bridge(t, of->now_ms);
    } else if (of->kind == STATE_ZONE && bridge_zone_get((uint8_t)of->one) != NULL) {
        zone(t, bridge_zone_get((uint8_t)of->one));
    } else if (of->kind == STATE_DEVICE && bridge_device_is_present((uint8_t)of->one)) {
        device(t, (uint8_t)of->one);
    } else if (of->kind == STATE_HOT_WATER) {
        hot_water(t);
    }
    add(t, "\n");
}

/* What a list has in its place i. False if there is nothing. */
static bool entry(struct text *t, uint8_t kind, unsigned i, const char *comma) {
    const struct bridge_zone *z = kind == STATE_ZONES ? bridge_zone_slot_get(i) : NULL;
    struct bridge_app         a = {0};
    if (kind == STATE_ZONES     ? z == NULL || !z->used
        : kind == STATE_DEVICES ? !bridge_device_is_present((uint8_t)i)
                                : bridge_apps_get() == NULL || !bridge_apps_get()->get(i, &a)) {
        return false;
    }
    add(t, "%s", comma);
    if (kind == STATE_ZONES) {
        zone(t, z);
    } else if (kind == STATE_DEVICES) {
        device(t, (uint8_t)i);
    } else {
        app(t, &a);
    }
    return true;
}

/* How many places a list has: 0 for what is none. */
static unsigned places(uint8_t kind) {
    return kind == STATE_ZONES     ? BRIDGE_ZONES_MAX
           : kind == STATE_DEVICES ? BRIDGE_DEVICES_MAX
           : kind == STATE_APPS    ? BRIDGE_APPS_MAX
                                   : 0u;
}

/* The pieces of a list: its start, each place and the end. */
#define MORE 0x8000u /* in *at: the list has something already */

size_t config_state_next(const struct state_of *of, unsigned *at, char *out, uint32_t *sum) {
    const unsigned n = places(of->kind);
    while ((*at & ~MORE) <= (n != 0 ? n + 1u : 0u)) {
        const unsigned i    = *at & ~MORE;
        bool           more = (*at & MORE) != 0;
        struct text    t    = {out, 0, *sum};
        if (n == 0) {
            one(&t, of);
        } else if (i > n) {
            add(&t, "]}\n");
        } else if (i != 0) {
            more = entry(&t, of->kind, i - 1u, more ? "," : "") || more;
        } else if (of->kind == STATE_APPS && bridge_apps_get() != NULL) {
            apps_start(&t, bridge_apps_get(), of->is_owner);
        } else {
            add(&t, of->kind == STATE_ZONES ? "{\"zones\":[" : "{\"devices\":[");
        }
        *at = (i + 1u) | (more ? MORE : 0u);
        if (t.n != 0) {
            *sum = t.sum;
            return t.n;
        }
    }
    return 0;
}

/* "3", as a list gives it: no zeros before it. */
static bool zone_find(const char *s, uint8_t *zone) {
    char text[4];
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *z = bridge_zone_slot_get(i);
        if (z != NULL && z->used) {
            snprintf(text, sizeof text, "%u", z->zone);
            if (strcmp(s, text) == 0) {
                *zone = z->zone;
                return true;
            }
        }
    }
    return false;
}

bool config_state_device_find(const char *s, uint8_t *dev) {
    char id[ID_MAX];
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        id_get(i, id);
        if (bridge_device_is_present(i) && strcmp(s, id) == 0) {
            *dev = i;
            return true;
        }
    }
    return false;
}

/* "/7", which is in the list of apps. */
static bool app_find(const char *s, uint16_t *id) {
    const struct bridge_apps *apps = bridge_apps_get();
    struct bridge_app         a;
    char                      text[8];
    for (unsigned i = 0; i < BRIDGE_APPS_MAX && apps != NULL; i++) {
        if (apps->get(i, &a)) {
            snprintf(text, sizeof text, "/%u", a.id);
            if (strcmp(s, text) == 0) {
                *id = a.id;
                return true;
            }
        }
    }
    return false;
}

/* What a zone or the hot water has under it. */
static bool under_find(const char *s, uint8_t itself, uint8_t *kind) {
    *kind = *s == '\0' ? itself : strcmp(s, "/schedule") == 0 ? STATE_SCHEDULE : STATE_MANUAL;
    return *kind != STATE_MANUAL || strcmp(s, "/manual") == 0;
}

bool config_state_find(const char *path, struct state_of *of) {
    static const struct {
        const char *name;
        uint8_t     kind;
    } NAMES[] = {
        {"bridge", STATE_BRIDGE},
        {"zones", STATE_ZONES},
        {"devices", STATE_DEVICES},
        {"apps", STATE_APPS},
        {"apps/window", STATE_APP_WINDOW},
        {"listener/key", STATE_LISTENER_KEY},
        {"key", STATE_KEY},
    };
    static const char ZONE[] = "zones/", DEVICE[] = "devices/", WATER[] = "hot_water",
                      APP[] = "apps";
    of->one                 = 0;
    for (unsigned i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        if (strcmp(path, NAMES[i].name) == 0) {
            of->kind = NAMES[i].kind;
            return of->kind == STATE_APPS || of->kind == STATE_APP_WINDOW
                       ? bridge_apps_get() != NULL
                   : of->kind == STATE_LISTENER_KEY ? bridge_listener_get() != NULL
                                                    : true;
        }
    }
    uint8_t one = 0;
    if (strncmp(path, WATER, sizeof WATER - 1u) == 0) {
        return under_find(path + sizeof WATER - 1u, STATE_HOT_WATER, &of->kind);
    }
    if (strncmp(path, ZONE, sizeof ZONE - 1u) == 0) {
        char         number[4];
        const char  *s = path + sizeof ZONE - 1u;
        const size_t n = strcspn(s, "/");
        if (n >= sizeof number || !under_find(s + n, STATE_ZONE, &of->kind)) {
            return false;
        }
        memcpy(number, s, n);
        number[n]       = '\0';
        const bool here = zone_find(number, &one);
        of->one         = one;
        return here;
    }
    if (strncmp(path, DEVICE, sizeof DEVICE - 1u) == 0) {
        of->kind        = STATE_DEVICE;
        const bool here = config_state_device_find(path + sizeof DEVICE - 1u, &one);
        of->one         = one;
        return here;
    }
    of->kind = STATE_APP;
    return strncmp(path, APP, sizeof APP - 1u) == 0 && app_find(path + sizeof APP - 1u, &of->one);
}
