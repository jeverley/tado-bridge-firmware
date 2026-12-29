/* The home as an app sees it: a thermostat for each zone, sensors and a battery
 * for each device, and a water heater for the hot water, each on an endpoint of its
 * own. Here is what there is and what they have in common. */
#include "mt_home.h"

#include <string.h>

_Static_assert(MT_ZONES == BRIDGE_ZONES_MAX && MT_DEVICES == BRIDGE_DEVICES_MAX, "as bridge.h");

struct mt_place mt_places[MT_PLACES];
int16_t         mt_plans[MT_ZONES];

/* What the framework has no change bit for: a sum over each name, and for a
 * device whether its battery is known. */
static uint16_t names[MT_PLACES];
#define HAS_BATTERY 0x8000u

/* --- What there is --------------------------------------------------- */
uint16_t mt_endpoint_at(unsigned spot) {
    if (spot < 2u) {
        return (uint16_t)spot;
    }
    const struct mt_place *p = &mt_places[spot - MT_ZONES_AT];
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

static uint16_t sum(const char *s) {
    uint32_t h = 2166136261u;
    while (*s != '\0') {
        h = (h ^ (uint8_t)*s++) * 16777619u;
    }
    return (uint16_t)((h ^ h >> 15) & 0x7FFFu);
}

/* --- Names ------------------------------------------------------------------- */
/* An app has room for 32 bytes, the framework for 40: no letter is cut in two. */
static size_t cut(const char *s, size_t most) {
    size_t n = strlen(s);
    if (n > most) {
        n = most;
        while (n > 0u && ((uint8_t)s[n] & 0xC0u) == 0x80u) {
            n--;
        }
    }
    return n;
}

/* The owner's own name of a zone or the hot water. */
static const char *own_name(unsigned spot) {
    return spot == MT_WATER_AT ? bridge_hot_water_name_get()
                               : bridge_zone_slot_get(spot - MT_ZONES_AT)->name;
}

/* A device by its zone and what it is, with a number from the second of a kind,
 * "Lounge TRV 2". The framework's own name for it has its model and serial,
 * which is more than an app has room for. */
static size_t device_name(uint8_t dev, char out[MT_NAME_MAX]) {
    const struct bridge_device *d    = bridge_device_get(dev);
    const char                 *zone = bridge_zone_get(d->zone)->name;
    const char                 *kind = d->kind == BRIDGE_KIND_VALVE  ? " TRV"
                                       : d->kind == BRIDGE_KIND_WALL ? " wall thermostat"
                                                                     : " sensor";
    unsigned                    same = 1;
    for (uint8_t i = 0; i < dev; i++) {
        const struct bridge_device *o = bridge_device_get(i);
        same += o->zone == d->zone && o->kind == d->kind;
    }
    size_t k = strlen(kind), digits = same < 2u ? 0u : same < 10u ? 2u : 3u;
    size_t n = cut(zone, MT_NAME_MAX - k - digits);
    while (n > 0u && zone[n - 1u] == ' ') {
        n--;
    }
    memcpy(out, zone, n);
    memcpy(out + n, kind, k);
    n += k;
    if (digits != 0u) {
        out[n++] = ' ';
        if (digits == 3u) {
            out[n++] = (char)('0' + same / 10u);
        }
        out[n++] = (char)('0' + same % 10u);
    }
    return n;
}

/* --- What changed ------------------------------------------------------------- */
static void renamed(unsigned spot, uint16_t is) {
    if (names[spot - MT_ZONES_AT] != is) {
        names[spot - MT_ZONES_AT] = is;
        mt_touch(spot, MT_C_ABOUT);
    }
}

static bool is_reached(unsigned spot) {
    uint8_t reach = spot < MT_DEVICES_AT ? bridge_zone_slot_get(spot - MT_ZONES_AT)->reach
                    : spot == MT_WATER_AT
                        ? bridge_hot_water_get()->reach
                        : bridge_device_get((uint8_t)(spot - MT_DEVICES_AT))->reach;
    return reach != BRIDGE_REACH_QUIET;
}

/* What an app was last told, a bit for each spot. One that has only just come is no news. */
static void reach_poll(unsigned spot, bool came) {
    static uint8_t quiet[(MT_SPOTS + 7u) / 8u];
    bool           there = is_reached(spot);
    uint8_t        bit   = (uint8_t)(1u << spot % 8u);
    if (((quiet[spot / 8u] & bit) == 0u) != there) {
        quiet[spot / 8u] ^= bit;
        if (!came && mt_endpoint_at(spot) != MT_ANY_EP) { /* it may have to wait for its number */
            mt_event_add(MT_E_REACH, spot)->value = there;
        }
    }
}

static void tell(unsigned spot, bool came, uint8_t changed, const uint8_t bits[][2], size_t n) {
    reach_poll(spot, came);
    for (size_t k = 0; k < n; k++) {
        if ((changed & bits[k][0]) != 0u) {
            mt_touch(spot, bits[k][1]);
        }
    }
}

/* After a start the devices are not known at once. Until then none has left. */
static bool is_known(void) {
    return bridge_zones_check() != BRIDGE_NO_NETWORK;
}

/* A place is for `who` now. True if a part came or went. One that is not shown
 * keeps its endpoint, until it is seen again or its slot is another's. */
static bool place_update(unsigned spot, bool used, bool shown, uint16_t who) {
    struct mt_place *p   = &mt_places[spot - MT_ZONES_AT];
    bool             was = (p->who & MT_SHOWN) != 0u;
    if (p->endpoint != 0u && (!used || (p->who & ~MT_SHOWN) != who) && (shown || is_known())) {
        *p = (struct mt_place){0, 0};
        mt_group_spot_free(spot); /* what comes in its place is in no group */
        mt_keep_table();
    }
    if (!shown) {
        p->who &= (uint16_t)~MT_SHOWN;
        return was;
    }
    if (p->endpoint == 0u) {
        uint16_t e = mt_endpoint_new();
        if (e == 0u) { /* it is shown a little later */
            return was;
        }
        *p = (struct mt_place){e, who};
        mt_keep_table();
    }
    if ((p->who & MT_SHOWN) != 0u) {
        return false;
    }
    p->who |= MT_SHOWN;
    mt_touch(spot, MT_C_NEW);
    return true;
}

static uint16_t who_of(const struct bridge_zone *z) {
    return (uint16_t)(z->zone | (z->gen & 1u) << 8);
}

bool mt_zone_is_there(unsigned spot) {
    const struct bridge_zone *z = mt_zone_at(spot);
    return z->used && (mt_places[spot - MT_ZONES_AT].who & ~MT_SHOWN) == who_of(z);
}

static bool zone_poll(unsigned i, bool slow) {
    static const uint8_t      bits[][2] = {{BRIDGE_CHANGE_TEMP, MT_C_TEMP},
                                           {BRIDGE_CHANGE_HUMIDITY, MT_C_HUMIDITY},
                                           {BRIDGE_CHANGE_TARGET, MT_C_TARGET},
                                           {BRIDGE_CHANGE_MODE, MT_C_MODE},
                                           {BRIDGE_CHANGE_HEATING, MT_C_HEATING},
                                           {BRIDGE_CHANGE_REACH, MT_C_ABOUT}};
    const struct bridge_zone *z         = bridge_zone_slot_get(i);
    unsigned                  spot      = MT_ZONES_AT + i;
    bool                      shown     = z->used && bridge_zone_is_shown(i);
    uint8_t                   changed   = bridge_zone_changes_take(i);
    bool                      parts     = place_update(spot, z->used, shown, who_of(z));
    if (shown) {
        tell(spot, parts, changed, bits, sizeof bits / sizeof bits[0]);
        renamed(spot, sum(z->name));
        bool    edited = bridge_schedule_changes_take(z->zone); /* by an app or on the page */
        int16_t plan   = slow || parts || edited ? mt_planned(z) : mt_plans[i];
        if (edited || plan != mt_plans[i]) {
            mt_plans[i] = plan;
            mt_touch(spot, MT_C_PLAN);
        }
    }
    return parts;
}

/* Another device can get the slot of one that left. Its serial tells them
 * apart, and is not known at first. */
static bool device_poll(uint8_t dev, bool slow) {
    static const uint8_t        bits[][2] = {{BRIDGE_CHANGE_TEMP, MT_C_TEMP},
                                             {BRIDGE_CHANGE_HUMIDITY, MT_C_HUMIDITY},
                                             {BRIDGE_CHANGE_BATTERY, MT_C_BATTERY},
                                             {BRIDGE_CHANGE_REACH, MT_C_ABOUT}};
    const struct bridge_device *d         = bridge_device_get(dev);
    unsigned                    spot      = MT_DEVICES_AT + dev;
    struct mt_place            *p         = &mt_places[spot - MT_ZONES_AT];
    bool                        used      = bridge_device_is_present(dev);
    bool     shown = used && d->kind != BRIDGE_KIND_RECEIVER && bridge_device_is_shown(dev);
    bool     was   = (p->who & MT_SHOWN) != 0u;
    uint16_t who   = (uint16_t)(p->who & ~MT_SHOWN);
    if (shown && (slow || !was)) {
        char serial[BRIDGE_SERIAL_MAX];
        bool known = bridge_device_serial_get(dev, serial, sizeof serial);
        if (known && was && who == 0u) {
            p->who |= sum(serial) | 1u; /* the same one, which has now said it */
            mt_keep_table();
            mt_touch(spot, MT_C_ABOUT);
        }
        who = known ? (uint16_t)(sum(serial) | 1u) : 0u;
    }
    /* Hidden and without a serial, it could come back as another. */
    bool    parts   = place_update(spot, used && (shown || who != 0u), shown, who);
    uint8_t changed = bridge_device_changes_take(dev);
    if (shown) {
        tell(spot, parts, changed, bits, sizeof bits / sizeof bits[0]);
        if (slow || parts) {
            char     name[MT_NAME_MAX + 1u];
            uint16_t battery             = mt_battery_is_known(d) ? HAS_BATTERY : 0u;
            uint16_t had                 = names[spot - MT_ZONES_AT] & HAS_BATTERY;
            name[device_name(dev, name)] = '\0';
            if (battery != had) {
                names[spot - MT_ZONES_AT] ^= HAS_BATTERY;
                mt_touch(spot, MT_C_BATTERY);
            }
            renamed(spot, (uint16_t)(sum(name) | battery));
        }
    }
    return parts;
}

static bool water_poll(void) {
    static const uint8_t bits[][2] = {{BRIDGE_CHANGE_ON, MT_C_ON},
                                      {BRIDGE_CHANGE_TEMP, MT_C_TEMP},
                                      {BRIDGE_CHANGE_REACH, MT_C_ABOUT}};
    bool                 shown     = bridge_hot_water_get() != NULL;
    uint8_t              changed   = bridge_hot_water_changes_take();
    if (!shown && is_known()) {
        mt_water_gone(); /* while its part is there, as the end of a boost is told of */
    }
    bool parts = place_update(MT_WATER_AT, true, shown, 1);
    if (shown) {
        tell(MT_WATER_AT, parts, changed, bits, sizeof bits / sizeof bits[0]);
        renamed(MT_WATER_AT, sum(bridge_hot_water_name_get()));
        if (bridge_schedule_changes_take(0)) {
            mt_touch(MT_WATER_AT, MT_C_PLAN);
        }
        mt_water_poll();
    }
    return parts;
}

/* An app that connects before the devices are known would find them gone, and
 * forget what it had for them. A bridge that has no radio network never knows. */
#define KNOWN_MS 10000u
bool mt_home_is_ready(void) {
    static bool     ready, waits;
    static uint32_t until;
    if (!ready) {
        until = waits ? until : mt_now + KNOWN_MS;
        waits = true;
        ready = is_known() || matter_apps_count() == 0u || mt_due(until);
    }
    return ready;
}

void mt_home_poll(void) {
    static uint32_t slow_at;
    bool            slow = mt_due(slow_at), parts = false;
    if (slow) {
        slow_at = mt_now + 1000u;
    }
    for (unsigned i = 0; i < MT_ZONES; i++) {
        parts |= zone_poll(i, slow);
    }
    for (uint8_t i = 0; i < MT_DEVICES; i++) {
        parts |= device_poll(i, slow);
    }
    parts |= water_poll();
    if (parts) {
        mt_touch(0, MT_C_PARTS);
        mt_touch(1, MT_C_PARTS);
    }
    mt_week_poll();
    mt_event_poll();
}

/* --- Identify: nothing here has a way to show itself with ------------------------ */
const uint16_t mt_identify_a[2] = {0 | MT_WRITE(MT_OPERATE), 1};
const uint8_t  mt_identify_c[1] = {0};
enum mt_status mt_identify(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    (void)id;
    (void)i;
    mt_put_uint(a->w, tag, 0);
    return MT_S_OK;
}
enum mt_status mt_identify_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v) {
    (void)a;
    (void)id;
    return mt_is_uint(v, 0xFFFF) ? MT_S_OK : MT_S_WRONG_TYPE;
}
enum mt_status mt_identify_do(struct mt_command *c, uint8_t command) {
    struct mt_reader r;
    (void)command;
    return mt_field(c, 0, &r) && mt_is_uint(&r, 0xFFFF) ? MT_S_OK : MT_S_INVALID_COMMAND;
}

/* --- What it is ---------------------------------------------------------------- */
enum mt_status mt_about(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    bool    zone = a->spot < MT_DEVICES_AT, water = a->spot == MT_WATER_AT;
    uint8_t dev = (uint8_t)(a->spot - MT_DEVICES_AT);
    char    text[MT_NAME_MAX];
    _Static_assert(MT_NAME_MAX > 17u && MT_NAME_MAX > BRIDGE_SERIAL_MAX, "each fits");
    (void)i;
    switch (id) {
        case 3:
            mt_put_string(a->w,
                          tag,
                          zone    ? "Room"
                          : water ? "Hot water"
                                  : bridge_device_model_get(dev));
            break;
        case 5:
            if (zone || water) {
                const char *name = own_name(a->spot);
                mt_put_text(a->w, tag, name, cut(name, MT_NAME_MAX));
            } else {
                mt_put_text(a->w, tag, text, device_name(dev, text));
            }
            break;
        case 0xF: /* empty until the device has said it */
            (void)bridge_device_serial_get(dev, text, sizeof text);
            mt_put_string(a->w, tag, text);
            break;
        case 0x11: {
            /* The framework says when one is quiet. After a start nothing is known
             * of any for a while, which does not make them all go. */
            mt_put_bool(a->w, tag, is_reached(a->spot));
            break;
        }
        default:
            mt_unique(text, mt_endpoint_at(a->spot));
            mt_put_string(a->w, tag, text);
            break;
    }
    return MT_S_OK;
}

enum mt_status mt_about_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v) {
    const char *is = own_name(a->spot);
    char        name[MT_NAME_MAX + 1u];
    (void)id;
    if (v->type != MT_STRING) {
        return MT_S_WRONG_TYPE;
    }
    if (v->len > MT_NAME_MAX || memchr(v->data, 0, v->len) != NULL) {
        return MT_S_CONSTRAINT;
    }
    if (v->len == cut(is, MT_NAME_MAX) && memcmp(v->data, is, v->len) == 0) {
        return MT_S_OK; /* the end of a long name is not lost by writing back what was read */
    }
    if (!mt_keep_has_turn(a->session->app) || !mt_keep_names_have_turn()) {
        return MT_S_BUSY; /* the framework writes it to the flash as well */
    }
    memcpy(name, v->data, v->len);
    name[v->len] = '\0';
    switch (a->spot == MT_WATER_AT
                ? bridge_hot_water_name_set(name)
                : bridge_zone_name_set(bridge_zone_slot_get(a->spot - MT_ZONES_AT)->zone, name)) {
        case BRIDGE_OK:
            return MT_S_OK;
        case BRIDGE_INVALID:
            return MT_S_CONSTRAINT;
        default:
            return MT_S_FAILURE;
    }
}

/* --- Humidity, of a zone or a device -------------------------------------------- */
const uint16_t mt_humidity_a[3] = {0 | MT_TELLS(MT_C_HUMIDITY), 1, 2};
enum mt_status mt_humidity(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    bool     has;
    uint16_t p100;
    (void)i;
    if (a->spot < MT_DEVICES_AT) {
        const struct bridge_zone *z = bridge_zone_slot_get(a->spot - MT_ZONES_AT);
        has                         = (z->flags & BRIDGE_ZONE_HAS_HUMIDITY) != 0u;
        p100                        = z->humidity_p100;
    } else {
        const struct bridge_device *d = bridge_device_get((uint8_t)(a->spot - MT_DEVICES_AT));
        has                           = (d->flags & BRIDGE_DEVICE_HAS_HUMIDITY) != 0u;
        p100                          = d->humidity_p100;
    }
    if (id == 0u && !has) {
        mt_put_null(a->w, tag);
    } else {
        mt_put_uint(a->w, tag, id == 0u ? p100 : id == 1u ? 0u : 10000u);
    }
    return MT_S_OK;
}

/* The bridge's own has a list of parts that changes, by a number that means
 * something else here. */
const uint16_t mt_parts_a[4] = {0 | MT_IS_LIST, 1 | MT_IS_LIST, 2 | MT_IS_LIST, 3 | MT_IS_LIST};

const struct mt_cluster *mt_clusters_at(unsigned spot, unsigned *n) {
    if (mt_endpoint_at(spot) == MT_ANY_EP) {
        *n = 0;
        return NULL;
    }
    if (spot < MT_ZONES_AT) {
        *n = spot == 0u ? mt_root_n : mt_aggregator_n;
        return spot == 0u ? mt_root : mt_aggregator;
    }
    *n = spot < MT_DEVICES_AT ? mt_zone_n : spot < MT_WATER_AT ? mt_device_n : mt_water_n;
    return spot < MT_DEVICES_AT ? mt_zone : spot < MT_WATER_AT ? mt_device : mt_water;
}
