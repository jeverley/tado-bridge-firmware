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
    L_CIRCUIT,
    L_SOURCE,
    L_HOT,
    L_HOT_CONTROL,
    L_DEVICES,
    L_DEVICE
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
    return snprintf(out,
                    max,
                    "  %u: %s, %s%s, %s%s%s\n",
                    (unsigned)dev,
                    kind_name(d->kind),
                    zone,
                    r && r->measuring == dev ? " (measures it)" : "",
                    offset,
                    wire,
                    bridge_device_is_due(dev) ? ", still to read a change" : "");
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
        case BRIDGE_UNKNOWN_KIND:
            return "refused, a device's kind is not known";
        case BRIDGE_WALL:
            return "refused, two devices could drive the boiler";
        default:
            return "refused, not enough is known of what drives the boiler";
    }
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
    const uint8_t               *doc;
    size_t                       len;
    uint8_t                      hot = BRIDGE_DEVICE_NONE;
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
        case L_CIRCUIT:
            return snprintf(out,
                            max,
                            "Heating circuit: %s\n",
                            bridge_system_circuit_get(&doc, &len) != 0 ? "known"
                            : m.circuit_long ? "missing, longer than can be kept"
                            : m.circuit      ? "missing"
                                             : "none heard of");
        case L_SOURCE:
            return device_or(out,
                             max,
                             "Drives the boiler",
                             bridge_system_heat_source_get(),
                             m.source ? "missing" : "none heard of");
        case L_HOT:
            return device_or(out,
                             max,
                             "Drives the hot water",
                             bridge_system_hot_water_device_get(&hot) ? hot : BRIDGE_DEVICE_NONE,
                             bridge_system_hot_water_device_get(&hot) ? "none"
                             : m.hot_water                            ? "missing"
                                                                      : "none heard of");
        case L_HOT_CONTROL:
            hot = bridge_system_hot_water_control_get();
            return hot == BRIDGE_DEVICE_NONE
                       ? 0
                       : device_or(out, max, "Controls the hot water", hot, "none");
        default:
            return snprintf(out, max, "\nDevices:\n");
    }
}

size_t status_page_next(unsigned *at, char *out) {
    while (*at < L_DEVICE + BRIDGE_DEVICES_MAX) {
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
