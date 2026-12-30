#include "config/config_change.h"

#include "bridge.h"
#include "bridge_apps.h"
#include "bridge_listener.h"
#include "config/config_access.h"

#include <string.h>

/* The longest is a week, two digits for each byte: "schedule_set", a zone and the week. */
_Static_assert(CHANGE_TEXT_MAX > 13u + 3u + 2u * BRIDGE_SCHEDULE_MAX, "it fits");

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

/* A whole number and nothing else. */
static bool number_read(const char *s, int32_t min, int32_t max, int32_t *out) {
    const bool minus = *s == '-';
    int32_t    v     = 0;
    s += minus;
    if (*s == '\0') {
        return false;
    }
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > 99999) {
            return false;
        }
        v = v * 10 + (*s - '0');
    }
    *out = minus ? -v : v;
    return *out >= min && *out <= max;
}

/* A device is its number and its serial, "5 VA0123456789", or the number alone while its serial is
 * not known. The number may be another device's by now: BRIDGE_DEVICE_NONE then, as if it were
 * gone. False if it is neither. */
static bool device_read(char *s, uint8_t *dev) {
    char    known[BRIDGE_SERIAL_MAX];
    char   *serial = strchr(s, ' ');
    int32_t v;
    if (serial != NULL) {
        *serial++ = '\0';
    }
    if (!number_read(s, 0, (int32_t)BRIDGE_DEVICES_MAX - 1, &v)) {
        return false;
    }
    const bool is_known = bridge_device_serial_get((uint8_t)v, known, sizeof known);
    const bool same     = is_known ? serial != NULL && strcmp(serial, known) == 0 : serial == NULL;
    *dev                = same ? (uint8_t)v : BRIDGE_DEVICE_NONE;
    return true;
}

enum what {
    ZONE_NAME,
    ZONE_MEASURING,
    ZONE_CONTROLLER,
    ZONE_NEW,
    ZONE_DONE,
    CONTROLLER_QUESTION,
    DEVICE_ZONE,
    DEVICE_OFFSET,
    DEVICE_REMOVE,
    DEVICE_CONTROLS,
    BOILER_INTERFACE,
    BOILER_WATER_MAX,
    HOT_WATER_DEVICE,
    HOT_WATER_CONTROL,
    APP_WINDOW,
    APP_REMOVE,
    SCHEDULE_SET,
    SCHEDULE_CLEAR,
    SCHEDULE_UNTIL_CHANGED,
    SCHEDULE_FOLLOW,
    TIME_ZONE,
    LISTEN,
    LISTEN_FORGET,
    ACCESS_NEW,
    ACCESS_REMOVE,
};

/* What each is made with: z a zone's number, d a device, D a device or "none", s a name, y "yes" or
 * "no", o an offset, i an interface, w a temperature, O "open" or "close",
 * a an app's number, h a week in hexadecimal digits. */
static const struct {
    const char *name, *with;
} CHANGES[] = {
    [ZONE_NAME]              = {"zone_name", "zs"},
    [ZONE_MEASURING]         = {"zone_measuring", "zd"},
    [ZONE_CONTROLLER]        = {"zone_controller", "zD"},
    [ZONE_NEW]               = {"zone_new", "ds"},
    [ZONE_DONE]              = {"zone_done", "z"},
    [CONTROLLER_QUESTION]    = {"controller_question", "dy"},
    [DEVICE_ZONE]            = {"device_zone", "dz"},
    [DEVICE_OFFSET]          = {"device_offset", "do"},
    [DEVICE_REMOVE]          = {"device_remove", "d"},
    [DEVICE_CONTROLS]        = {"device_controls", "dy"},
    [BOILER_INTERFACE]       = {"boiler_interface", "di"},
    [BOILER_WATER_MAX]       = {"boiler_water_max", "dw"},
    [HOT_WATER_DEVICE]       = {"hot_water_device", "D"},
    [HOT_WATER_CONTROL]      = {"hot_water_control", "D"},
    [APP_WINDOW]             = {"app_window", "O"},
    [APP_REMOVE]             = {"app_remove", "a"},
    [SCHEDULE_SET]           = {"schedule_set", "zh"},
    [SCHEDULE_CLEAR]         = {"schedule_clear", "z"},
    [SCHEDULE_UNTIL_CHANGED] = {"schedule_until_changed", "zy"},
    [SCHEDULE_FOLLOW]        = {"schedule_follow", "z"},
    [TIME_ZONE]              = {"time_zone", "s"},
    [LISTEN]                 = {"listen", "y"},
    [LISTEN_FORGET]          = {"listen_forget", ""},
    [ACCESS_NEW]             = {"access_new", ""},
    [ACCESS_REMOVE]          = {"access_remove", ""},
};
#define CHANGES_N (sizeof CHANGES / sizeof CHANGES[0])

struct with {
    uint8_t        dev;
    bool           gone; /* the device is another one by now */
    bool           yes;
    int32_t        v; /* the zone, or the number */
    const char    *name;
    const uint8_t *week;
    size_t         week_n;
};

static int digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* The bytes take the place of their digits. */
static bool week_read(char *s, struct with *w) {
    uint8_t *to = (uint8_t *)s;
    w->week     = to;
    for (; *s; s += 2) {
        const int a = digit(s[0]);
        const int b = a < 0 ? -1 : digit(s[1]);
        if (b < 0 || w->week_n == BRIDGE_SCHEDULE_MAX) {
            return false;
        }
        to[w->week_n++] = (uint8_t)(a << 4 | b);
    }
    return w->week_n != 0;
}

static bool with_read(char as, char *s, struct with *w) {
    switch (as) {
        case 'D':
            if (strcmp(s, "none") == 0) {
                w->dev = BRIDGE_DEVICE_NONE;
                return true;
            }
            /* fall through */
        case 'd':
            if (!device_read(s, &w->dev)) {
                return false;
            }
            w->gone = w->dev == BRIDGE_DEVICE_NONE;
            return true;
        case 's':
            w->name = s;
            return true;
        case 'y':
            w->yes = strcmp(s, "yes") == 0;
            return w->yes || strcmp(s, "no") == 0;
        case 'h':
            return week_read(s, w);
        case 'z':
            return number_read(s, 0, (int32_t)BRIDGE_ZONE_NUMBER_MAX, &w->v);
        case 'o':
            return number_read(s, INT16_MIN, INT16_MAX, &w->v);
        case 'O':
            w->v = strcmp(s, "open") == 0;
            return w->v || strcmp(s, "close") == 0;
        case 'i':
        case 'a':
            return number_read(s, 0, UINT16_MAX, &w->v);
        default:
            return number_read(s, 0, UINT8_MAX, &w->v);
    }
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

/* While it listens it runs no home, so nothing of one can be changed. */
static bool is_only_listening(enum what what) {
    const struct bridge_listener *l = bridge_listener_get();
    return what != LISTEN && what != LISTEN_FORGET && l != NULL && l->is_on();
}

/* The framework says only that it was not sent. */
static enum bridge_rc follow(uint8_t zone) {
    bool                 until;
    const enum bridge_rc rc = bridge_schedule_until_changed_get(zone, &until);
    if (rc == BRIDGE_NO_ZONE || rc == BRIDGE_NO_SCHEDULE) {
        return rc;
    }
    return bridge_command_send(zone, BRIDGE_COMMAND_RESUME, 0) ? BRIDGE_OK : BRIDGE_BUSY;
}

static enum bridge_rc make(enum what what, const struct with *w, uint32_t now_ms, uint8_t *made) {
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
            return app_window(w->v != 0);
        case SCHEDULE_SET:
            return bridge_schedule_set(zone, w->week, w->week_n);
        case SCHEDULE_CLEAR:
            return bridge_schedule_clear(zone);
        case SCHEDULE_UNTIL_CHANGED:
            return bridge_schedule_until_changed_set(zone, w->yes);
        case SCHEDULE_FOLLOW:
            return follow(zone);
        case LISTEN:
            return listen(w->yes);
        case LISTEN_FORGET:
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

/* The next line of the rest, or NULL. */
static char *line_next(char **rest) {
    char *line = *rest;
    if (line != NULL && (*rest = strchr(line, '\n')) != NULL) {
        *(*rest)++ = '\0';
    }
    return line;
}

bool config_change_make(char *text, uint32_t now_ms, struct config_result *out) {
    char       *rest = text;
    const char *name = line_next(&rest);
    struct with w    = {.dev = BRIDGE_DEVICE_NONE};
    unsigned    i    = 0;
    while (i < CHANGES_N && strcmp(CHANGES[i].name, name) != 0) {
        i++;
    }
    if (i == CHANGES_N) {
        return false;
    }
    for (const char *as = CHANGES[i].with; *as; as++) {
        char *line = line_next(&rest);
        if (line == NULL || !with_read(*as, line, &w)) {
            return false;
        }
    }
    if (rest != NULL) {
        return false; /* more than it takes */
    }
    out->zone     = 0;
    out->made_key = false;
    if (is_only_listening((enum what)i)) {
        out->word = "listening";
        return true;
    }
    const enum bridge_rc rc =
        w.gone ? BRIDGE_NO_DEVICE : make((enum what)i, &w, now_ms, &out->zone);
    out->word     = config_change_word(rc);
    out->zone     = rc == BRIDGE_OK ? out->zone : 0;
    out->made_key = rc == BRIDGE_OK && i == ACCESS_NEW;
    return true;
}
