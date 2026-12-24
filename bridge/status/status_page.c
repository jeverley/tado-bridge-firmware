/* The status page's text (bridge/include/status_page.h). */
#include "status_page.h"

#include "board_interface.h"
#include "bridge.h"

#include <stdio.h>
#include <string.h>

enum {
    L_TITLE,
    L_IMAGE,
    L_UP,
    L_SETUP,
    L_SCHEDULES,
    L_STORE,
    L_MISSING,
    L_HOME,
    L_SOURCE,
    L_HOT,
    L_HOT_CONTROL,
    L_DEVICES,
    L_DEVICE,
    L_ZONES = L_DEVICE + BRIDGE_DEVICES_MAX,
    L_ZONE,
    L_CONTROLLER = L_ZONE + BRIDGE_ZONES_MAX, /* a line for each device that is one */
    L_END        = L_CONTROLLER + BRIDGE_DEVICES_MAX
};

static const char *kind_name(uint8_t kind) {
    switch (kind) {
        case BRIDGE_KIND_VALVE:
            return "valve";
        case BRIDGE_KIND_WALL:
            return "wall thermostat";
        case BRIDGE_KIND_SENSOR:
            return "wireless sensor";
        case BRIDGE_KIND_RECEIVER:
            return "wireless receiver";
        default:
            return "kind not known (it has not reported yet)";
    }
}

static int device_line(uint8_t dev, char *out, size_t max) {
    const struct bridge_device *d        = bridge_device_get(dev);
    char                        zone[24] = "no zone", offset[24] = "offset missing", wire[28] = "";
    int16_t                     c100;
    uint16_t                    id;
    if (!bridge_device_is_present(dev)) {
        return 0;
    }
    const struct bridge_zone *r = d->zone != 0 ? bridge_zone_get(d->zone) : NULL;
    if (d->zone != 0) {
        snprintf(zone, sizeof zone, "zone %u", (unsigned)d->zone);
    }
    if (d->kind == BRIDGE_KIND_RECEIVER) {
        snprintf(offset, sizeof offset, "no offset");
    }
    if (bridge_device_offset_get(dev, &c100)) {
        const unsigned a = (unsigned)(c100 < 0 ? -c100 : c100);
        snprintf(
            offset, sizeof offset, "offset %s%u.%02u C", c100 < 0 ? "-" : "", a / 100u, a % 100u);
    }
    if (bridge_device_interface_get(dev, &id)) {
        snprintf(wire, sizeof wire, ", boiler interface %u", (unsigned)id);
    }
    char     last[40] = "not heard since the bridge started";
    uint32_t ago;
    if (bridge_device_heard_get(dev, &ago)) {
        snprintf(last,
                 sizeof last,
                 "heard %lu h %lu min ago",
                 (unsigned long)(ago / 3600u),
                 (unsigned long)(ago / 60u % 60u));
    }
    return snprintf(out,
                    max,
                    "  %u: %s, %s%s, %s%s, %s%s\n",
                    (unsigned)dev,
                    kind_name(d->kind),
                    zone,
                    r && r->measuring == dev ? " (measures it)" : "",
                    offset,
                    wire,
                    last,
                    bridge_device_is_due(dev) ? "; has not read the change yet" : "");
}

/* A device's number, or what stands in its place. */
static int device_or(char *out, size_t max, const char *what, uint8_t dev, const char *none) {
    return dev < BRIDGE_DEVICES_MAX ? snprintf(out, max, "%s: device %u\n", what, (unsigned)dev)
                                    : snprintf(out, max, "%s: %s\n", what, none);
}

/* Whether zones can be configured here, or why not. */
static const char *configure(void) {
    switch (bridge_zones_check()) {
        case BRIDGE_NOT_HERE:
            return "done through the server";
        case BRIDGE_OK:
            return "possible, for zones whose devices' offsets are known";
        case BRIDGE_NO_NETWORK:
            return "refused, the bridge has no network";
        default:
            return "refused until the devices have told the home's number";
    }
}

/* All that a controller cannot be told for, after the n bytes that are in out. */
static size_t controller_needs(uint8_t dev, char *out, size_t max, size_t n) {
    static const struct {
        uint8_t     need;
        const char *what;
    } all[] = {{BRIDGE_CONTROLLER_NEEDS_INTERFACE, "boiler interface"},
               {BRIDGE_CONTROLLER_NEEDS_WATER_MAX, "highest water temperature"},
               {BRIDGE_CONTROLLER_NEEDS_HOT_WATER, "hot water device"},
               {BRIDGE_CONTROLLER_NEEDS_ZONES, "a zone's controller"},
               {BRIDGE_CONTROLLER_NEEDS_REPORTS, "a report still to come"}};
    uint8_t     needs;
    const char *before = "; no change reaches it, missing: ";
    (void)bridge_controller_needs_get(dev, &needs);
    for (size_t i = 0; i < sizeof all / sizeof all[0] && n < max; i++) {
        if (needs & all[i].need) {
            n += (size_t)snprintf(out + n, max - n, "%s%s", before, all[i].what);
            before = ", ";
        }
    }
    return n;
}

/* The zone's controller, where that is set here. */
static int zone_line(const struct bridge_zone *r, char *out, size_t max) {
    uint8_t              dev;
    char                 what[32] = "none";
    const enum bridge_rc rc = r->used ? bridge_zone_controller_get(r->zone, &dev) : BRIDGE_NO_ZONE;
    if (rc == BRIDGE_CONTROLLER_NOT_KNOWN) {
        snprintf(what, sizeof what, "not known, to be set");
    } else if (rc == BRIDGE_CONTROLLER_NOT_READY) {
        snprintf(what, sizeof what, "not in the network");
    } else if (rc != BRIDGE_OK) {
        return 0;
    } else if (dev != BRIDGE_DEVICE_NONE) {
        snprintf(what, sizeof what, "device %u", (unsigned)dev);
    }
    /* What the owner may have missed when it was set. A former controller is not named here: it has
     * its own line while it is in the device list, and none once it has lost its place. */
    uint8_t e = 0, m = 0;
    if (rc == BRIDGE_OK) {
        (void)bridge_zone_controller_effects_get(r->zone, dev, &e);
        (void)bridge_zone_measuring_effects_get(r->zone, &m);
    }
    return snprintf(out,
                    max,
                    "  zone %u: controller %s%s%s\n",
                    (unsigned)r->zone,
                    what,
                    m & BRIDGE_EFFECT_HEAT_STAYS ? "; the boiler may stay on for it" : "",
                    e & BRIDGE_EFFECT_UNHEARD ? "; it has many zones, one may not get heat" : "");
}

static int controller_line(uint8_t dev, char *out, size_t max) {
    bool    wired;
    uint8_t c;
    char    water[16] = "not set";
    if (!bridge_device_is_present(dev) || bridge_device_wired_get(dev, &wired) != BRIDGE_OK
        || !wired) {
        return 0;
    }
    if (bridge_controller_water_max_get(dev, &c) == BRIDGE_OK) {
        snprintf(water, sizeof water, "%u C", (unsigned)c);
    }
    size_t n = (size_t)snprintf(
        out, max, "  controller %u: highest water temperature %s", (unsigned)dev, water);
    n = controller_needs(dev, out, max, n);
    return (int)(n + (n < max ? (size_t)snprintf(out + n, max - n, "\n") : 0u));
}

/* The devices seen to drive a boiler. */
static int drivers(char *out, size_t max, bool missing) {
    size_t n   = (size_t)snprintf(out, max, "Drives the boiler:");
    bool   any = false;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (bridge_device_is_present(i) && bridge_device_drives_get(i) && n + 16u < max) {
            n += (size_t)snprintf(out + n, max - n, "%s device %u", any ? "," : "", (unsigned)i);
            any = true;
        }
    }
    return (int)n
           + snprintf(out + n,
                      max - n,
                      "%s\n",
                      any       ? ""
                      : missing ? " missing"
                                : " none heard of");
}

/* Whether the bridge can run the zones' schedules. */
static const char *schedules(void) {
    char rule[BRIDGE_TIME_ZONE_MAX];
    return bridge_schedule_count_get() == 0          ? "none set"
           : bridge_time_zone_get(rule) != BRIDGE_OK ? "waiting for the time zone"
           : !bridge_time_is_known()                 ? "waiting for the time"
                                                     : "running";
}

static int line(unsigned at, char *out, size_t max) {
    struct bridge_info           info;
    struct bridge_system_missing m;
    uint8_t                      hot = BRIDGE_DEVICE_NONE;
    if (at >= L_CONTROLLER) {
        return controller_line((uint8_t)(at - L_CONTROLLER), out, max);
    }
    if (at >= L_ZONE) {
        return BRIDGE_CONFIGURABLE ? zone_line(bridge_zone_slot_get(at - L_ZONE), out, max) : 0;
    }
    if (at == L_ZONES) {
        return BRIDGE_CONFIGURABLE ? snprintf(out, max, "\nZone controllers:\n") : 0;
    }
    if (at >= L_DEVICE) {
        return device_line((uint8_t)(at - L_DEVICE), out, max);
    }
    const bool missing = bridge_system_missing_get(&m);
    switch (at) {
        case L_TITLE:
            return snprintf(out, max, "Bridge status\n\n");
        case L_IMAGE:
            bridge_info_get(&info);
            return snprintf(
                out, max, "Firmware: %.*s, %s\n", (int)sizeof info.build, info.build, info.server);
        case L_UP:
            bridge_info_get(&info);
            return snprintf(out,
                            max,
                            "Running for: %lu days %lu h %lu min\n",
                            (unsigned long)(info.up_s / 86400u),
                            (unsigned long)(info.up_s / 3600u % 24u),
                            (unsigned long)(info.up_s / 60u % 60u));
        case L_SETUP:
            return snprintf(out, max, "Configuring zones: %s\n", configure());
        case L_SCHEDULES:
            return BRIDGE_CONFIGURABLE ? snprintf(out, max, "Schedules: %s\n", schedules()) : 0;
        case L_STORE:
            return snprintf(out,
                            max,
                            "Saved in flash: %s, written %lu times so far\n\n",
                            bridge_is_saved() ? "everything" : "not the latest changes yet",
                            (unsigned long)bridge_kvs_writes_get());
        case L_MISSING:
            return snprintf(out,
                            max,
                            "To run with no server: %s\n",
                            m.devices == 0 ? "no device has reported yet"
                            : missing      ? "something is still missing"
                                           : "nothing is missing for the devices of a known kind");
        case L_HOME:
            return snprintf(out, max, "Home number: %s\n", m.home ? "missing" : "known");
        case L_SOURCE:
            return drivers(out, max, m.source);
        case L_HOT: {
            enum bridge_rc rc = bridge_hot_water_device_get(&hot);
            const bool     known =
                BRIDGE_CONFIGURABLE ? rc == BRIDGE_OK : bridge_system_hot_water_device_get(&hot);
            return device_or(out,
                             max,
                             "Drives the hot water",
                             known ? hot : BRIDGE_DEVICE_NONE,
                             known                 ? "none"
                             : BRIDGE_CONFIGURABLE ? "not set"
                             : m.hot_water         ? "missing"
                                                   : "none heard of");
        }
        case L_HOT_CONTROL:
            if (bridge_hot_water_control_get(&hot) != BRIDGE_OK) {
                hot = bridge_system_hot_water_control_get();
            }
            return hot == BRIDGE_DEVICE_NONE
                       ? 0
                       : device_or(out, max, "Controls the hot water", hot, "none");
        default:
            return snprintf(out, max, "\nDevices:\n");
    }
}

size_t status_page_next(unsigned *at, char *out) {
    while (*at < L_END) {
        const int n = line((*at)++, out, STATUS_PAGE_LINE_MAX);
        if (n > 0) {
            return (size_t)n < STATUS_PAGE_LINE_MAX ? (size_t)n : STATUS_PAGE_LINE_MAX - 1u;
        }
    }
    return 0;
}

bool status_page_input(struct status_page_request *r, const uint8_t *p, size_t n) {
    static const char want[] = "GET / ";
    for (size_t i = 0; i < n; i++) {
        if (r->n < sizeof want - 1u) {
            r->other = r->other || p[i] != (uint8_t)want[r->n];
            r->n++;
        }
        if (p[i] == '\n') {
            if (++r->blank == 2u) {
                return true;
            }
        } else if (p[i] != '\r') {
            r->blank = 0;
        }
    }
    return false;
}

const char *status_page_header(const struct status_page_request *r) {
    return r->other ? "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                    : "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                      "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
}
