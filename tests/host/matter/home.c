#include "home.h"

#include "board_interface.h"
#include "bridge_apps.h"
#include "bridge_internal.h"
#include "coordinator/manual.h"
#include "coordinator/schedule.h"
#include "messaging/exchange.h"
#include "model/device.h"
#include "model/device_slot.h"
#include "model/zone.h"
#include "storage/kvs.h"
#include "storage/schedule_store.h"

#include <stdlib.h>
#include <string.h>

bool            home_refuse, home_unknown;
unsigned        home_sent;
static bool     present[BRIDGE_DEVICES_MAX];
static uint8_t  serials[BRIDGE_DEVICES_MAX][8];
static char     water_name[BRIDGE_ZONE_NAME_MAX] = "Hot water";
static uint8_t  tank = 0xFF; /* the device that switches the hot water */
static uint32_t seconds;     /* the home's own clock, for devices that are quiet */

/* --- What the framework's other parts do for the tables ------------------------ */
static const struct bridge_apps *protocol;
void                             bridge_apps_set(const struct bridge_apps *apps) {
    protocol = apps;
}
const struct bridge_apps *bridge_apps_get(void) {
    return protocol;
}
void device_slot_serial_get(uint8_t dev, uint8_t packed[8]) {
    memcpy(packed, serials[dev], 8);
}
void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]) {
    memcpy(serials[dev], packed, 8);
}
bool bridge_device_is_present(uint8_t dev) {
    return dev < BRIDGE_DEVICES_MAX && present[dev] && !home_unknown;
}

/* --- The schedules: the framework's own, on a flash of this file's --------------- */
/* What each zone's owner holds under a manual change, as exchange.h has it. */
static struct exchange_program held[BRIDGE_ZONE_NUMBER_MAX + 1u];
bool                           home_flash_broken;
unsigned                       home_flash_slow, home_flash_jobs;
static unsigned                waited;
static uint32_t                now_ms;

/* Only the first bytes of a unit are ever used. */
#define KEPT 320u
static uint8_t flash[BOARD_SCHEDULES_UNITS][KEPT];
void           board_flash_open(enum board_area a) {
    (void)a;
}
void board_flash_close(enum board_area a) {
    (void)a;
}
bool board_flash_read(enum board_area a, uint32_t off, uint8_t *dst, size_t n) {
    (void)a;
    for (size_t i = 0; i < n; i++) {
        uint32_t at = off % BOARD_FLASH_UNIT + (uint32_t)i;
        dst[i]      = at < KEPT ? flash[off / BOARD_FLASH_UNIT][at] : 0xFFu;
    }
    return !home_flash_broken;
}
bool board_flash_program(enum board_area a, uint32_t off, const uint8_t *src, size_t n) {
    (void)a;
    for (size_t i = 0; i < n && !home_flash_broken; i++) {
        uint32_t at = off % BOARD_FLASH_UNIT + (uint32_t)i;
        if (at < KEPT) {
            flash[off / BOARD_FLASH_UNIT][at] &= src[i];
        }
    }
    return !home_flash_broken;
}
bool board_flash_erase(enum board_area a, unsigned unit) {
    (void)a;
    if (!home_flash_broken) {
        memset(flash[unit], 0xFF, KEPT);
    }
    return !home_flash_broken;
}

/* The time zone, and the manual changes. */
static char    zone_rule[BRIDGE_TIME_ZONE_MAX];
static uint8_t changes[MANUAL_SAVE_MAX];
static size_t  changes_n;
bool bridge_kvs_get(uint8_t domain, uint8_t key, void *out, size_t cap, size_t *n, bool *found) {
    const void *from = key == MANUAL_KEY ? (const void *)changes : zone_rule;
    (void)domain;
    *n     = key == MANUAL_KEY ? changes_n : strlen(zone_rule);
    *found = *n != 0u && *n <= cap;
    memcpy(out, from, *found ? *n : 0u);
    return true;
}
bool bridge_kvs_set(uint8_t domain, uint8_t key, const void *value, size_t n, uint32_t now) {
    (void)domain;
    (void)now;
    if (key == MANUAL_KEY) {
        memcpy(changes, value, n);
        changes_n = n;
        return true;
    }
    memset(zone_rule, 0, sizeof zone_rule);
    memcpy(zone_rule, value, n);
    return true;
}
bool bridge_kvs_remove(uint8_t domain, uint8_t key, uint32_t now) {
    (void)domain;
    (void)now;
    changes_n = key == MANUAL_KEY ? 0u : changes_n;
    return true;
}

/* Written at once. */
uint32_t kvs_hurry(enum kvs_store s) {
    (void)s;
    return 0;
}
bool kvs_is_written(enum kvs_store s, uint32_t state) {
    (void)s;
    return state == 0u;
}

/* What became of the last command to the hot water, as bridge_command_state_get() has it, and what
 * its device is on, which a command that got lost does not change. */
static enum bridge_command_state sent_is;
static bool                      loses, tank_on, tank_manual, tank_timed;
static int16_t                   tank_c100;
static bool                      unsure; /* one was given up, and its device not heard since */
static uint32_t                  sent_ms;
#define GIVEN_UP_MS 230000u

bool exchange_program_get(uint8_t zone, struct exchange_program *p) {
    *p         = held[zone];
    p->settled = zone != 0u || (sent_is != BRIDGE_COMMAND_SENDING && !unsure);
    return (zone == 0u ? bridge_hot_water_get() != NULL : bridge_zone_get(zone) != NULL)
           && !home_unknown;
}

static bool program_set(uint8_t zone, bool on, int16_t c100, bool resume) {
    struct exchange_program *p = &held[zone];
    p->on                      = on;
    p->manual                  = p->manual && !resume;
    if (on) {
        p->c100_known = true;
        p->c100       = c100;
    }
    if (on && zone == 0u) {
        zone_hot_water_program_set(c100);
    }
    if (!p->manual && zone == 0u) {
        (void)zone_hot_water_set(on);
        if (on) {
            zone_hot_water_target_set(c100);
        }
    } else if (!p->manual) {
        (void)zone_mode_set(zone, on);
        if (on) {
            (void)zone_target_set(zone, c100);
        }
        (void)zone_follows_set(zone, true);
    }
    return true;
}
static void water_sent(void) {
    sent_is = loses ? BRIDGE_COMMAND_SENDING : BRIDGE_COMMAND_ARRIVED;
    sent_ms = now_ms;
    if (!loses) {
        tank_on     = bridge_hot_water_get()->on;
        tank_manual = held[0].manual;
        tank_timed  = held[0].timed;
        tank_c100   = tank_on ? bridge_hot_water_get()->target_c100 : tank_c100;
        unsure      = false;
    }
}
enum bridge_command_state bridge_command_state_get(uint8_t zone) {
    return zone == 0u ? sent_is : BRIDGE_COMMAND_NOT_KNOWN;
}
/* It says what it is on, as it was before a command that it never got. */
static void water_says(void) {
    if (sent_is == BRIDGE_COMMAND_GIVEN_UP) {
        const struct bridge_hot_water *h = bridge_hot_water_get();
        if (tank_on == h->on && tank_manual == held[0].manual
            && (!tank_on || h->max_c100 == 0 || h->target_c100 == tank_c100)) {
            sent_is = BRIDGE_COMMAND_ARRIVED;
        }
        held[0].manual      = tank_manual;
        held[0].timed       = tank_timed;
        held[0].manual_on   = tank_on;
        held[0].manual_c100 = tank_on && h->max_c100 != 0 ? tank_c100 : 0;
        unsure              = false;
        (void)zone_hot_water_set(tank_on);
        if (tank_on) {
            zone_hot_water_target_set(tank_c100);
        }
    }
}

/* What bridge/command.c has below it. */
uint32_t bridge_ms_get(void) {
    return now_ms;
}
void bridge_log(const char *fmt, ...) {
    (void)fmt;
}
uint32_t bridge_seconds_get(void) {
    return now_ms / 1000u;
}
bool exchange_program_set(uint8_t zone, bool on, int16_t c100, bool resume, uint32_t now_s) {
    (void)now_s;
    if (home_refuse || !program_set(zone, on, c100, resume)) {
        return false;
    }
    if (zone == 0u) {
        water_sent();
    }
    return true;
}

unsigned exchange_reports_get(void) {
    return 0;
}
static bool kept_back;
void        exchange_command_go(uint8_t zone, uint32_t now_s) {
    (void)now_s;
    if (zone == 0u && kept_back) {
        water_sent();
    }
    kept_back = kept_back && zone != 0u;
}
bool exchange_command_send(
    uint8_t zone, enum bridge_command what, int32_t value, unsigned how, uint32_t now_s) {
    const bool keep_back = (how & EXCHANGE_KEEP_BACK) != 0u;
    const struct bridge_hot_water *h = bridge_hot_water_get();
    const struct bridge_zone      *z = bridge_zone_get(zone);
    struct exchange_program       *p = &held[zone];
    (void)now_s;
    if (home_refuse) {
        return false;
    }
    home_sent++;
    p->manual      = true;
    p->timed       = (how & EXCHANGE_TIMED) != 0u;
    p->manual_on   = what == BRIDGE_COMMAND_TARGET || value != 0;
    p->manual_c100 = !p->manual_on || (zone == 0u && h->max_c100 == 0) ? 0
                     : what == BRIDGE_COMMAND_TARGET                   ? (int16_t)value
                     : zone == 0u                                      ? h->target_c100
                                                                       : z->target_c100;
    p->changes++;
    kept_back = zone == 0u ? keep_back : kept_back;
    if (zone == 0u && keep_back) {
        sent_is = BRIDGE_COMMAND_SENDING;
        sent_ms = now_ms;
    } else if (zone == 0u) {
        water_sent(); /* the model has it already (bridge_command_send()) */
    }
    return true;
}

/* As bridge_configure.c, which has the rest of the setting up with it. */
static enum bridge_rc rc_of(enum schedule_rc rc) {
    static const enum bridge_rc is[] = {
        [SCHEDULE_OK]           = BRIDGE_OK,
        [SCHEDULE_NO_ZONE]      = BRIDGE_NO_ZONE,
        [SCHEDULE_NO_SCHEDULE]  = BRIDGE_NO_SCHEDULE,
        [SCHEDULE_INVALID]      = BRIDGE_INVALID,
        [SCHEDULE_NO_TIME_ZONE] = BRIDGE_NO_TIME_ZONE,
        [SCHEDULE_BUSY]         = BRIDGE_BUSY,
        [SCHEDULE_NOT_KEPT]     = BRIDGE_NOT_KEPT,
        [SCHEDULE_NOT_SENT]     = BRIDGE_BUSY,
    };
    return is[rc];
}
enum bridge_rc bridge_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n) {
    return rc_of(schedule_set(zone, schedule, n));
}
enum bridge_rc bridge_schedule_get(uint8_t zone, uint8_t out[BRIDGE_SCHEDULE_MAX], size_t *n) {
    return rc_of(schedule_get(zone, out, n));
}
enum bridge_rc bridge_schedule_clear(uint8_t zone) {
    return rc_of(schedule_clear(zone));
}
bool bridge_manual_get(uint8_t zone, struct bridge_manual *m) {
    return manual_get(zone, m);
}

enum bridge_rc bridge_schedule_ends_get(uint8_t zone, uint32_t *ends) {
    return rc_of(schedule_ends_get(zone, ends));
}
unsigned bridge_schedule_count_get(void) {
    return schedule_counts().schedules;
}
bool bridge_schedule_changes_take(uint8_t zone) {
    return schedule_changes_take(zone);
}
/* The highest target over OpenTherm, 0 for a relay. */
static int16_t water_max;

enum bridge_rc bridge_schedule_now_get(uint8_t zone, struct bridge_schedule_now *s) {
    const struct exchange_program *p = &held[zone];
    *s                               = (struct bridge_schedule_now){.on         = p->on,
                                                                    .c100_known = p->c100_known,
                                                                    .c100       = p->c100,
                                                                    .manual     = p->manual,
                                                                    .due        = schedule_is_due(zone)};
    return home_unknown ? BRIDGE_NOT_KNOWN : BRIDGE_OK;
}

#define NOON 1767787200u /* a Wednesday, 7 January 2026 */
bool home_time_get(uint8_t *day, uint16_t *minute) {
    return schedule_local_get(NOON + now_ms / 1000u, day, minute);
}

void home_run(uint32_t now) {
    uint32_t utc = NOON + now / 1000u;
    now_ms       = now;
    if (sent_is == BRIDGE_COMMAND_SENDING && now - sent_ms >= GIVEN_UP_MS) {
        sent_is = BRIDGE_COMMAND_GIVEN_UP;
        unsure  = true;
    }
    schedule_poll(now, &utc);
    manual_poll(now, &utc);
    if (schedule_store_is_due() && waited++ >= home_flash_slow) {
        waited = 0;
        home_flash_jobs++;
        (void)schedule_store_run();
    }
}

/* Until the flash has nothing to do. */
static void home_wait(void) {
    unsigned slow   = home_flash_slow;
    home_flash_slow = 0;
    for (unsigned i = 0; i < 4u * BOARD_SCHEDULES_UNITS; i++) {
        home_run(now_ms);
    }
    home_flash_slow = slow;
}

/* The same target all week, which the zone follows; 0 for no schedule, OFF for one that has it off.
 */
#define OFF (-1)
static bool plan(uint8_t zone, int16_t c100) {
    uint8_t week[5] = {0x7F, 1};
    if (zone == 0u ? bridge_hot_water_get() == NULL : bridge_zone_get(zone) == NULL) {
        return false;
    }
    home_wait(); /* for what is being written, or the start */
    if (c100 == 0) {
        (void)schedule_clear(zone);
        home_wait();
        return zone == 0u || zone_follows_set(zone, false);
    }
    bridge_schedule_block_put(week + 2, 0, c100 == OFF ? 0u : (unsigned)c100 / 10u);
    held[zone].manual = held[zone].timed = false;
    bool ok           = schedule_set(zone, week, sizeof week) == SCHEDULE_OK;
    home_wait();
    return ok && program_set(zone, c100 != OFF, c100 == OFF ? 0 : c100, true);
}

enum bridge_rc bridge_zones_check(void) {
    return home_unknown ? BRIDGE_NO_NETWORK : BRIDGE_OK;
}

static bool name_is_right(const char *name) {
    return name[0] != '\0' && strlen(name) < BRIDGE_ZONE_NAME_MAX;
}

enum bridge_rc bridge_zone_name_set(uint8_t zone, const char *name) {
    if (!name_is_right(name)) {
        return BRIDGE_INVALID;
    }
    return bridge_zone_get(zone) != NULL && zone_add(zone, name) != NULL ? BRIDGE_OK
                                                                         : BRIDGE_NO_ZONE;
}

const char *bridge_hot_water_name_get(void) {
    return water_name;
}
enum bridge_rc bridge_hot_water_name_set(const char *name) {
    if (!name_is_right(name)) {
        return BRIDGE_INVALID;
    }
    strcpy(water_name, name);
    return BRIDGE_OK;
}

/* --- The home ------------------------------------------------------------------- */
void home_reset(void) {
    zone_reset();
    device_reset();
    memset(present, 0, sizeof present);
    memset(serials, 0, sizeof serials);
    strcpy(water_name, "Hot water");
    water_max   = 0;
    tank_c100   = 5500;
    tank        = 0xFF;
    seconds     = 0;
    home_refuse = home_unknown = false;
    home_sent                  = 0;
    sent_is                    = BRIDGE_COMMAND_NOT_KNOWN;
    loses = tank_on = tank_manual = tank_timed = unsure = false;
    memset(held, 0, sizeof held);
    changes_n = 0;
    memset(flash, 0xFF, sizeof flash);
    home_flash_broken = false;
    home_flash_slow = home_flash_jobs = waited = 0;
    now_ms                                     = 0;
    strcpy(zone_rule, "GMT0BST,M3.5.0/1,M10.5.0");
    schedule_store_boot(true);
    schedule_boot();
    manual_boot();
}

void home_restart(void) {
    schedule_store_boot(true);
    schedule_boot();
    manual_boot();
}

static bool is(const char **line, const char *word) {
    size_t n = strlen(word);
    if (strncmp(*line, word, n) != 0 || (*line)[n] != ' ') {
        return false;
    }
    *line += n + 1u;
    return true;
}

/* The device has left the home, and its slot can be another's. */
static bool leave(uint8_t dev) {
    present[dev] = false;
    memset(serials[dev], 0, sizeof serials[dev]);
    return device_clear(dev);
}

static bool put(uint8_t dev, uint8_t zone, enum bridge_device_kind kind) {
    present[dev] = true;
    return device_zone_set(dev, zone, kind);
}

/* Two hours go by in which all the others speak. */
static bool quiet(uint8_t dev) {
    for (unsigned k = 0; k < 2u; k++) {
        seconds += 7200;
        for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
            if (i != dev && bridge_device_get(i)->reach != BRIDGE_REACH_QUIET && present[i]) {
                device_heard(i, seconds);
            }
        }
        device_reach_update(seconds);
    }
    return bridge_device_get(dev)->reach == BRIDGE_REACH_QUIET;
}

static bool do_line(const char *line) {
    static const char *const words[] = {"zone",
                                        "gone",
                                        "leave",
                                        "temp",
                                        "humidity",
                                        "demand",
                                        "target",
                                        "plan",
                                        "valve",
                                        "wall",
                                        "sensor",
                                        "serial",
                                        "battery",
                                        "fault",
                                        "quiet",
                                        "heard",
                                        "loose",
                                        "tank"};
    enum { WORDS = sizeof words / sizeof words[0] };
    if (is(&line, "water")) {
        bool on = strcmp(line, "on") == 0;
        if (strcmp(line, "none") == 0) {
            zone_hot_water_remove();
            return true;
        }
        zone_hot_water_add();
        if (is(&line, "wired")) {
            water_max = strcmp(line, "71") == 0 ? BRIDGE_HOT_WATER_C100_MAX : 0;
            return true;
        }
        if (is(&line, "max")) { /* the boiler's own */
            water_max = (int16_t)strtol(line, NULL, 10);
            return true;
        }
        if (is(&line, "measures")) {
            int16_t c100 = (int16_t)strtol(line, NULL, 10);
            zone_hot_water_temp_set(c100 != 0, c100);
            return true;
        }
        if (is(&line, "at")) { /* someone turns it on at its device, at a temperature */
            tank_c100 = (int16_t)strtol(line, NULL, 10);
            zone_hot_water_target_set(tank_c100);
            on   = true;
            line = "on";
        }
        if (is(&line, "gets")) {
            loses = strcmp(line, "nothing") == 0;
            return true;
        }
        if (strcmp(line, "says") == 0) {
            water_says();
            return true;
        }
        if (is(&line, "seems")) {
            return zone_hot_water_set(strcmp(line, "on") == 0);
        }
        if (is(&line, "plan")) {
            return plan(0, strcmp(line, "off") == 0 ? OFF : (int16_t)strtol(line, NULL, 10));
        }
        if (tank_manual && on == tank_on
            && (sent_is == BRIDGE_COMMAND_SENDING || sent_is == BRIDGE_COMMAND_GIVEN_UP)) {
            water_says(); /* the framework takes that for what it was on before the command */
            return true;
        }
        held[0].manual      = true;
        held[0].timed       = false;
        held[0].manual_on   = on;
        held[0].manual_c100 = on && water_max != 0 ? bridge_hot_water_get()->target_c100 : 0;
        held[0].changes++;
        unsure      = false;
        sent_is     = BRIDGE_COMMAND_NOT_KNOWN;
        tank_on     = on;
        tank_manual = true;
        tank_timed  = false;
        return (on || strcmp(line, "off") == 0) && zone_hot_water_set(on);
    }
    if (is(&line, "clock")) { /* without a time zone no schedule can be set */
        memset(zone_rule, 0, sizeof zone_rule);
        if (strcmp(line, "none") != 0) {
            strcpy(zone_rule, "GMT0BST,M3.5.0/1,M10.5.0");
        }
        schedule_boot();
        home_wait();
        return true;
    }
    unsigned k = 0;
    while (k < WORDS && !is(&line, words[k])) {
        k++;
    }
    char   *rest;
    long    number = strtol(line, &rest, 10);
    uint8_t z      = (uint8_t)number;
    if (k == WORDS || number < 1 || number >= (long)BRIDGE_DEVICES_MAX) {
        return false;
    }
    rest += *rest == ' ';
    long    whole = strtol(rest, NULL, 10);
    int16_t v     = (int16_t)whole;
    switch (k) {
        case 0: /* its readings come from the device of the same number */
            return zone_add(z, rest) != NULL
                   && put(z,
                          z,
                          bridge_device_get(z)->kind != BRIDGE_KIND_NONE
                              ? (enum bridge_device_kind)bridge_device_get(z)->kind
                              : BRIDGE_KIND_RECEIVER)
                   && zone_measuring_set(z, z);
        case 1:
            for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
                if (present[i] && bridge_device_get(i)->zone == z) {
                    (void)leave(i);
                }
            }
            (void)schedule_clear(z);
            zone_remove(z);
            memset(&held[z], 0, sizeof held[z]);
            return true;
        case 2:
            return leave(z);
        case 3:
            return device_temp_set(z, v);
        case 4:
            return device_humidity_set(z, (uint16_t)v);
        case 5:
            return device_demand_set(z, (uint8_t)v);
        case 6:
            held[z].manual = held[z].manual_on = true;
            held[z].manual_c100                = v;
            held[z].changes++;
            return zone_target_set(z, v) && zone_follows_set(z, false);
        case 7:
            return plan(z, v);
        case 8:
            return put(z, (uint8_t)v, BRIDGE_KIND_VALVE);
        case 9:
            return put(z, (uint8_t)v, BRIDGE_KIND_WALL);
        case 10:
            return put(z, (uint8_t)v, BRIDGE_KIND_SENSOR);
        case 11:
            return device_serial_set(z, rest);
        case 12:
            return device_battery_set(z, (uint16_t)v, seconds);
        case 13:
            return device_fault_set(z, (uint32_t)whole << 11);
        case 14:
            return quiet(z);
        case 15:
            device_heard(z, seconds);
            return true;
        case 17: /* a receiver, in no zone */
            tank = z;
            return put(z, 0, BRIDGE_KIND_RECEIVER);
        default: /* in no zone, but still the home's */
            return device_zone_set(z, 0, (enum bridge_device_kind)bridge_device_get(z)->kind);
    }
}

bool home_do(const char *line) {
    bool ok = do_line(line);
    zone_hot_water_max_set(water_max);
    zone_hot_water_reach_update(tank); /* as the framework does at every pass */
    return ok;
}
