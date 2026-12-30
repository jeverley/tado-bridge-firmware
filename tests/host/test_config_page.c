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
static const char *bridge_serial = "";
static const char *rule = "";
void bridge_info_get(struct bridge_info *out) {
    *out = (struct bridge_info){.up_s = up_s, .server = "with no server"};
    snprintf(out->serial, sizeof out->serial, "%s", bridge_serial);
    memcpy(out->build, "abc1234", sizeof out->build);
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
enum bridge_rc bridge_schedule_until_changed_get(uint8_t zone, bool *on) {
    *on = zone == 3;
    return has_schedule[zone];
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
enum bridge_rc bridge_schedule_until_changed_set(uint8_t zone, bool on) {
    return made_is("until %u %d", zone, on);
}
enum bridge_rc bridge_time_zone_set(const char *text, uint32_t now_ms) {
    CHECK(now_ms != 0);
    return made_is("time zone %s", text);
}
bool bridge_command_send(uint8_t zone, enum bridge_command what, int32_t value) {
    CHECK(what == BRIDGE_COMMAND_RESUME);
    return made_is("follow %u", zone) == BRIDGE_OK;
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
    CHECK(strcmp(ask_in("GET /api/home?a HTTP/1.1\r\n\r\n", 3), NOT_THERE) == 0);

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
        "GET /api/home HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: none\r\n\r\n",
        "GET /api/home HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: 00\r\n\r\n",
        "GET /api/home HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: 000000000000000000000000000000000\r\n\r\n",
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
    ask("GET /api/home", HOST, key);
    CHECK(has("403") && has("waiting") && !has("zones"));
    /* The light, two flashes in 2 s. */
    unsigned lit = 0, starts = 0;
    for (uint32_t t = 0; t < 2000u; t++) {
        lit += config_page_light_is_on(t);
        starts += config_page_light_is_on(t) && !config_page_light_is_on(t + 1999u);
    }
    CHECK(lit == 400u && starts == 2u);

    config_page_press();
    step(10);
    CHECK(!config_page_light_is_on(0));
    ask("GET /api/unlock", HOST, key);
    CHECK(has("{\"state\":\"unlocked\"}"));
    ask("GET /api/home", HOST, key);
    CHECK(has("200 OK") && has("zones"));
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("409") && has("in_use") && !has("key"));
    memcpy(other, key, sizeof other);
    other[31] = other[31] == '0' ? '1' : '0';
    ask("GET /api/home", HOST, other);
    CHECK(has("403") && has("locked") && !has("zones"));
    ask("POST /api/lock", HOST, other);
    CHECK(has("200 OK"));
    ask("GET /api/home", HOST, key);
    CHECK(has("zones")); /* another's word does not lock it */
    ask("POST /api/lock", HOST, key);
    CHECK(has("200 OK") && has("{\"state\":\"locked\"}"));
    ask("GET /api/home", HOST, key);
    CHECK(has("403") && !has("zones"));

    ask("POST /api/unlock", HOST, "none");
    key_take(key);
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("409") && has("clash") && !has("key"));
    CHECK(!config_page_light_is_on(0));
    ask("GET /api/unlock", HOST, key);
    CHECK(has("clash"));
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("409") && has("rest"));
    step(LOCK_REST_MS);
}

/* --- The home ---------------------------------------------------------------------------- */
/* An answer's text, once checked to be JSON as far as brackets, quotes and commas tell. */
static const char *json(const char *what) {
    char key[33];
    ask("POST /api/unlock", HOST, "none");
    key_take(key);
    ask(what, HOST, key);
    CHECK(has("403") && has("waiting")); /* not before the press */
    config_page_press();
    step(10);
    ask(what, HOST, key);
    const char *s = strstr(answer, "\r\n\r\n");
    CHECK(s != NULL);
    s += 4;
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
    static char keep[65536];
    strcpy(keep, s);
    ask("POST /api/lock", HOST, key);
    return keep;
}

static const char *home(void) {
    return json("GET /api/home");
}

static void test_home(void) {
    hot_rc = BRIDGE_NOT_KNOWN;
    CHECK(
        strcmp(
            home(),
            "{\"ready\":true,\"access\":null,\"zones\":[],\"devices\":[],\"hot_water\":{\"name\":\"Hot water\"}}\n")
        == 0);
    hot_rc   = BRIDGE_OK;
    zones[2] = (struct bridge_zone){.used = true, .zone = 3, .measuring = 5, .name = "Lou\"n\\ge\n\x7F"};
    zones[4] = (struct bridge_zone){.used = true, .zone = 9, .measuring = BRIDGE_DEVICE_NONE, .name = "B\xC3\xBCro"};
    controller = 6;
    present[5] = present[6] = true;
    devices[5] = (struct bridge_device){.zone = 3, .kind = BRIDGE_KIND_VALVE, .flags = BRIDGE_DEVICE_LOW,
                                        .reach = BRIDGE_REACH_QUIET};
    devices[6] = (struct bridge_device){.kind = BRIDGE_KIND_RECEIVER};
    const char *s = home();
    CHECK(strstr(s, "[{\"id\":3,\"name\":\"Lou\\\"n\\\\ge  \",\"measuring\":5,\"controller\":6},"
                    "{\"id\":9,\"name\":\"B\xC3\xBCro\",\"measuring\":null,\"controller\":6}]") != NULL);
    CHECK(
        strstr(
            s,
            "[{\"id\":5,\"kind\":\"valve\",\"serial\":\"XX0000000005\",\"zone\":3,\"offset\":-1000,"
            "\"heard_s\":4294967295,\"quiet\":true,\"low\":true,\"due\":false,\"needs\":[]},")
        != NULL);
    CHECK(strstr(s, "{\"id\":6,\"kind\":\"receiver\",\"serial\":\"XX0000000006\",\"offset\":-1000,"
                    "\"heard_s\":4294967295,\"quiet\":false,\"low\":false,\"due\":false,\"needs\":[],\"controls\":false,"
                    "\"interface\":65535,\"water_max\":75}]") != NULL);
    CHECK(strstr(s, "\"hot_water\":{\"name\":\"Hot water\",\"device\":63,\"control\":null}}") != NULL);
    water.max_c100 = 6000;
    CHECK(strstr(home(), "\"device\":63,\"max\":6000,\"tank\":true,\"control\":null}}") != NULL);
    water.max_c100 = 0;

    /* What is not known is left out, or says so. */
    told          = false;
    wall_rc       = BRIDGE_NOT_KNOWN;
    controller_rc = BRIDGE_CONTROLLER_NOT_KNOWN;
    needs         = BRIDGE_DEVICE_NEEDS_INTERFACE | BRIDGE_DEVICE_NEEDS_REPORTS;
    s             = home();
    CHECK(strstr(s, "\"controller\":\"unknown\"") != NULL);
    CHECK(strstr(s, "{\"id\":6,\"kind\":\"receiver\",\"quiet\":false,\"low\":false,\"due\":false,"
                    "\"needs\":[\"interface\",\"reports\"]}]") != NULL);
    controller_rc = BRIDGE_CONTROLLER_NOT_READY;
    CHECK(strstr(home(), "\"controller\":\"lost\"") != NULL);
}

/* The zones that call no Zone Controller, and one that came since: only for the owner. */
static void test_question(void) {
    struct bridge_zone was[BRIDGE_ZONES_MAX];
    memcpy(was, zones, sizeof was);
    CHECK(strstr(home(), "question") == NULL);
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        zones[i].used = true;
        zones[i].zone = (uint8_t)(100u + i);
    }
    question = 0x0005;
    CHECK(strstr(home(), "},\"question\":{\"device\":63,\"zones\":[100,102]}}\n") != NULL);
    has_apps = true;
    CHECK(strstr(home(), "]},\"question\":{\"device\":63,\"zones\":[100,102]}}\n") != NULL);
    has_apps = false;
    question = 0xFFFF; /* the longest there can be */
    CHECK(strstr(home(), ",114,115]}}\n") != NULL);
    ask("GET /api/home", HOST, "none");
    CHECK(has("403") && !has("question"));
    ask_in("GET /api/status HTTP/1.1\r\n\r\n", 5);
    CHECK(has("200 OK") && !has("question"));
    question = 0;
    memcpy(zones, was, sizeof was);
}

/* A device that waits for its zone, and a zone that is new. */
static void test_new_zones(void) {
    static const struct {
        enum bridge_wait why;
        const char      *text;
    } WAITS[] = {
        {BRIDGE_WAIT_NOT_KNOWN, "],\"wait\":\"kind\""},
        {BRIDGE_WAIT_CONTROLLER_FULL, "],\"wait\":\"controller_full\""},
        {BRIDGE_WAIT_CONTROLLERS, "],\"wait\":\"controllers\""},
        {BRIDGE_WAIT_NO_ZONE, "],\"wait\":\"no_zone\""},
        {BRIDGE_WAIT_HOME_NOT_KNOWN, "],\"wait\":\"home\""},
    };
    const char *s = home();
    CHECK(strstr(s, "\"wait\"") == NULL && strstr(s, "unplaced") == NULL && strstr(s, "\"new\"") == NULL);
    for (unsigned i = 0; i < sizeof WAITS / sizeof WAITS[0]; i++) {
        waits = WAITS[i].why;
        CHECK(strstr(home(), WAITS[i].text) != NULL);
    }
    waits       = BRIDGE_WAIT_NONE;
    is_unplaced = is_new = true;
    CHECK(strstr(home(), "],\"unplaced\":true") != NULL);
    CHECK(strstr(home(), ",\"new\":true}") != NULL);
    is_unplaced = is_new = false;
}

/* A protocol's apps, only if it has any, and never in what anyone may read. */
static void test_apps(void) {
    CHECK(strstr(home(), "apps") == NULL);
    has_apps = true;
    CHECK(strstr(home(), "},\"apps\":{\"name\":\"Matter\",\"list\":[]}}\n") != NULL);
    window_s = 899; /* open, and its code is being made */
    CHECK(strstr(home(), "\"name\":\"Matter\",\"open_s\":899,\"code\":\"\",\"list\":[]") != NULL);
    code    = "1234-567-8901";
    apps_n  = 2;
    apps[0] = (struct bridge_app){1, "Kit\"chen\n"};
    apps[1] = (struct bridge_app){65535, ""};
    CHECK(strstr(home(), "\"code\":\"1234-567-8901\",\"list\":[{\"id\":1,\"name\":\"Kit\\\"chen \"},"
                         "{\"id\":65535,\"name\":\"\"}]}}\n") != NULL);
    ask("GET /api/home", HOST, "none");
    CHECK(has("403") && !has("1234") && !has("Matter"));
    ask_in("GET /api/status HTTP/1.1\r\n\r\n", 5);
    CHECK(has("200 OK") && !has("1234-") && !has("\"app") && !has("Matter"));
    /* As many as there can be, with the longest names. */
    apps_n = BRIDGE_APPS_MAX;
    for (unsigned i = 0; i < BRIDGE_APPS_MAX; i++) {
        apps[i].id = (uint16_t)(65520u + i);
        memset(apps[i].name, '"', BRIDGE_APP_NAME_MAX - 1u);
    }
    const char *s = home();
    CHECK(strstr(s, "{\"id\":65520,") != NULL && strstr(s, "{\"id\":65535,") != NULL);
    has_apps = false;
    window_s = 0;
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
    /* In a zone, a receiver, in no zone, and one that has a change to read. */
    present[5] = present[6] = present[7] = present[63] = true;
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

/* A full home with the longest of everything: no piece is cut short, which ask_in() checks. */
static void test_full(void) {
    told          = true;
    wall_rc       = BRIDGE_OK;
    controller_rc = BRIDGE_OK;
    controller    = 63;
    needs         = 0x7Fu;
    waits         = BRIDGE_WAIT_CONTROLLER_FULL;
    is_unplaced = is_new = true;
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        zones[i] = (struct bridge_zone){.used = true, .zone = BRIDGE_ZONE_NUMBER_MAX, .measuring = 63};
        memset(zones[i].name, '"', BRIDGE_ZONE_NAME_MAX - 1u);
    }
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        present[i] = true;
        devices[i] = (struct bridge_device){.zone = BRIDGE_ZONE_NUMBER_MAX, .kind = BRIDGE_KIND_RECEIVER};
    }
    const char *s = home();
    unsigned    n = 0;
    for (const char *p = s; (p = strstr(p, "\"water_max\":75}")) != NULL; p++) {
        n++;
    }
    CHECK_EQ(n, BRIDGE_DEVICES_MAX);
    CHECK(strstr(s, "\"id\":63,") != NULL && strstr(s, "\"place\",\"circuit\"]") != NULL);
    waits       = BRIDGE_WAIT_NONE;
    is_unplaced = is_new = false;
}

/* --- The schedules ------------------------------------------------------------------------ */
static void test_schedules(void) {
    memset(zones, 0, sizeof zones);
    has_rule = has_time = false;
    has_schedule[0]     = BRIDGE_NO_ZONE;
    CHECK(strcmp(json("GET /api/schedules"), "{\"schedules\":[]}\n") == 0);
    zones[1] = (struct bridge_zone){.used = true, .zone = 3, .heat = true, .target_c100 = 1950};
    zones[5] = (struct bridge_zone){.used = true, .zone = 9, .target_c100 = 1950};
    zones[7] = (struct bridge_zone){.used = true, .zone = 99};
    has_rule = true;
    rule     = "GMT0BST,M3.5.0/1,M10.5.0";
    says_now = (struct bridge_schedule_now){.on = true, .c100_known = true, .c100 = 2100, .manual = true};
    has_schedule[9]  = BRIDGE_NO_SCHEDULE;
    has_schedule[99] = BRIDGE_BUSY;
    has_schedule[0]  = BRIDGE_NOT_KEPT; /* it has one, and its flash does not read */
#define NOW ",\"says\":{\"on\":true,\"target\":2100},\"manual\":true,\"is\":{\"on\":"
    CHECK(strcmp(json("GET /api/schedules"),
                 "{\"time_zone\":\"GMT0BST,M3.5.0/1,M10.5.0\",\"schedules\":["
                 "{\"zone\":3,\"schedule\":\"yes\",\"until_changed\":true" NOW
                 "true,\"target\":1950}},"
                 "{\"zone\":9,\"schedule\":\"no\"" NOW "false}},"
                 "{\"zone\":99,\"schedule\":\"busy\"" NOW "false}},"
                 "{\"zone\":0,\"schedule\":\"yes\"" NOW "true}}]}\n")
          == 0);
    /* The hot water's temperature, over OpenTherm. */
    water.max_c100    = 6000;
    water.target_c100 = 5800;
    CHECK(strstr(json("GET /api/schedules"),
                 "{\"zone\":0,\"schedule\":\"yes\"" NOW "true,\"target\":5800}}]}")
          != NULL);
    water.max_c100 = 0;
    /* The time, off, on without a target, and a zone that nothing was heard of. */
    has_time = true;
    says_now = (struct bridge_schedule_now){0};
    CHECK(strstr(json("GET /api/schedules"), "M10.5.0\",\"day\":6,\"time\":\"23:59\",\"schedules\":[") != NULL
          && strstr(json("GET /api/schedules"), "\"says\":{\"on\":false},\"manual\":false") != NULL);
    says_now.on = true;
    CHECK(strstr(json("GET /api/schedules"), "\"says\":{\"on\":true},\"manual\":false") != NULL);
    now_rc = BRIDGE_NOT_KNOWN;
    CHECK(strstr(json("GET /api/schedules"),
                 "{\"zone\":3,\"schedule\":\"yes\",\"until_changed\":true},")
          != NULL);
    now_rc = BRIDGE_OK;
    /* As many as there can be. */
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        zones[i] = (struct bridge_zone){.used = true, .zone = BRIDGE_ZONE_NUMBER_MAX, .heat = true, .target_c100 = -32768};
    }
    says_now.c100_known = true;
    says_now.c100       = -32768;
    rule                = "<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45\"\\";
    CHECK(strstr(json("GET /api/schedules"), "/3:45??\"") != NULL);

    /* One zone's week: any length, up to the longest. */
    static const size_t LENGTHS[] = {5, 127, 128, 129, 256, BRIDGE_SCHEDULE_MAX};
    char                want[2u * BRIDGE_SCHEDULE_MAX + 20u];
    for (unsigned i = 0; i < BRIDGE_SCHEDULE_MAX; i++) {
        week[i] = (uint8_t)(i * 7u);
    }
    for (unsigned k = 0; k < sizeof LENGTHS / sizeof LENGTHS[0]; k++) {
        week_n   = LENGTHS[k];
        size_t n = (size_t)sprintf(want, "{\"schedule\":\"");
        for (size_t i = 0; i < week_n; i++) {
            n += (size_t)sprintf(want + n, "%02x", week[i]);
        }
        strcpy(want + n, "\"}\n");
        week_reads = 0;
        CHECK(strcmp(json("GET /api/schedule/3"), want) == 0);
        CHECK_EQ(week_reads, 1); /* once, and not before the press */
    }
    CHECK(strcmp(json("GET /api/schedule/99"), "{\"result\":\"busy\"}\n") == 0 && has("200 OK"));
    CHECK(strcmp(json("GET /api/schedule/9"), "{\"result\":\"no_schedule\"}\n") == 0);
    CHECK(strcmp(json("GET /api/schedule/0"), "{\"result\":\"not_kept\"}\n") == 0);
    static const char *const BAD[] = {"GET /api/schedule/", "GET /api/schedule/100", "GET /api/schedule/0003",
                                      "GET /api/schedule/3x", "GET /api/schedule/-1", "GET /api/schedule/259",
                                      "GET /api/schedule", "POST /api/schedule/3", "POST /api/schedules"};
    week_reads = 0;
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        CHECK(strcmp(ask(BAD[i], HOST, "none"), NOT_THERE) == 0);
    }
    ask("GET /api/schedules", HOST, "none");
    CHECK(has("403") && !has("zone"));
    ask("GET /api/schedules", "evil.example", "00000000000000000000000000000000");
    CHECK(has("403") && !has("state"));
    CHECK_EQ(week_reads, 0);
    memset(zones, 0, sizeof zones);
}

/* --- Changes ----------------------------------------------------------------------------- */
static char change_key[33];
static const char *change_len(const char *text, size_t n) {
    char all[800];
    snprintf(all, sizeof all, "POST /api/change HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: %s\r\n"
             "Content-Length: %zu\r\n\r\n%s", change_key, n, text);
    made[0] = '\0';
    ask_in(all, 11);
    static char was[600];
    strcpy(was, made);
    made[0] = '\0';
    return was;
}
static const char *change(const char *text) {
    return change_len(text, strlen(text));
}

static void test_changes(void) {
    static const struct {
        const char *text, *made;
    } GOOD[] = {
        {"zone_name\n3\nLounge \"two\"", "name 3 Lounge \"two\""},
        {"zone_name\n0\nBath", "hot name Bath"},
        {"zone_measuring\n3\n5 XX0000000005", "measuring 3 5"},
        {"zone_controller\n99\n63 XX0000000063", "controller 99 63"},
        {"zone_controller\n3\nnone", "controller 3 255"},
        {"zone_done\n99", "done 99"},
        {"device_zone\n0 XX0000000000\n4", "zone 0 4"},
        {"device_offset\n5 XX0000000005\n-150", "offset 5 -150"},
        {"device_remove\n5 XX0000000005", "remove 5"},
        {"controller_question\n5 XX0000000005\nyes", "question 5 1"},
        {"controller_question\n5 XX0000000005\nno", "question 5 0"},
        {"device_controls\n5 XX0000000005\nyes", "controls 5 1"},
        {"device_controls\n5 XX0000000005\nno", "controls 5 0"},
        {"boiler_interface\n5 XX0000000005\n71", "interface 5 71"},
        {"boiler_water_max\n5 XX0000000005\n0", "water 5 0"},
        {"boiler_water_max\n5 XX0000000005\n255", "water 5 255"},
        {"hot_water_device\nnone", "hot 255"},
        {"hot_water_control\n7 XX0000000007", "hot control 7"},
        {"app_window\nopen", "app open"},
        {"app_window\nclose", "app close"},
        {"app_remove\n65535", "app remove 65535"},
        {"schedule_set\n3\n7f01000019", "schedule 3 7f01000019"},
        {"schedule_set\n0\nff", "schedule 0 ff"},
        {"schedule_clear\n3", "clear 3"},
        {"schedule_until_changed\n3\nyes", "until 3 1"},
        {"schedule_until_changed\n0\nno", "until 0 0"},
        {"schedule_follow\n3", "follow 3"},
        {"time_zone\n<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45",
         "time zone <+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45"},
    };
    static const char *const BAD[] = {
        "",
        "zone",
        "zone_name",
        "zone_name\n3",
        "zone_name\n3\nLounge\nmore",
        "zone_name\n100\nLounge",
        "zone_name\n-1\nLounge",
        "zone_name\n\nLounge",
        "zone_name\n3x\nLounge",
        "zone_measuring\n3\nnone", /* a zone is measured by something */
        "device_zone\nnone\n3",
        "device_remove\nnone",
        "device_remove\n64 XX0000000064",
        "device_remove\n5 XX0000000005\n",
        "device_offset\n5 XX0000000005\n32768",
        "device_offset\n5 XX0000000005\n4294967296",
        "device_offset\n5 XX0000000005\n-",
        "device_controls\n5 XX0000000005\nmaybe",
        "boiler_interface\n5 XX0000000005\n65536",
        "boiler_water_max\n5 XX0000000005\n256",
        "app_window",
        "app_window\nyes",
        "app_window\nopen\n",
        "app_remove\n65536",
        "app_remove\n-1",
        "app_remove\nnone",
        "schedule_set\n3",
        "schedule_set\n3\n",
        "schedule_set\n100\n7f",
        "schedule_set\n3\n7f0", /* cut off half way */
        "schedule_set\n3\n7F",
        "schedule_set\n3\n7g",
        "schedule_set\n3\n7f\n7f",
        "schedule_until_changed\n3\nmaybe",
        "schedule_follow\nnone",
        "time_zone",
    };
    told     = true;
    has_apps = true;
    ask("POST /api/unlock", HOST, "none");
    key_take(change_key);
    CHECK(change("hot_water_device\nnone")[0] == '\0' && has("403")); /* only waiting */
    CHECK(change("app_window\nopen")[0] == '\0' && has("403"));
    CHECK(change("app_remove\n1")[0] == '\0' && has("403"));
    config_page_press();
    step(10);
    for (unsigned i = 0; i < sizeof GOOD / sizeof GOOD[0]; i++) {
        CHECK(strcmp(change(GOOD[i].text), GOOD[i].made) == 0);
        CHECK(has("200 OK") && has("\r\n\r\n{\"result\":\"ok\"}\n"));
    }
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        CHECK(change(BAD[i])[0] == '\0');
        CHECK(has("409") && has("{\"result\":\"not_a_change\"}"));
    }
    /* A new zone of the longest name, with its number. */
    char longest[120] = "zone_new\n63 XX0000000063\n", want[80] = "create ";
    memset(longest + strlen(longest), 'x', BRIDGE_ZONE_NAME_MAX - 1u);
    memset(want + 7, 'x', BRIDGE_ZONE_NAME_MAX - 1u);
    strcat(want, " 63");
    CHECK(strcmp(change(longest), want) == 0 && has("{\"result\":\"ok\",\"zone\":12}"));

    /* Another device has the place by now, or its serial came since: nothing is done to it. */
    CHECK(change("device_remove\n5 XX0000000006")[0] == '\0' && has("no_device"));
    CHECK(change("device_remove\n5")[0] == '\0' && has("no_device"));
    told = false;
    CHECK(strcmp(change("device_remove\n5"), "remove 5") == 0 && has("\"ok\""));
    CHECK(change("device_remove\n5 XX0000000005")[0] == '\0' && has("no_device"));
    told = true;

    /* The longest week there can be, and one byte more. */
    char full[20u + 2u * BRIDGE_SCHEDULE_MAX] = "schedule_set\n99\n";
    const size_t to = strlen(full);
    memset(full + to, 'a', 2u * BRIDGE_SCHEDULE_MAX);
    const char *whole = change(full);
    CHECK(strncmp(whole, "schedule 99 aaaa", 16) == 0 && strlen(whole) == 12u + 2u * BRIDGE_SCHEDULE_MAX && has("\"ok\""));
    strcpy(full, "schedule_set\n9\n");
    memset(full + to - 1u, 'a', 2u * BRIDGE_SCHEDULE_MAX + 2u);
    CHECK(change(full)[0] == '\0' && has("not_a_change"));
    /* To follow a schedule there must be one. That it was not sent has no reason. */
    has_schedule[9] = BRIDGE_NO_SCHEDULE;
    CHECK(change("schedule_follow\n9")[0] == '\0' && has("no_schedule"));
    has_schedule[9] = BRIDGE_NO_ZONE;
    CHECK(change("schedule_follow\n9")[0] == '\0' && has("no_zone"));
    has_schedule[9] = BRIDGE_BUSY; /* only when its manual change ends is not read yet */
    CHECK(strcmp(change("schedule_follow\n9"), "follow 9") == 0 && has("\"ok\""));
    says = BRIDGE_INVALID;
    CHECK(strcmp(change("schedule_follow\n9"), "follow 9") == 0 && has(BRIDGE_SEND ? "busy" : "not_here"));
    says = BRIDGE_OK;

    has_apps = false; /* no protocol has any */
    CHECK(change("app_window\nopen")[0] == '\0' && has("409") && has("not_here"));
    CHECK(change("app_remove\n1")[0] == '\0' && has("not_here"));

    /* Each reason has a word of its own. */
    char words[BRIDGE_NO_APP + 1][60] = {{0}};
    for (unsigned rc = 1; rc <= BRIDGE_NO_APP; rc++) {
        says = (enum bridge_rc)rc;
        change(longest);
        CHECK(has("409") && !has("zone\":") && !has("\"ok\"") && !has("null"));
        snprintf(words[rc], sizeof words[0], "%s", strstr(answer, "{\"result"));
        for (unsigned k = 1; k < rc; k++) {
            CHECK(strcmp(words[k], words[rc]) != 0);
        }
    }

    /* Only a change that was made keeps the page unlocked. */
    says = BRIDGE_INVALID;
    step(LOCK_IDLE_MS - 20u);
    change("hot_water_device\nnone");
    says = BRIDGE_OK;
    step(30);
    CHECK(change("hot_water_device\nnone")[0] == '\0' && has("403") && has("locked"));
    ask("POST /api/unlock", HOST, "none");
    key_take(change_key);
    config_page_press();
    step(LOCK_IDLE_MS - 20u);
    CHECK(change("hot_water_device\nnone")[0] != '\0');
    step(LOCK_IDLE_MS - 20u);
    CHECK(change("hot_water_device\nnone")[0] != '\0');

    /* Its length must be there, right and not too long. */
    char head[300];
    static const char *const LENGTHS[] = {"", "Content-Length: 560\r\n", "Content-Length: 65541\r\n", "Content-Length: 999999999999\r\n",
                                          "Content-Length: x\r\n", "Content-Length: \r\n",
                                          "Content-Length: 22\r\nContent-Length: 560\r\n",
                                          "Content-Length: -1\r\n"};
    for (unsigned i = 0; i < sizeof LENGTHS / sizeof LENGTHS[0]; i++) {
        snprintf(head, sizeof head, "POST /api/change HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: %s\r\n%s\r\n",
                 change_key, LENGTHS[i]);
        ask_in(head, 9);
        CHECK(has("409") && has("not_a_change"));
    }
    struct config_page_request r = {0};
    snprintf(head, sizeof head, "POST /api/change HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: %s\r\n"
             "Content-Length: 24\r\n\r\nhot_water_device\nnone%cxx", change_key, 0);
    unsigned at = 0;
    CHECK(config_page_input(&r, (const uint8_t *)head, strlen(head) + 3u));
    made[0] = '\0';
    CHECK(config_page_next(&r, &at, answer) != 0 && made[0] == '\0');
    ask("POST /api/lock", HOST, change_key);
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

    /* What it is set to needs the button. Meanwhile nothing else can be changed. */
    ask("POST /api/unlock", HOST, "none");
    key_take(change_key);
    CHECK(change("listen\nno")[0] == '\0' && has("403"));
    CHECK(change("listen_forget")[0] == '\0' && has("403"));
    config_page_press();
    step(10);
    CHECK(strcmp(change("listen\nno"), "listen 0") == 0 && has("\"ok\""));
    CHECK(strcmp(change("listen_forget"), "forget") == 0 && has("\"ok\""));
    CHECK(change("zone_name\n3\nLounge")[0] == '\0' && has("409")
          && has("{\"result\":\"listening\"}"));
    CHECK(change("listen")[0] == '\0' && has("not_a_change"));
    CHECK(change("listen\non")[0] == '\0' && has("not_a_change"));
    CHECK(change("listen_forget\n")[0] == '\0' && has("not_a_change"));
    is_listening = false;
    saved        = false; /* it would be lost with the restart */
    CHECK(change("listen\nyes")[0] == '\0' && has("busy"));
    saved = true;
    CHECK(strcmp(change("listen\nyes"), "listen 1") == 0 && has("\"ok\""));
    has_listener = false;
    CHECK(change("listen\nyes")[0] == '\0' && has("not_here"));
    CHECK(change("listen_forget")[0] == '\0' && has("not_here"));
    ask("POST /api/lock", HOST, change_key);
}

#include "test_config_api.c"
#include "test_config_edit.c"

int main(void) {
    test_lock();
    test_lock_ends();
    test_lock_rests();
    test_requests();
    test_home();
    test_question();
    test_new_zones();
    test_apps();
    test_status();
    test_full();
    test_schedules();
    test_changes();
    test_keeps();
    test_listener();
    test_api();
    test_edit();
    return TEST_REPORT("test_config_page");
}
