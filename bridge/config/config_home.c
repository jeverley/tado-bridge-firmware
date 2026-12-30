#include "config/config_home.h"

#include "bridge.h"
#include "bridge_apps.h"
#include "config/config_access.h"
#include "config_page.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

struct text {
    char  *at;
    size_t n;
};

static void add(struct text *t, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    const int k = vsnprintf(t->at + t->n, PAGE_PIECE_MAX - t->n, fmt, args);
    va_end(args);
    if (k > 0) {
        t->n += (size_t)k;
        t->n = t->n < PAGE_PIECE_MAX ? t->n : PAGE_PIECE_MAX - 1u;
    }
}

/* A name has no control characters (bridge_zone_name_set()), but one from a server may. */
static void add_text(struct text *t, const char *s) {
    add(t, "\"");
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        add(t, c == '"' || c == '\\' ? "\\%c" : "%c", c < 0x20u || c == 0x7Fu ? ' ' : c);
    }
    add(t, "\"");
}

static const char *yes_no(bool is) {
    return is ? "true" : "false";
}

static void add_device(struct text *t, const char *name, uint8_t dev) {
    if (dev == BRIDGE_DEVICE_NONE) {
        add(t, ",\"%s\":null", name);
    } else {
        add(t, ",\"%s\":%u", name, dev);
    }
}

static void zone(struct text *t, const struct bridge_zone *z) {
    uint8_t              dev = BRIDGE_DEVICE_NONE;
    const enum bridge_rc rc  = bridge_zone_controller_get(z->zone, &dev);
    add(t, "{\"id\":%u,\"name\":", z->zone);
    add_text(t, z->name);
    add_device(t, "measuring", z->measuring);
    if (rc == BRIDGE_OK) {
        add_device(t, "controller", dev);
    } else {
        add(t, ",\"controller\":\"%s\"", rc == BRIDGE_CONTROLLER_NOT_READY ? "lost" : "unknown");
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

static void device(struct text *t, uint8_t dev) {
    static const char *const KINDS[] = {
        [BRIDGE_KIND_NONE]     = "unknown",
        [BRIDGE_KIND_VALVE]    = "valve",
        [BRIDGE_KIND_WALL]     = "thermostat",
        [BRIDGE_KIND_SENSOR]   = "sensor",
        [BRIDGE_KIND_RECEIVER] = "receiver",
    };
    const struct bridge_device *d = bridge_device_get(dev);
    char                        serial[BRIDGE_SERIAL_MAX];
    int16_t                     offset;
    uint32_t                    ago_s;
    bool                        controls;
    uint16_t                    interface;
    uint8_t                     water_c;
    add(t, "{\"id\":%u,\"kind\":\"%s\"", dev, KINDS[d->kind]);
    if (bridge_device_serial_get(dev, serial, sizeof serial)) {
        add(t, ",\"serial\":");
        add_text(t, serial);
    }
    if (d->zone != 0) {
        add(t, ",\"zone\":%u", d->zone);
    }
    if (bridge_device_offset_get(dev, &offset)) {
        add(t, ",\"offset\":%d", offset);
    }
    if (bridge_device_heard_get(dev, &ago_s)) {
        add(t, ",\"heard_s\":%lu", (unsigned long)ago_s);
    }
    add(t, ",\"quiet\":%s", yes_no(d->reach == BRIDGE_REACH_QUIET));
    add(t, ",\"low\":%s", yes_no(d->flags & BRIDGE_DEVICE_LOW));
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
    add(t, "}");
}

static void hot_water(struct text *t) {
    uint8_t dev = BRIDGE_DEVICE_NONE;
    add(t, "],\"hot_water\":{\"name\":");
    add_text(t, bridge_hot_water_name_get());
    if (bridge_hot_water_device_get(&dev) == BRIDGE_OK) {
        add_device(t, "device", dev);
        const struct bridge_hot_water *h = bridge_hot_water_get();
        if (h != NULL && h->max_c100 != 0) {
            add(t, ",\"max\":%d,\"tank\":%s", h->max_c100, yes_no(bridge_device_has_tank(dev)));
        }
    }
    if (bridge_hot_water_control_get(&dev) == BRIDGE_OK) {
        add_device(t, "control", dev);
    }
    add(t, "}");
}

/* The zones that call no Zone Controller, and one that came since. */
static void question(struct text *t) {
    uint8_t        dev;
    const uint16_t zones = bridge_controller_question_get(&dev);
    const char    *comma = "";
    if (zones == 0) {
        return;
    }
    add(t, ",\"question\":{\"device\":%u,\"zones\":[", dev);
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (zones >> i & 1u) {
            add(t, "%s%u", comma, bridge_zone_slot_get(i)->zone);
            comma = ",";
        }
    }
    add(t, "]}");
}

/* Whether there is a key for them, and when it was last used. */
static void integrations(struct text *t) {
    uint8_t  key[ACCESS_KEY_LEN];
    uint32_t ago_s;
    if (!config_access_get(key)) {
        add(t, ",\"access\":null");
    } else if (config_access_used_get(&ago_s)) {
        add(t, ",\"access\":{\"used_s\":%lu}", (unsigned long)ago_s);
    } else {
        add(t, ",\"access\":{}");
    }
}

static void apps_start(struct text *t, const struct bridge_apps *apps) {
    char           code[BRIDGE_APP_CODE_MAX] = "";
    const uint32_t open_s                    = apps->window_get(code);
    add(t, ",\"apps\":{\"name\":");
    add_text(t, apps->name);
    if (open_s != 0) {
        add(t, ",\"open_s\":%lu,\"code\":", (unsigned long)open_s);
        add_text(t, code);
    }
    add(t, ",\"list\":[");
}

/* The pieces: the start, each zone, the join, each device, the hot water, the apps, the question
 * and the end. */
#define ZONES   1u
#define JOIN    (ZONES + BRIDGE_ZONES_MAX)
#define DEVICES (JOIN + 1u)
#define WATER   (DEVICES + BRIDGE_DEVICES_MAX)
#define APPS    (WATER + 2u) /* after their start */
#define LAST    (APPS + BRIDGE_APPS_MAX)
#define MORE    0x8000u /* in *at: the list has something already */

size_t config_home_next(unsigned *at, char *out) {
    const struct bridge_apps *apps = bridge_apps_get();
    while ((*at & ~MORE) <= LAST) {
        const unsigned i    = *at & ~MORE;
        struct text    t    = {out, 0};
        bool           more = *at & MORE;
        if (i == 0) {
            add(&t, "{\"ready\":%s", yes_no(bridge_zones_check() == BRIDGE_OK));
            integrations(&t);
            add(&t, ",\"zones\":[");
            more = false;
        } else if (i < JOIN) {
            const struct bridge_zone *z = bridge_zone_slot_get(i - ZONES);
            if (z != NULL && z->used) {
                add(&t, "%s", more ? "," : "");
                zone(&t, z);
                more = true;
            }
        } else if (i == JOIN) {
            add(&t, "],\"devices\":[");
            more = false;
        } else if (i < WATER) {
            if (bridge_device_is_present((uint8_t)(i - DEVICES))) {
                add(&t, "%s", more ? "," : "");
                device(&t, (uint8_t)(i - DEVICES));
                more = true;
            }
        } else if (i == WATER) {
            hot_water(&t);
        } else if (i == LAST) {
            add(&t, "%s", apps != NULL ? "]}" : "");
            question(&t);
            add(&t, "}\n");
        } else if (apps != NULL && i < APPS) {
            apps_start(&t, apps);
            more = false;
        } else if (apps != NULL) {
            struct bridge_app a = {0};
            if (apps->get(i - APPS, &a)) {
                add(&t, "%s{\"id\":%u,\"name\":", more ? "," : "", a.id);
                add_text(&t, a.name);
                add(&t, "}");
                more = true;
            }
        }
        *at = (i + 1u) | (more ? MORE : 0u);
        if (t.n != 0) {
            return t.n;
        }
    }
    return 0;
}
