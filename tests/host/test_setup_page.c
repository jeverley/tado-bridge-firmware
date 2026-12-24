/* Host test for the set-up page (bridge/include/setup_page.h): who gets in, what a request must
 * have, and the list of a made-up home. */
#include "bridge.h"
#include "setup/setup_lock.h"
#include "setup_page.h"
#include "status_page.h"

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

void board_random_get(uint8_t *out, size_t n) {
    static uint8_t x;
    for (size_t i = 0; i < n; i++) {
        out[i] = (uint8_t)(x + 13u * i);
    }
    x++;
}
size_t status_page_next(unsigned *at, char *out) {
    return *at == 3u ? 0 : (size_t)snprintf(out, STATUS_PAGE_LINE_MAX, "line %u\n", (*at)++);
}
const char *status_page_header(const struct status_page_request *r) {
    return r->other ? "HTTP/1.1 404\r\n\r\n" : "HTTP/1.1 200\r\n\r\n";
}
enum bridge_rc bridge_zones_check(void) {
    return BRIDGE_OK;
}
const struct bridge_zone *bridge_zone_slot_get(size_t i) {
    return i < BRIDGE_ZONES_MAX ? &zones[i] : NULL;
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
    *ago_s = UINT32_MAX;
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
static char           made[200];
static enum bridge_rc says;
static enum bridge_rc made_is(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    const size_t n = strlen(made);
    vsnprintf(made + n, sizeof made - n, fmt, args);
    va_end(args);
    return says;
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
static uint8_t  one[SETUP_KEY_LEN], two[SETUP_KEY_LEN];

static void pass(uint32_t ms) {
    for (; ms > 1000u; ms -= 1000u) {
        now += 1000u;
        setup_lock_poll(now);
    }
    now += ms;
    setup_lock_poll(now);
}

static void unlock(void) {
    pass(2u * SETUP_LOCK_UNLOCKED_MS);
    CHECK_EQ(setup_lock_ask(now, one), SETUP_WAITING);
    CHECK_EQ(setup_lock_get(now, one), SETUP_WAITING);
    setup_lock_press(now);
    CHECK_EQ(setup_lock_get(now, one), SETUP_UNLOCKED);
}

static void test_lock(void) {
    static const uint8_t ZERO[SETUP_KEY_LEN];
    /* Locked at first, also for the key that nobody got. */
    CHECK_EQ(setup_lock_get(now, ZERO), SETUP_LOCKED);
    setup_lock_press(now); /* nobody waits */
    CHECK_EQ(setup_lock_get(now, ZERO), SETUP_LOCKED);

    unlock();
    for (unsigned i = 0; i < SETUP_KEY_LEN; i++) { /* the whole key counts */
        memcpy(two, one, sizeof two);
        two[i] ^= 1u;
        CHECK_EQ(setup_lock_get(now, two), SETUP_LOCKED);
        setup_lock_close(now, two);
    }
    CHECK_EQ(setup_lock_ask(now, two), SETUP_IN_USE);
    CHECK_EQ(setup_lock_get(now, one), SETUP_UNLOCKED);
    setup_lock_close(now, one);
    CHECK_EQ(setup_lock_get(now, one), SETUP_LOCKED);
    CHECK_EQ(setup_lock_get(now, ZERO), SETUP_LOCKED);
    CHECK_EQ(setup_lock_ask(now, two), SETUP_WAITING); /* at once */
    CHECK(memcmp(one, two, sizeof one) != 0);
    setup_lock_close(now, two); /* gave up, and cannot wait again at once */
    setup_lock_press(now);
    CHECK_EQ(setup_lock_get(now, two), SETUP_LOCKED);
    CHECK_EQ(setup_lock_ask(now, two), SETUP_REST);
    pass(SETUP_LOCK_REST_MS);
}

static void test_lock_ends(void) {
    /* 10 minutes without a change. */
    unlock();
    pass(SETUP_LOCK_IDLE_MS - 1u);
    CHECK_EQ(setup_lock_get(now, one), SETUP_UNLOCKED);
    setup_lock_changed(now);
    pass(SETUP_LOCK_IDLE_MS - 1u);
    CHECK_EQ(setup_lock_get(now, one), SETUP_UNLOCKED);
    pass(1);
    CHECK_EQ(setup_lock_get(now, one), SETUP_LOCKED);
    /* An hour, whatever is changed. */
    unlock();
    for (unsigned i = 0; i < 59u; i++) {
        pass(60000u);
        setup_lock_changed(now);
        CHECK_EQ(setup_lock_get(now, one), SETUP_UNLOCKED);
    }
    pass(60000u);
    CHECK_EQ(setup_lock_get(now, one), SETUP_LOCKED);
}

/* No press meant for one browser lets another in. */
static void test_lock_rests(void) {
    pass(SETUP_LOCK_REST_MS);
    /* Nobody pressed. */
    CHECK_EQ(setup_lock_ask(now, one), SETUP_WAITING);
    pass(SETUP_LOCK_WAIT_MS - 1u);
    CHECK_EQ(setup_lock_get(now, one), SETUP_WAITING);
    pass(1);
    CHECK_EQ(setup_lock_get(now, one), SETUP_LOCKED);
    CHECK_EQ(setup_lock_ask(now, two), SETUP_REST);
    setup_lock_press(now); /* too late */
    CHECK_EQ(setup_lock_get(now, one), SETUP_LOCKED);
    pass(SETUP_LOCK_REST_MS);

    /* A second one asks, and then asks again. */
    CHECK_EQ(setup_lock_ask(now, one), SETUP_WAITING);
    CHECK_EQ(setup_lock_ask(now, two), SETUP_CLASH);
    CHECK_EQ(setup_lock_get(now, one), SETUP_CLASH);
    CHECK_EQ(setup_lock_ask(now, two), SETUP_REST);
    CHECK(!setup_lock_is_waiting());
    setup_lock_press(now);
    CHECK_EQ(setup_lock_get(now, one), SETUP_CLASH);
    setup_lock_close(now, one); /* does not end the rest */
    CHECK_EQ(setup_lock_ask(now, two), SETUP_REST);
    pass(SETUP_LOCK_REST_MS - 1u);
    CHECK_EQ(setup_lock_ask(now, two), SETUP_REST);
    pass(1);
    CHECK_EQ(setup_lock_get(now, one), SETUP_LOCKED);
    CHECK_EQ(setup_lock_ask(now, two), SETUP_WAITING);
    setup_lock_close(now, two);
}

/* --- Requests ------------------------------------------------------------------------ */
static char answer[65536];

/* Taken in one by one byte or whole, as `step`. */
static const char *ask_in(const char *text, size_t step) {
    struct setup_page_request r = {0};
    const size_t              n = strlen(text);
    bool                      done = false;
    for (size_t i = 0; i < n; i += step) {
        CHECK(!done);
        done = setup_page_input(&r, (const uint8_t *)text + i, n - i < step ? n - i : step);
    }
    CHECK(done && made[0] == '\0');
    unsigned at = 0;
    size_t   len = 0, k;
    char     piece[SETUP_PAGE_PIECE_MAX], again[SETUP_PAGE_PIECE_MAX];
    do {
        unsigned same = at;
        k             = setup_page_next(&r, &same, again);
        CHECK_EQ(setup_page_next(&r, &at, piece), k); /* what is sent again is the same */
        CHECK(same == at && k < sizeof piece - 1u && (k == 0 || memcmp(piece, again, k) == 0));
        memcpy(answer + len, piece, k);
        len += k;
    } while (k != 0);
    answer[len] = '\0';
    return answer;
}
static const char *ask(const char *what, const char *host, const char *key) {
    char text[400];
    snprintf(text,
             sizeof text,
             "%s HTTP/1.1\r\nHost: %s\r\nUser-Agent: a browser with a very long name, longer than a "
             "line that is kept 0123456789\r\nX-Setup-Key: %s\r\nAccept: */*\r\n\r\n",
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
        setup_page_poll(now += 1000u);
    }
    setup_page_poll(now += ms);
}
static void key_take(char key[33]) {
    const char *k = strstr(answer, "\"key\":\"");
    CHECK(k != NULL);
    memcpy(key, k + 7, 32);
    key[32] = '\0';
}

static void test_requests(void) {
    char key[33], other[33];
    step(SETUP_LOCK_REST_MS);
    CHECK(strcmp(ask_in("GET / HTTP/1.1\r\nHost: bridge.example\r\n\r\n", 7),
                 "HTTP/1.1 200\r\n\r\nline 0\nline 1\nline 2\n") == 0);
    const char *page = strstr(ask_in("GET /setup HTTP/1.1\r\nHost: bridge.example\r\n\r\n", 9), "\r\n\r\n");
    FILE       *f    = fopen("../../bridge/setup/setup.html", "rb");
    static char html[65536];
    CHECK(page != NULL && f != NULL && has("200 OK") && has("frame-ancestors 'none'"));
    html[fread(html, 1, sizeof html - 1u, f)] = '\0';
    fclose(f);
    CHECK(strlen(html) > 1000u && strcmp(page + 4, html) == 0);
    CHECK(strcmp(ask_in("GET /setups HTTP/1.1\r\n\r\n", 100), "HTTP/1.1 404\r\n\r\n") == 0);
    CHECK(strcmp(ask_in("OPTIONS /api/home HTTP/1.1\r\n\r\n", 3), "HTTP/1.1 404\r\n\r\n") == 0);
    CHECK(strcmp(ask_in("GET /api/home?a HTTP/1.1\r\n\r\n", 3), "HTTP/1.1 404\r\n\r\n") == 0);

    /* Only by its own address, and with the header that no other website can send. */
    static const char *const HOSTS[] = {"evil.example", "192.168.1", "192.168.1.256", "1.2.3.4.5", "1.2.3.4.example",
                                        "", "1.2.3.4:80x", "1..2.3", "00001.2.3.4", "[::1]"};
    for (unsigned i = 0; i < sizeof HOSTS / sizeof HOSTS[0]; i++) {
        ask("POST /api/unlock", HOSTS[i], "none");
        CHECK(has("403") && !has("key"));
    }
    static const char *const BAD[] = {
        "POST /api/unlock HTTP/1.1\r\nHost: " HOST "\r\n\r\n",
        "POST /api/unlock HTTP/1.1\r\nX-Setup-Key: none\r\n\r\n",
        "POST /api/unlock HTTP/1.1\r\nHost: " HOST "\r\nX-Setup-Key: \r\n\r\n",
        "POST /api/unlock HTTP/1.1\r\nHost: evil.example\r\nHost: " HOST "\r\nX-Setup-Key: none\r\n\r\n",
        "POST /api/unlock HTTP/1.1\r\nHost: " HOST "\r\nHost: evil.example\r\nX-Setup-Key: none\r\n\r\n",
        "GET /api/home HTTP/1.1\r\nHost: " HOST "\r\nX-Setup-Key: none\r\n\r\n",
        "GET /api/home HTTP/1.1\r\nHost: " HOST "\r\nX-Setup-Key: 00\r\n\r\n",
        "GET /api/home HTTP/1.1\r\nHost: " HOST "\r\nX-Setup-Key: 000000000000000000000000000000000\r\n\r\n",
    };
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        ask_in(BAD[i], 5);
        CHECK(has("403") && !has("state"));
    }

    /* A press from before it asked does not count. */
    setup_page_press();
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("200 OK") && has("{\"state\":\"waiting\",\"key\":\""));
    key_take(key);
    step(10);
    ask("GET /api/unlock", HOST ":80", key);
    CHECK(has("200 OK") && has("{\"state\":\"waiting\"}"));
    ask("GET /api/home", HOST, key);
    CHECK(has("403") && has("waiting") && !has("rooms"));
    /* The light, two flashes in 2 s. */
    unsigned lit = 0, starts = 0;
    for (uint32_t t = 0; t < 2000u; t++) {
        lit += setup_page_light_is_on(t);
        starts += setup_page_light_is_on(t) && !setup_page_light_is_on(t + 1999u);
    }
    CHECK(lit == 400u && starts == 2u);

    setup_page_press();
    step(10);
    CHECK(!setup_page_light_is_on(0));
    ask("GET /api/unlock", HOST, key);
    CHECK(has("{\"state\":\"unlocked\"}"));
    ask("GET /api/home", HOST, key);
    CHECK(has("200 OK") && has("rooms"));
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("409") && has("in_use") && !has("key"));
    memcpy(other, key, sizeof other);
    other[31] = other[31] == '0' ? '1' : '0';
    ask("GET /api/home", HOST, other);
    CHECK(has("403") && has("locked") && !has("rooms"));
    ask("POST /api/lock", HOST, other);
    CHECK(has("200 OK"));
    ask("GET /api/home", HOST, key);
    CHECK(has("rooms")); /* another's word does not lock it */
    ask("POST /api/lock", HOST, key);
    CHECK(has("200 OK") && has("{\"state\":\"locked\"}"));
    ask("GET /api/home", HOST, key);
    CHECK(has("403") && !has("rooms"));

    ask("POST /api/unlock", HOST, "none");
    key_take(key);
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("409") && has("clash") && !has("key"));
    CHECK(!setup_page_light_is_on(0));
    ask("GET /api/unlock", HOST, key);
    CHECK(has("clash"));
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("409") && has("rest"));
    step(SETUP_LOCK_REST_MS);
}

/* --- The home ---------------------------------------------------------------------------- */
/* The text of the home, once checked to be JSON as far as brackets, quotes and commas tell. */
static const char *home(void) {
    char key[33];
    ask("POST /api/unlock", HOST, "none");
    key_take(key);
    setup_page_press();
    step(10);
    ask("GET /api/home", HOST, key);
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

static void test_home(void) {
    hot_rc = BRIDGE_NOT_KNOWN;
    CHECK(strcmp(home(), "{\"ready\":true,\"rooms\":[],\"devices\":[],\"hot_water\":{\"name\":\"Hot water\"}}\n") == 0);
    hot_rc   = BRIDGE_OK;
    zones[2] = (struct bridge_zone){.used = true, .zone = 3, .measuring = 5, .name = "Lou\"n\\ge\n\x7F"};
    zones[4] = (struct bridge_zone){.used = true, .zone = 9, .measuring = BRIDGE_DEVICE_NONE, .name = "B\xC3\xBCro"};
    controller = 6;
    present[5] = present[6] = true;
    devices[5] = (struct bridge_device){.zone = 3, .kind = BRIDGE_KIND_VALVE, .flags = BRIDGE_DEVICE_LOW};
    devices[6] = (struct bridge_device){.kind = BRIDGE_KIND_RECEIVER};
    const char *s = home();
    CHECK(strstr(s, "[{\"id\":3,\"name\":\"Lou\\\"n\\\\ge  \",\"measuring\":5,\"controller\":6},"
                    "{\"id\":9,\"name\":\"B\xC3\xBCro\",\"measuring\":null,\"controller\":6}]") != NULL);
    CHECK(strstr(s, "[{\"id\":5,\"kind\":\"valve\",\"serial\":\"XX0000000005\",\"room\":3,\"offset\":-1000,"
                    "\"heard_s\":4294967295,\"low\":true,\"due\":false,\"needs\":[]},") != NULL);
    CHECK(strstr(s, "{\"id\":6,\"kind\":\"receiver\",\"serial\":\"XX0000000006\",\"offset\":-1000,"
                    "\"heard_s\":4294967295,\"low\":false,\"due\":false,\"needs\":[],\"controls\":false,"
                    "\"interface\":65535,\"water_max\":75}]") != NULL);
    CHECK(strstr(s, "\"hot_water\":{\"name\":\"Hot water\",\"device\":63,\"control\":null}}") != NULL);

    /* What is not known is left out, or says so. */
    told          = false;
    wall_rc       = BRIDGE_NOT_KNOWN;
    controller_rc = BRIDGE_CONTROLLER_NOT_KNOWN;
    needs         = BRIDGE_DEVICE_NEEDS_INTERFACE | BRIDGE_DEVICE_NEEDS_REPORTS;
    s             = home();
    CHECK(strstr(s, "\"controller\":\"unknown\"") != NULL);
    CHECK(strstr(s, "{\"id\":6,\"kind\":\"receiver\",\"low\":false,\"due\":false,"
                    "\"needs\":[\"interface\",\"reports\"]}]") != NULL);
    controller_rc = BRIDGE_CONTROLLER_NOT_READY;
    CHECK(strstr(home(), "\"controller\":\"lost\"") != NULL);
}

/* A full home with the longest of everything: no piece is cut short, which ask_in() checks. */
static void test_full(void) {
    told          = true;
    wall_rc       = BRIDGE_OK;
    controller_rc = BRIDGE_OK;
    controller    = 63;
    needs         = 0x3Fu;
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
    CHECK(strstr(s, "\"id\":63,") != NULL && strstr(s, "\"place\"]") != NULL);
}

/* --- Changes ----------------------------------------------------------------------------- */
static char change_key[33];
static const char *change_len(const char *text, size_t n) {
    char all[600];
    snprintf(all, sizeof all, "POST /api/change HTTP/1.1\r\nHost: " HOST "\r\nX-Setup-Key: %s\r\n"
             "Content-Length: %zu\r\n\r\n%s", change_key, n, text);
    made[0] = '\0';
    ask_in(all, 11);
    static char was[200];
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
        {"room_name\n3\nLounge \"two\"", "name 3 Lounge \"two\""},
        {"room_name\n0\nBath", "hot name Bath"},
        {"room_measuring\n3\n5 XX0000000005", "measuring 3 5"},
        {"room_controller\n99\n63 XX0000000063", "controller 99 63"},
        {"room_controller\n3\nnone", "controller 3 255"},
        {"device_room\n0 XX0000000000\n4", "zone 0 4"},
        {"device_offset\n5 XX0000000005\n-150", "offset 5 -150"},
        {"device_remove\n5 XX0000000005", "remove 5"},
        {"device_controls\n5 XX0000000005\nyes", "controls 5 1"},
        {"device_controls\n5 XX0000000005\nno", "controls 5 0"},
        {"boiler_interface\n5 XX0000000005\n71", "interface 5 71"},
        {"boiler_water_max\n5 XX0000000005\n0", "water 5 0"},
        {"boiler_water_max\n5 XX0000000005\n255", "water 5 255"},
        {"hot_water_device\nnone", "hot 255"},
        {"hot_water_control\n7 XX0000000007", "hot control 7"},
    };
    static const char *const BAD[] = {
        "",
        "room",
        "room_name",
        "room_name\n3",
        "room_name\n3\nLounge\nmore",
        "room_name\n100\nLounge",
        "room_name\n-1\nLounge",
        "room_name\n\nLounge",
        "room_name\n3x\nLounge",
        "room_measuring\n3\nnone", /* a room is measured by something */
        "device_room\nnone\n3",
        "device_remove\nnone",
        "device_remove\n64 XX0000000064",
        "device_remove\n5 XX0000000005\n",
        "device_offset\n5 XX0000000005\n32768",
        "device_offset\n5 XX0000000005\n4294967296",
        "device_offset\n5 XX0000000005\n-",
        "device_controls\n5 XX0000000005\nmaybe",
        "boiler_interface\n5 XX0000000005\n65536",
        "boiler_water_max\n5 XX0000000005\n256",
    };
    told = true;
    ask("POST /api/unlock", HOST, "none");
    key_take(change_key);
    CHECK(change("hot_water_device\nnone")[0] == '\0' && has("403")); /* only waiting */
    setup_page_press();
    step(10);
    for (unsigned i = 0; i < sizeof GOOD / sizeof GOOD[0]; i++) {
        CHECK(strcmp(change(GOOD[i].text), GOOD[i].made) == 0);
        CHECK(has("200 OK") && has("\r\n\r\n{\"result\":\"ok\"}\n"));
    }
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        CHECK(change(BAD[i])[0] == '\0');
        CHECK(has("409") && has("{\"result\":\"not_a_change\"}"));
    }
    /* A new room of the longest name, with its number. */
    char longest[120] = "room_new\n63 XX0000000063\n", want[80] = "create ";
    memset(longest + strlen(longest), 'x', BRIDGE_ZONE_NAME_MAX - 1u);
    memset(want + 7, 'x', BRIDGE_ZONE_NAME_MAX - 1u);
    strcat(want, " 63");
    CHECK(strcmp(change(longest), want) == 0 && has("{\"result\":\"ok\",\"room\":12}"));

    /* Another device has the place by now, or its serial came since: nothing is done to it. */
    CHECK(change("device_remove\n5 XX0000000006")[0] == '\0' && has("no_device"));
    CHECK(change("device_remove\n5")[0] == '\0' && has("no_device"));
    told = false;
    CHECK(strcmp(change("device_remove\n5"), "remove 5") == 0 && has("\"ok\""));
    CHECK(change("device_remove\n5 XX0000000005")[0] == '\0' && has("no_device"));
    told = true;

    /* Each reason has a word of its own. */
    char words[21][60] = {{0}};
    for (unsigned rc = 1; rc <= BRIDGE_CONTROLLER_NOT_READY; rc++) {
        says = (enum bridge_rc)rc;
        change(longest);
        CHECK(has("409") && !has("room\":") && !has("\"ok\"") && !has("null"));
        snprintf(words[rc], sizeof words[0], "%s", strstr(answer, "{\"result"));
        for (unsigned k = 1; k < rc; k++) {
            CHECK(strcmp(words[k], words[rc]) != 0);
        }
    }

    /* Only a change that was made keeps the page unlocked. */
    says = BRIDGE_INVALID;
    step(SETUP_LOCK_IDLE_MS - 20u);
    change("hot_water_device\nnone");
    says = BRIDGE_OK;
    step(30);
    CHECK(change("hot_water_device\nnone")[0] == '\0' && has("403") && has("locked"));
    ask("POST /api/unlock", HOST, "none");
    key_take(change_key);
    setup_page_press();
    step(SETUP_LOCK_IDLE_MS - 20u);
    CHECK(change("hot_water_device\nnone")[0] != '\0');
    step(SETUP_LOCK_IDLE_MS - 20u);
    CHECK(change("hot_water_device\nnone")[0] != '\0');

    /* Its length must be there, right and not too long. */
    char head[300];
    static const char *const LENGTHS[] = {"", "Content-Length: 96\r\n", "Content-Length: 999999999999\r\n",
                                          "Content-Length: x\r\n", "Content-Length: \r\n",
                                          "Content-Length: 22\r\nContent-Length: 96\r\n",
                                          "Content-Length: -1\r\n"};
    for (unsigned i = 0; i < sizeof LENGTHS / sizeof LENGTHS[0]; i++) {
        snprintf(head, sizeof head, "POST /api/change HTTP/1.1\r\nHost: " HOST "\r\nX-Setup-Key: %s\r\n%s\r\n",
                 change_key, LENGTHS[i]);
        ask_in(head, 9);
        CHECK(has("409") && has("not_a_change"));
    }
    struct setup_page_request r = {0};
    snprintf(head, sizeof head, "POST /api/change HTTP/1.1\r\nHost: " HOST "\r\nX-Setup-Key: %s\r\n"
             "Content-Length: 24\r\n\r\nhot_water_device\nnone%cxx", change_key, 0);
    unsigned at = 0;
    CHECK(setup_page_input(&r, (const uint8_t *)head, strlen(head) + 3u));
    made[0] = '\0';
    CHECK(setup_page_next(&r, &at, answer) != 0 && made[0] == '\0');
    ask("POST /api/lock", HOST, change_key);
}

int main(void) {
    test_lock();
    test_lock_ends();
    test_lock_rests();
    test_requests();
    test_home();
    test_full();
    test_changes();
    return TEST_REPORT("test_setup_page");
}
