/* Host test for the config page (bridge/include/config_page.h): who gets in, what a request must
 * have, and the list of a made-up home. */
#include "bridge.h"
#include "bridge_apps.h"
#include "bridge_listener.h"
#include "bridge_manage.h"
#include "config/config_lock.h"
#include "config_page.h"

#include "test.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* --- The framework's side ------------------------------------------------------ */
static struct bridge_zone   zones[BRIDGE_ZONES_MAX];
static struct bridge_device devices[BRIDGE_DEVICES_MAX];
static bool                 present[BRIDGE_DEVICES_MAX];
static enum bridge_rc       controller_rc, wall_rc, hot_rc;
static uint8_t              controller, needs;
static bool                 told = true; /* the devices reported all */
static uint32_t             heard_ago = UINT32_MAX;

void board_random_get(uint8_t *out, size_t n) {
    static uint8_t x;
    for (size_t i = 0; i < n; i++) {
        out[i] = (uint8_t)(x + 13u * i);
    }
    x++;
}
static unsigned schedules;
static bool     has_rule, has_time, saved;
static uint32_t up_s = 90061;
static bool     takes_updates, on_trial;
static const char *bridge_serial = "";
static const char *rule = "";
void bridge_info_get(struct bridge_info *out) {
    *out = (struct bridge_info){.up_s = up_s, .server = "with no server", .takes_updates = takes_updates, .on_trial = on_trial};
    snprintf(out->serial, sizeof out->serial, "%s", bridge_serial);
    memcpy(out->build, "abc1234", sizeof out->build);
}
/* An update has a test of its own (test_page_update.c). */
uint32_t bridge_update_begin(uint32_t now_ms) {
    return 0;
}
bool bridge_update_is_held(uint32_t ticket) {
    return false;
}
bool bridge_update_block(uint32_t ticket, uint32_t now_ms, uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in) {
    return false;
}
bool bridge_update_result_take(uint32_t ticket, enum bridge_update_result *rc, char *why, size_t cap) {
    return false;
}
unsigned bridge_schedule_count_get(void) {
    return schedules;
}
enum bridge_rc bridge_time_zone_get(char out[BRIDGE_TIME_ZONE_MAX]) {
    strcpy(out, rule);
    return has_rule ? BRIDGE_OK : BRIDGE_NOT_KNOWN;
}
bool bridge_time_is_known(void) {
    return has_time;
}
bool bridge_time_local_get(uint32_t now_ms, uint8_t *day, uint16_t *minute) {
    *day    = 6;
    *minute = 1439;
    return has_rule && has_time;
}
/* The schedules: each zone's answers. */
static enum bridge_rc             has_schedule[BRIDGE_ZONE_NUMBER_MAX + 1], now_rc;
static struct bridge_schedule_now says_now;
static struct bridge_hot_water    water = {.used = true, .on = true};
static uint8_t                    week[BRIDGE_SCHEDULE_MAX];
static size_t                     week_n;
static unsigned                   week_reads;
enum bridge_rc                    bridge_schedule_ends_get(uint8_t zone, uint32_t *ends) {
    *ends = zone == 3 ? BRIDGE_ENDS_NEVER : zone == 4 ? 5400u : BRIDGE_ENDS_NEXT;
    return has_schedule[zone];
}
/* The manual change, if there is one, and the last command. */
static bool                      has_manual;
static struct bridge_manual      manual;
static enum bridge_command_state command;
bool                             bridge_manual_get(uint8_t zone, struct bridge_manual *m) {
    *m = manual;
    return has_manual;
}
enum bridge_command_state bridge_command_state_get(uint8_t zone) {
    return command;
}
enum bridge_rc bridge_schedule_now_get(uint8_t zone, struct bridge_schedule_now *s) {
    *s = says_now;
    return now_rc;
}
const struct bridge_hot_water *bridge_hot_water_get(void) {
    return &water;
}
bool bridge_device_has_tank(uint8_t dev) {
    return dev == 63;
}
enum bridge_rc bridge_schedule_get(uint8_t zone, uint8_t out[BRIDGE_SCHEDULE_MAX], size_t *n) {
    week_reads++;
    *n = has_schedule[zone] == BRIDGE_OK ? week_n : 0;
    memcpy(out, week, *n);
    return has_schedule[zone];
}
bool bridge_is_saved(void) {
    return saved;
}
enum bridge_rc bridge_zones_check(void) {
    return BRIDGE_OK;
}
const struct bridge_zone *bridge_zone_slot_get(size_t i) {
    return i < BRIDGE_ZONES_MAX ? &zones[i] : NULL;
}
const struct bridge_zone *bridge_zone_get(uint8_t zone) {
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (zone != 0 && zones[i].used && zones[i].zone == zone) {
            return &zones[i];
        }
    }
    return NULL;
}
enum bridge_rc bridge_zone_controller_get(uint8_t zone, uint8_t *dev) {
    *dev = controller;
    return controller_rc;
}
const struct bridge_device *bridge_device_get(uint8_t dev) {
    CHECK(dev < BRIDGE_DEVICES_MAX);
    return &devices[dev];
}
bool bridge_device_is_present(uint8_t dev) {
    return present[dev];
}
bool bridge_device_serial_get(uint8_t dev, char *buf, size_t n) {
    snprintf(buf, n, "XX%010u", dev);
    return told;
}
bool bridge_device_offset_get(uint8_t dev, int16_t *c100) {
    *c100 = -1000;
    return told;
}
bool bridge_device_heard_get(uint8_t dev, uint32_t *ago_s) {
    *ago_s = heard_ago;
    return told;
}
bool bridge_device_is_due(uint8_t dev) {
    return dev == 63u;
}
enum bridge_rc bridge_device_needs_get(uint8_t dev, uint8_t *n) {
    *n = needs;
    return BRIDGE_OK;
}
enum bridge_rc bridge_device_controls_get(uint8_t dev, bool *controls) {
    *controls = false;
    return wall_rc;
}
enum bridge_rc bridge_controller_interface_get(uint8_t dev, uint16_t *id) {
    *id = UINT16_MAX;
    return wall_rc;
}
enum bridge_rc bridge_controller_water_max_get(uint8_t dev, uint8_t *c) {
    *c = 75;
    return wall_rc;
}
enum bridge_rc bridge_hot_water_device_get(uint8_t *dev) {
    *dev = 63;
    return hot_rc;
}
enum bridge_rc bridge_hot_water_control_get(uint8_t *dev) {
    *dev = BRIDGE_DEVICE_NONE;
    return hot_rc;
}
const char *bridge_hot_water_name_get(void) {
    return "Hot water";
}

/* The changes: what the framework was asked for, and what it says. */
static char           made[600];
static enum bridge_rc says;
static enum bridge_rc made_is(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    const size_t n = strlen(made);
    vsnprintf(made + n, sizeof made - n, fmt, args);
    va_end(args);
    return says;
}
enum bridge_rc bridge_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n) {
    (void)made_is("schedule %u ", zone);
    for (size_t i = 0; i < n; i++) {
        (void)made_is("%02x", schedule[i]);
    }
    return says;
}
enum bridge_rc bridge_schedule_clear(uint8_t zone) {
    return made_is("clear %u", zone);
}
static const char *ends_text(uint32_t ends) {
    static char text[12];
    snprintf(text, sizeof text, "%lu", (unsigned long)ends);
    return ends == BRIDGE_ENDS_NEXT      ? "next"
           : ends == BRIDGE_ENDS_NEVER   ? "never"
           : ends == BRIDGE_ENDS_DEFAULT ? "default"
                                         : text;
}
enum bridge_rc bridge_schedule_ends_set(uint8_t zone, uint32_t ends) {
    return made_is("ends %u %s", zone, ends_text(ends));
}
enum bridge_rc bridge_time_zone_set(const char *text, uint32_t now_ms) {
    CHECK(now_ms != 0);
    return made_is("time zone %s", text);
}
bool bridge_command_send(uint8_t zone, enum bridge_command what, int32_t value) {
    CHECK(what == BRIDGE_COMMAND_RESUME);
    return made_is("follow %u", zone) == BRIDGE_OK;
}
bool bridge_command_ends_send(uint8_t             zone,
                              enum bridge_command what,
                              int32_t             value,
                              uint32_t            ends) {
    static const char *const WHAT[] = {
        [BRIDGE_COMMAND_TARGET]    = "target",
        [BRIDGE_COMMAND_MODE]      = "mode",
        [BRIDGE_COMMAND_HOT_WATER] = "water",
    };
    return made_is("%s %u %ld %s", WHAT[what], zone, (long)value, ends_text(ends)) == BRIDGE_OK;
}
static bool can_end;
bool        bridge_manual_end(uint8_t zone) {
    return can_end && made_is("end %u", zone) == BRIDGE_OK;
}
/* A made-up protocol with its apps. */
static bool              has_apps;
static uint32_t          window_s;
static const char       *code = "";
static struct bridge_app apps[BRIDGE_APPS_MAX];
static unsigned          apps_n;
static uint32_t          apps_window(char out[BRIDGE_APP_CODE_MAX]) {
    strcpy(out, code);
    return window_s;
}
static enum bridge_rc apps_open(void) {
    return made_is("app open");
}
static void apps_close(void) {
    (void)made_is("app close");
}
static bool apps_at(unsigned i, struct bridge_app *out) {
    *out = apps[i < BRIDGE_APPS_MAX ? i : 0];
    return i < apps_n;
}
static enum bridge_rc apps_remove(uint16_t id) {
    return made_is("app remove %u", id);
}
const struct bridge_apps *bridge_apps_get(void) {
    static const struct bridge_apps A = {"Matter", apps_window, apps_open, apps_close, apps_at, apps_remove};
    return has_apps ? &A : NULL;
}
/* A made-up listener, whose log is the letters by their place in it. */
static bool     has_listener, is_listening;
static uint64_t log_begin, log_end;
static bool     listener_is_on(void) {
    return is_listening;
}
static enum bridge_rc listener_set(bool on) {
    return made_is("listen %u", on);
}
static enum bridge_rc listener_forget(void) {
    return made_is("forget");
}
static bool has_heard;
static void listener_status(struct bridge_listener_status *s) {
    memset(s, 0xFF, sizeof *s); /* the longest numbers */
    s->key          = BRIDGE_LISTENER_KEY_WRAPPED;
    s->is_receiving = false;
    s->has_heard    = has_heard;
}
static void listener_range(bool all, uint64_t *from, uint64_t *to) {
    *from = all ? log_begin : log_end - 1000u;
    *to   = log_end;
}
static size_t listener_read(uint64_t *at, char *out, size_t cap) {
    size_t n = 0;
    *at      = *at < log_begin ? log_begin : *at;
    while (n < cap && *at < log_end) {
        out[n++] = (char)('a' + (*at)++ % 26u);
    }
    return n;
}
const struct bridge_listener *bridge_listener_get(void) {
    static const struct bridge_listener L = {listener_is_on, listener_set, listener_forget, listener_status, listener_range, listener_read};
    return has_listener ? &L : NULL;
}
enum bridge_rc bridge_zone_create(const char *name, uint8_t dev, uint8_t *zone) {
    *zone = 12;
    return made_is("create %s %u", name, dev);
}
enum bridge_rc bridge_zone_name_set(uint8_t zone, const char *name) {
    return made_is("name %u %s", zone, name);
}
enum bridge_rc bridge_hot_water_name_set(const char *name) {
    return made_is("hot name %s", name);
}
enum bridge_rc bridge_zone_measuring_set(uint8_t zone, uint8_t dev) {
    return made_is("measuring %u %u", zone, dev);
}
enum bridge_rc bridge_zone_controller_set(uint8_t zone, uint8_t dev) {
    return made_is("controller %u %u", zone, dev);
}
static uint16_t question;
uint16_t        bridge_controller_question_get(uint8_t *dev) {
    *dev = question != 0 ? 63 : BRIDGE_DEVICE_NONE;
    return question;
}
enum bridge_rc bridge_controller_question_answer(uint8_t dev, bool yes) {
    return made_is("question %u %d", dev, yes);
}
static enum bridge_wait waits;
static bool             is_unplaced, is_new;
enum bridge_wait        bridge_device_wait_get(uint8_t dev) {
    return waits;
}
bool bridge_device_is_unplaced(uint8_t dev) {
    return is_unplaced;
}
bool bridge_zone_is_new(uint8_t zone) {
    return is_new;
}
enum bridge_rc bridge_zone_new_clear(uint8_t zone) {
    return made_is("done %u", zone);
}
enum bridge_rc bridge_device_zone_set(uint8_t dev, uint8_t zone) {
    return made_is("zone %u %u", dev, zone);
}
enum bridge_rc bridge_device_offset_set(uint8_t dev, int16_t c100) {
    return made_is("offset %u %d", dev, c100);
}
enum bridge_rc bridge_device_remove(uint8_t dev) {
    return made_is("remove %u", dev);
}
enum bridge_rc bridge_device_controls_set(uint8_t dev, bool controls) {
    return made_is("controls %u %d", dev, controls);
}
enum bridge_rc bridge_controller_interface_set(uint8_t dev, uint16_t id) {
    return made_is("interface %u %u", dev, id);
}
enum bridge_rc bridge_controller_water_max_set(uint8_t dev, uint8_t c) {
    return made_is("water %u %u", dev, c);
}
enum bridge_rc bridge_hot_water_device_set(uint8_t dev) {
    return made_is("hot %u", dev);
}
enum bridge_rc bridge_hot_water_control_set(uint8_t dev) {
    return made_is("hot control %u", dev);
}

/* --- The lock --------------------------------------------------------------------- */
static uint32_t now = UINT32_MAX - 1000000u; /* the clock wraps in between */
static uint8_t  one[LOCK_KEY_LEN], two[LOCK_KEY_LEN];

static void pass(uint32_t ms) {
    for (; ms > 1000u; ms -= 1000u) {
        now += 1000u;
        config_lock_poll(now);
    }
    now += ms;
    config_lock_poll(now);
}

static void unlock(void) {
    pass(2u * LOCK_UNLOCKED_MS);
    CHECK_EQ(config_lock_ask(now, one), LOCK_WAITING);
    CHECK_EQ(config_lock_get(now, one), LOCK_WAITING);
    config_lock_press(now);
    CHECK_EQ(config_lock_get(now, one), LOCK_UNLOCKED);
}

static void test_lock(void) {
    static const uint8_t ZERO[LOCK_KEY_LEN];
    /* Locked at first, also for the key that nobody got. */
    CHECK_EQ(config_lock_get(now, ZERO), LOCK_LOCKED);
    config_lock_press(now); /* nobody waits */
    CHECK_EQ(config_lock_get(now, ZERO), LOCK_LOCKED);

    unlock();
    for (unsigned i = 0; i < LOCK_KEY_LEN; i++) { /* the whole key counts */
        memcpy(two, one, sizeof two);
        two[i] ^= 1u;
        CHECK_EQ(config_lock_get(now, two), LOCK_LOCKED);
        config_lock_close(now, two);
    }
    CHECK_EQ(config_lock_ask(now, two), LOCK_IN_USE);
    CHECK_EQ(config_lock_get(now, one), LOCK_UNLOCKED);
    config_lock_close(now, one);
    CHECK_EQ(config_lock_get(now, one), LOCK_LOCKED);
    CHECK_EQ(config_lock_get(now, ZERO), LOCK_LOCKED);
    CHECK_EQ(config_lock_ask(now, two), LOCK_WAITING); /* at once */
    CHECK(memcmp(one, two, sizeof one) != 0);
    config_lock_close(now, two); /* gave up, and cannot wait again at once */
    config_lock_press(now);
    CHECK_EQ(config_lock_get(now, two), LOCK_LOCKED);
    CHECK_EQ(config_lock_ask(now, two), LOCK_REST);
    pass(LOCK_REST_MS);
}

static void test_lock_ends(void) {
    /* 10 minutes without a change. */
    unlock();
    pass(LOCK_IDLE_MS - 1u);
    CHECK_EQ(config_lock_get(now, one), LOCK_UNLOCKED);
    config_lock_changed(now);
    pass(LOCK_IDLE_MS - 1u);
    CHECK_EQ(config_lock_get(now, one), LOCK_UNLOCKED);
    pass(1);
    CHECK_EQ(config_lock_get(now, one), LOCK_LOCKED);
    /* An hour, whatever is changed. */
    unlock();
    for (unsigned i = 0; i < 59u; i++) {
        pass(60000u);
        config_lock_changed(now);
        CHECK_EQ(config_lock_get(now, one), LOCK_UNLOCKED);
    }
    pass(60000u);
    CHECK_EQ(config_lock_get(now, one), LOCK_LOCKED);
}

/* No press meant for one browser lets another in. */
static void test_lock_rests(void) {
    pass(LOCK_REST_MS);
    /* Nobody pressed. */
    CHECK_EQ(config_lock_ask(now, one), LOCK_WAITING);
    pass(LOCK_WAIT_MS - 1u);
    CHECK_EQ(config_lock_get(now, one), LOCK_WAITING);
    pass(1);
    CHECK_EQ(config_lock_get(now, one), LOCK_LOCKED);
    CHECK_EQ(config_lock_ask(now, two), LOCK_REST);
    config_lock_press(now); /* too late */
    CHECK_EQ(config_lock_get(now, one), LOCK_LOCKED);
    pass(LOCK_REST_MS);

    /* A second one asks, and then asks again. */
    CHECK_EQ(config_lock_ask(now, one), LOCK_WAITING);
    CHECK_EQ(config_lock_ask(now, two), LOCK_CLASH);
    CHECK_EQ(config_lock_get(now, one), LOCK_CLASH);
    CHECK_EQ(config_lock_ask(now, two), LOCK_REST);
    CHECK(!config_lock_is_waiting());
    config_lock_press(now);
    CHECK_EQ(config_lock_get(now, one), LOCK_CLASH);
    config_lock_close(now, one); /* does not end the rest */
    CHECK_EQ(config_lock_ask(now, two), LOCK_REST);
    pass(LOCK_REST_MS - 1u);
    CHECK_EQ(config_lock_ask(now, two), LOCK_REST);
    pass(1);
    CHECK_EQ(config_lock_get(now, one), LOCK_LOCKED);
    CHECK_EQ(config_lock_ask(now, two), LOCK_WAITING);
    config_lock_close(now, two);
}

/* --- Requests ------------------------------------------------------------------------ */
static char answer[65536];
static size_t answer_n;
static unsigned longest_piece; /* piece after a header */

/* The pieces with their lengths become the body again. */
static bool keeps;
static void unchunk(void) {
    char *from = strstr(answer, "\r\n\r\n");
    CHECK(from != NULL);
    char    *to = from += 4;
    unsigned n;
    do {
        char *end;
        n = (unsigned)strtoul(from, &end, 16);
        CHECK(end == from + (n != 0 ? 3 : 1) && memcmp(end, "\r\n", 2) == 0 && memcmp(end + 2 + n, "\r\n", 2) == 0);
        memmove(to, end + 2, n);
        to += n;
        from = end + 4 + n;
    } while (n != 0);
    CHECK(*from == '\0');
    *to = '\0';
}

extern const char config_html[], config_html_end[];
/* Taken in one by one byte or whole, as `step`. */
static const char *ask_in(const char *text, size_t step) {
    struct config_page_request r = {0};
    const size_t              n = strlen(text);
    bool                      done = false;
    for (size_t i = 0; i < n; i += step) {
        CHECK(!done);
        done = config_page_input(&r, (const uint8_t *)text + i, n - i < step ? n - i : step);
    }
    CHECK(done && made[0] == '\0');
    /* A change is made when the answer is asked for. */
    unsigned at = 0;
    size_t   len = 0, k;
    char     piece[PAGE_OUT_MAX], again[PAGE_OUT_MAX];
    do {
        unsigned same = at;
        k             = config_page_next(&r, &same, again);
        CHECK_EQ(config_page_next(&r, &at, piece), k); /* what is sent again is the same */
        CHECK(same == at && k < sizeof piece - 1u && (k == 0 || memcmp(piece, again, k) == 0));
        memcpy(answer + len, piece, k);
        longest_piece = len != 0 && k > longest_piece ? (unsigned)k : longest_piece;
        len += k;
    } while (k != 0);
    answer[len] = '\0';
    answer_n    = len;
    CHECK_EQ(config_page_next(&r, &at, piece), 0);
    keeps = config_page_keeps(&r);
    CHECK((strstr(answer, "Transfer-Encoding: chunked\r\nKeep-Alive: timeout=4\r\n") != NULL) == keeps);
    CHECK((strstr(answer, "Connection: close\r\n") == NULL) == keeps);
    if (keeps) {
        unchunk();
        CHECK(config_page_input(&r, (const uint8_t *)"G", 1) && !config_page_keeps(&r)); /* too early */
    }
    return answer;
}
static const char *ask(const char *what, const char *host, const char *key) {
    char text[400];
    snprintf(text,
             sizeof text,
             "%s HTTP/1.1\r\nHost: %s\r\nUser-Agent: a browser with a very long name, longer than a "
             "line that is kept 0123456789\r\nX-Config-Key: %s\r\nAccept: */*\r\n\r\n",
             what,
             host,
             key);
    return ask_in(text, 1);
}
#define HOST "192.168.1.20"
static bool has(const char *s) {
    return strstr(answer, s) != NULL;
}
static void step(uint32_t ms) {
    for (; ms > 1000u; ms -= 1000u) {
        config_page_poll(now += 1000u);
    }
    config_page_poll(now += ms);
}
static void key_take(char key[33]) {
    const char *k = strstr(answer, "\"key\":\"");
    CHECK(k != NULL);
    memcpy(key, k + 7, 32);
    key[32] = '\0';
}

#define NOT_THERE "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
static void test_requests(void) {
    char key[33], other[33];
    step(LOCK_REST_MS);
    const char *page = strstr(ask_in("GET / HTTP/1.1\r\nHost: bridge.example\r\n\r\n", 9), "\r\n\r\n");
    CHECK(page != NULL && has("200 OK") && has("frame-ancestors 'none'") && has("Content-Encoding: gzip\r\n"));
    /* What it is once unpacked is test_config_api.sh's. */
    const size_t all = (size_t)(config_html_end - config_html);
    CHECK(all > 1000u && answer_n == (size_t)(page + 4 - answer) + all && memcmp(page + 4, config_html, all) == 0);
    CHECK(strcmp(ask_in("GET /setup HTTP/1.1\r\n\r\n", 100), NOT_THERE) == 0);
    CHECK(strcmp(ask_in("OPTIONS /api/home HTTP/1.1\r\n\r\n", 3), NOT_THERE) == 0);
    CHECK(strcmp(ask_in("GET /api/status?a HTTP/1.1\r\n\r\n", 3), NOT_THERE) == 0);

    /* Only by its own address, and with the header that no other website can send. */
    static const char *const HOSTS[] = {"evil.example", "192.168.1", "192.168.1.256", "1.2.3.4.5", "1.2.3.4.example",
                                        "", "1.2.3.4:80x", "1..2.3", "00001.2.3.4", "[::1]"};
    for (unsigned i = 0; i < sizeof HOSTS / sizeof HOSTS[0]; i++) {
        ask("POST /api/unlock", HOSTS[i], "none");
        CHECK(has("403") && !has("key"));
    }
    static const char *const BAD[] = {
        "POST /api/unlock HTTP/1.1\r\nHost: " HOST "\r\n\r\n",
        "POST /api/unlock HTTP/1.1\r\nX-Config-Key: none\r\n\r\n",
        "POST /api/unlock HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: \r\n\r\n",
        "POST /api/unlock HTTP/1.1\r\nHost: evil.example\r\nHost: " HOST "\r\nX-Config-Key: none\r\n\r\n",
        "POST /api/unlock HTTP/1.1\r\nHost: " HOST "\r\nHost: evil.example\r\nX-Config-Key: none\r\n\r\n",
        "GET /api/v1/zones HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: none\r\n\r\n",
        "GET /api/v1/zones HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: 00\r\n\r\n",
        "GET /api/v1/zones HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: 000000000000000000000000000000000\r\n\r\n",
    };
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        ask_in(BAD[i], 5);
        CHECK(has("403") && !has("state"));
    }

    /* A press from before it asked does not count. */
    config_page_press();
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("200 OK") && has("{\"state\":\"waiting\",\"key\":\""));
    key_take(key);
    step(10);
    ask("GET /api/unlock", HOST ":80", key);
    CHECK(has("200 OK") && has("{\"state\":\"waiting\"}"));
    ask("GET /api/v1/zones", HOST, key);
    CHECK(has("403") && has("waiting") && !has("zones"));
    /* The light, two flashes in 2 s. */
    unsigned lit = 0, starts = 0;
    CHECK(config_page_is_waiting());
    for (uint32_t t = 0; t < 2000u; t++) {
        lit += config_page_light_is_on(t);
        starts += config_page_light_is_on(t) && !config_page_light_is_on(t + 1999u);
    }
    CHECK(lit == 400u && starts == 2u);

    config_page_press();
    step(10);
    CHECK(!config_page_light_is_on(0));
    CHECK(!config_page_is_waiting());
    ask("GET /api/unlock", HOST, key);
    CHECK(has("{\"state\":\"unlocked\"}"));
    ask("GET /api/v1/zones", HOST, key);
    CHECK(has("200 OK") && has("zones"));
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("409") && has("in_use") && !has("key"));
    memcpy(other, key, sizeof other);
    other[31] = other[31] == '0' ? '1' : '0';
    ask("GET /api/v1/zones", HOST, other);
    CHECK(has("403") && has("locked") && !has("zones"));
    ask("POST /api/lock", HOST, other);
    CHECK(has("200 OK"));
    ask("GET /api/v1/zones", HOST, key);
    CHECK(has("zones")); /* another's word does not lock it */
    ask("POST /api/lock", HOST, key);
    CHECK(has("200 OK") && has("{\"state\":\"locked\"}"));
    ask("GET /api/v1/zones", HOST, key);
    CHECK(has("403") && !has("zones"));

    ask("POST /api/unlock", HOST, "none");
    key_take(key);
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("409") && has("clash") && !has("key"));
    CHECK(!config_page_light_is_on(0));
    CHECK(!config_page_is_waiting());
    ask("GET /api/unlock", HOST, key);
    CHECK(has("clash"));
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("409") && has("rest"));
    step(LOCK_REST_MS);
}

/* JSON as far as brackets, quotes and commas tell. */
static void json_check(const char *s) {
    char open[16];
    unsigned depth = 0;
    char     last  = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '"') {
            for (p++; *p != '"'; p++) {
                CHECK((unsigned char)*p >= 0x20u);
                p += *p == '\\';
            }
        } else if (*p == '{' || *p == '[') {
            CHECK(depth < sizeof open);
            open[depth++] = *p;
        } else if (*p == '}' || *p == ']') {
            CHECK(depth != 0 && last != ',' && open[--depth] == (*p == '}' ? '{' : '['));
        } else if (*p == ',') {
            CHECK(last != ',' && last != '[' && last != '{');
        }
        last = *p != '\n' ? *p : last;
    }
    CHECK(depth == 0 && last == '}');
}

/* How the bridge is doing, for anyone: no key, and no device's serial or zone's name. */
static const char *status(void) {
    const char *s = strstr(ask_in("GET /api/status HTTP/1.1\r\n\r\n", 5), "\r\n\r\n");
    CHECK(s != NULL && has("200 OK"));
    return s != NULL ? s + 4 : "";
}
static void test_status(void) {
    memset(present, 0, sizeof present);
    needs = 0;
    CHECK(strcmp(status(), "{\"firmware\":\"abc1234\",\"up_s\":90061,\"devices\":0,\"incomplete\":0,"
                           "\"due\":0,\"schedules\":\"none\",\"saved\":false}\n") == 0);
    takes_updates = true;
    CHECK(strstr(status(), "\"saved\":false,\"updates\":true}") != NULL);
    takes_updates = false;
    on_trial      = true;
    CHECK(strstr(status(), "\"saved\":false,\"trial\":true}") != NULL);
    on_trial = false;
    /* In a zone, a receiver, in no zone, and one that has a change to read. */
    present[5] = present[6] = present[7] = present[63] = true;
    zones[2] = (struct bridge_zone){.used = true, .zone = 3};
    zones[4] = (struct bridge_zone){.used = true, .zone = 9};
    devices[5]  = (struct bridge_device){.zone = 3, .kind = BRIDGE_KIND_VALVE};
    devices[6]  = (struct bridge_device){.kind = BRIDGE_KIND_RECEIVER};
    devices[7]  = (struct bridge_device){.kind = BRIDGE_KIND_VALVE};
    devices[63] = (struct bridge_device){.zone = 9, .kind = BRIDGE_KIND_WALL};
    saved = has_rule = true;
    schedules        = 2;
    CHECK(strstr(status(), "\"devices\":4,\"incomplete\":1,\"due\":1,\"schedules\":\"no_time\",\"saved\":true}"));
    has_rule = false;
    CHECK(strstr(status(), "\"no_time_zone\""));
    has_rule = has_time = true;
    needs               = BRIDGE_DEVICE_NEEDS_REPORTS;
    CHECK(strstr(status(), "\"incomplete\":4,\"due\":1,\"schedules\":\"running\""));
}

/* The listener's part: open to anyone, but only while it listens and by an address. */
static const char *body(void) {
    return strstr(answer, "\r\n\r\n") + 4;
}
/* Which connections stay open: only for what the page itself reads. */
static void test_keeps(void) {
#define GETS "GET /api/status HTTP/1.1\r\n"
#define OURS "Host: " HOST "\r\nX-Config-Key: none\r\n"
    static const struct {
        const char *text;
        bool        keeps;
    } ALL[] = {
        {GETS OURS "\r\n", true},
        {GETS OURS "Connection: keep-alive\r\n\r\n", true},
        {GETS OURS "Connection: close\r\n\r\n", false},
        {GETS OURS "connection: Close\r\n\r\n", false},
        {"GET /api/status HTTP/1.0\r\n" OURS "\r\n", false},
        {"GET /api/status \r\n" OURS "\r\n", false},
        {GETS "Host: " HOST "\r\n\r\n", false}, /* from another website */
        {GETS "Host: evil.example\r\nX-Config-Key: none\r\n\r\n", false},
        {GETS OURS "X-Config-Key: none\r\n\r\n", false},
        {GETS OURS "Transfer-Encoding: chunked\r\n\r\n", false},
        {GETS OURS "Content-Length: 0\r\n\r\n", false},
        {GETS OURS "Content-Length: 4\r\n\r\nGET ", false},
        {GETS OURS "Content-Length: 9999\r\n\r\n", false},
        {"GET / HTTP/1.1\r\n" OURS "\r\n", false},
        {"GET /other HTTP/1.1\r\n" OURS "\r\n", false},
        {"POST /api/lock HTTP/1.1\r\n" OURS "\r\n", false},
        {"POST /api/unlock HTTP/1.1\r\n" OURS "\r\n", false},
    };
    for (unsigned i = 0; i < sizeof ALL / sizeof ALL[0]; i++) {
        ask_in(ALL[i].text, 1);
        CHECK_EQ(keeps, ALL[i].keeps);
        ask_in(ALL[i].text, strlen(ALL[i].text));
        CHECK_EQ(keeps, ALL[i].keeps);
    }
    /* A second request in the first one's body, or right behind it, is never answered. */
    static const char *const TWO[] = {
        GETS OURS "\r\n" GETS OURS "\r\n",
        "POST /other HTTP/1.1\r\nHost: " HOST "\r\n\r\nPOST /api/unlock HTTP/1.1\r\n" OURS "\r\n",
    };
    for (unsigned i = 0; i < 2u; i++) {
        struct config_page_request r = {0};
        unsigned                   at = 0, heads = 0;
        char                       piece[PAGE_OUT_MAX];
        size_t                     n;
        CHECK(config_page_input(&r, (const uint8_t *)TWO[i], strlen(TWO[i])));
        while ((n = config_page_next(&r, &at, piece)) != 0) {
            if (n > 8u && memcmp(piece, "HTTP/1.1", 8) == 0) {
                heads++;
                CHECK(strstr(piece, "Connection: close\r\n") != NULL);
            }
        }
        CHECK(heads == 1u && !config_page_keeps(&r));
    }
    step(2u * LOCK_UNLOCKED_MS); /* nobody waits any more */
}

static void test_listener(void) {
    static const char *const OPEN[] = {"GET /api/listener", "GET /api/log", "GET /api/log/0"};
    log_begin = 1ull << 40, log_end = log_begin + 20000u;
    for (unsigned on = 0; on < 2u; on++) {
        has_listener = on != 0; /* none, and one that is off */
        for (unsigned i = 0; i < 3u; i++) {
            CHECK(strcmp(ask(OPEN[i], HOST, "none"), NOT_THERE) == 0);
        }
        CHECK((strstr(status(), "\"listening\":false}") != NULL) == has_listener);
    }
    is_listening = true;
    CHECK(strstr(status(), "\"listening\":true}"));
    for (unsigned i = 0; i < 3u; i++) {
        ask(OPEN[i], "evil.example", "none");
        CHECK(has("403") && strlen(body()) == 0);
    }
    ask(OPEN[0], HOST, "none");
    CHECK(has("200 OK") && has("{\"key\":\"wrapped\",\"receiving\":false,\"messages\":4294967295,") && has("\"lost\":4294967295}\n"));
    has_heard = true;
    ask(OPEN[0], HOST, "none");
    CHECK(has("\"lost\":4294967295,\"heard_s\":4294967295}\n"));
    has_heard = false;
    ask(OPEN[1], HOST, "none");
    CHECK(has("200 OK") && has("text/plain") && has("nosniff"));
    CHECK(has("X-Log-At: 1099511646776\r\n"));
    CHECK_EQ(strlen(body()), 1000);
    CHECK_EQ(body()[0], 'a' + (int)((log_end - 1000u) % 26u));
    ask(OPEN[2], HOST, "none");
    CHECK(has("X-Log-At: 1099511627776\r\n") && strlen(body()) == 20000u);
    for (unsigned i = 0; i < 20000u; i++) {
        CHECK(body()[i] == 'a' + (int)((log_begin + i) % 26u));
    }
    /* From a place on, at the end nothing, and all of it from one that is not there. */
    ask("GET /api/log/1099511647000", HOST, "none");
    CHECK(has("X-Log-At: 1099511647000\r\n") && strlen(body()) == 776u);
    ask("GET /api/log/1099511647776", HOST, "none");
    CHECK(has("X-Log-At: 1099511647776\r\n") && strlen(body()) == 0);
    ask("GET /api/log/1099511647777", HOST, "none");
    CHECK(has("X-Log-At: 1099511627776\r\n") && strlen(body()) == 20000u);
    static const char *const BAD[] = {"GET /api/log/", "GET /api/log/x", "GET /api/log/1x", "GET /api/log/1234567890123456789", "GET /log.txt"};
    for (unsigned i = 0; i < 5u; i++) {
        CHECK(strcmp(ask(BAD[i], HOST, "none"), NOT_THERE) == 0);
    }
    /* While it is sent lines come, and it ends all the same. If those that are next go, it ends there. */
    struct config_page_request r  = {0};
    unsigned                   at = 0;
    char                       piece[PAGE_PIECE_MAX];
    static const char          GET[] = "GET /api/log/0 HTTP/1.1\r\nHost: " HOST "\r\n\r\n";
    const uint64_t             end   = log_end;
    uint64_t                   next  = log_begin;
    size_t                     n;
    CHECK(config_page_input(&r, (const uint8_t *)GET, sizeof GET - 1u));
    CHECK(config_page_next(&r, &at, piece) != 0);
    while ((n = config_page_next(&r, &at, piece)) != 0) {
        for (size_t i = 0; i < n; i++) {
            CHECK(piece[i] == 'a' + (int)(next++ % 26u));
        }
        log_begin += 200u, log_end += 500u;
    }
    CHECK_EQ(next, end);
    memset(&r, 0, sizeof r);
    at   = 0;
    next = log_begin;
    CHECK(config_page_input(&r, (const uint8_t *)GET, sizeof GET - 1u));
    CHECK(config_page_next(&r, &at, piece) != 0);
    while ((n = config_page_next(&r, &at, piece)) != 0) {
        next += n;
        log_begin += 500u, log_end += 500u;
    }
    CHECK(next > log_begin - 1000u && next < log_begin);
    has_listener = is_listening = false;
}

#include "test_config_api.c"
#include "test_config_edit.c"

int main(void) {
    test_lock();
    test_lock_ends();
    test_lock_rests();
    test_requests();
    test_status();
    test_keeps();
    test_listener();
    test_api();
    test_edit();
    return TEST_REPORT("test_config_page");
}
