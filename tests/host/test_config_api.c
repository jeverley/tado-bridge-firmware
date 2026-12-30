/* The API's requests (docs/integration-api.md), part of test_config_page.c: the key, who gets
 * in with it, and what is read. The client here has its own HTTP Digest. test_config_api.sh has
 * curl's. */
#include "board_interface.h"
#include "config/config_access.h"
#include "config/config_state.h"

/* --- The store and the battery ----------------------------------------------------- */
static uint8_t  stored[16];
static bool     has_stored, store_full;
static unsigned writes;
bool bridge_kvs_get(uint8_t domain, uint8_t k, void *out, size_t max, size_t *len, bool *found) {
    CHECK(domain == BRIDGE_KVS_DOMAIN_FRAMEWORK && k == 0x07u && max == sizeof stored);
    *found = has_stored;
    *len   = has_stored ? sizeof stored : 0;
    if (has_stored) {
        memcpy(out, stored, sizeof stored);
    }
    return true;
}
bool bridge_kvs_set(uint8_t domain, uint8_t k, const void *val, size_t len, uint32_t now_ms) {
    CHECK(domain == BRIDGE_KVS_DOMAIN_FRAMEWORK && k == 0x07u && len == sizeof stored);
    if (store_full) {
        return false;
    }
    memcpy(stored, val, len);
    has_stored = true;
    writes++;
    return true;
}
bool bridge_kvs_remove(uint8_t domain, uint8_t k, uint32_t now_ms) {
    CHECK(domain == BRIDGE_KVS_DOMAIN_FRAMEWORK && k == 0x07u);
    has_stored = has_stored && store_full;
    writes++;
    return !store_full;
}
uint8_t bridge_device_battery_get(uint8_t dev) {
    return devices[dev].battery[0] != 0 ? 80 : devices[dev].flags & BRIDGE_DEVICE_LOW ? 0 : 100;
}

/* --- A client ------------------------------------------------------------------------ */
static struct client {
    char     key[33], nonce[33];
    unsigned nc;
} us;
static char said[600]; /* its Authorization line */
static const char *cnonce = "0a4f113b";
static char more[200]; /* other header lines */

static void sha(const char *s, char out[65]) {
    uint8_t h[32];
    board_sha256_get((const uint8_t *)s, strlen(s), h);
    for (unsigned i = 0; i < 32u; i++) {
        snprintf(out + 2u * i, 3, "%02x", h[i]);
    }
}
static void say(struct client *c, const char *method, const char *path) {
    char a1[65], a2[65], all[65], b[600];
    c->nc++;
    snprintf(b, sizeof b, "api:tado-bridge:%s", c->key);
    sha(b, a1);
    snprintf(b, sizeof b, "%s:%s", method, path);
    sha(b, a2);
    snprintf(b, sizeof b, "%s:%s:%08x:%s:auth:%s", a1, c->nonce, c->nc, cnonce, a2);
    sha(b, all);
    snprintf(said, sizeof said,
             "Authorization: Digest username=\"api\", realm=\"tado-bridge\", nonce=\"%s\", uri=\"%s\", "
             "response=\"%s\", algorithm=\"SHA-256\", qop=\"auth\", nc=%08x, cnonce=\"%s\"\r\n",
             c->nonce, path, all, c->nc, cnonce);
}
/* As it stands in said. */
static const char *send_said(const char *method, const char *path) {
    char text[1200];
    snprintf(text, sizeof text, "%s %s HTTP/1.1\r\nHost: " HOST "\r\nX-Bridge-Api: 1\r\n%s%s\r\n", method, path, said, more);
    return ask_in(text, 7);
}
static void nonce_take(struct client *c) {
    const char *n = strstr(answer, " nonce=\"");
    CHECK(has("401 Unauthorized") && has("WWW-Authenticate: Digest realm=\"tado-bridge\", qop=\"auth\", algorithm=SHA-256, nonce=\"") && n != NULL);
    memcpy(c->nonce, n + 8, 32);
    c->nonce[32] = '\0';
    CHECK(n[40] == '"');
    c->nc = 0;
}
/* The body. It asks twice only if it has no nonce, or the bridge wants another. */
static unsigned tries;
static const char *api_as(struct client *c, const char *method, const char *path) {
    for (tries = 1;; tries++) {
        said[0] = '\0';
        if (c->nonce[0] != '\0') {
            say(c, method, path);
        }
        send_said(method, path);
        CHECK(!keeps && !has("X-Config") && (c->key[0] == '\0' || !has(c->key)));
        if (!has("401") || (c->nonce[0] != '\0' && !has("stale=true"))) {
            break;
        }
        if (tries == 3u) {
            CHECK(!"it never has enough");
            break;
        }
        nonce_take(c);
    }
    if (has("Transfer-Encoding: chunked")) {
        unchunk();
    }
    return strstr(answer, "\r\n\r\n") + 4;
}
static const char *api(const char *path) {
    char all[80];
    snprintf(all, sizeof all, "/api/v1/%s", path);
    return api_as(&us, "GET", all);
}

/* --- The key ---------------------------------------------------------------------------- */
static char page_key[33];
static void page_ask(const char *method, const char *path) {
    char all[200];
    snprintf(all, sizeof all, "%s /api/v1/%s HTTP/1.1\r\nHost: " HOST "\r\nX-Config-Key: %s\r\nContent-Length: 0\r\n\r\n",
             method, path, page_key);
    ask_in(all, 11);
}
static void key_make(struct client *c) {
    page_ask("POST", "key");
    CHECK(has("201 Created") && has("{\"key\":\""));
    memset(c, 0, sizeof *c);
    key_take(c->key);
}

static void test_api_key(void) {
    /* With none, nothing asks for one. */
    api("zones");
    CHECK(has("403 Forbidden") && !has("WWW-Authenticate"));
    ask("POST /api/unlock", HOST, "none");
    key_take(page_key);
    page_ask("POST", "key"); /* not before the press */
    CHECK(has("403") && !has_stored);
    config_page_press();
    step(10);
    ask("GET /api/v1/bridge", HOST, page_key);
    CHECK(has("\"key\":null"));
    store_full = true;
    page_ask("POST", "key");
    CHECK(has("409") && has("{\"error\":\"not_kept\"}") && !has("key"));
    store_full = false;
    key_make(&us);
    CHECK(strlen(us.key) == 32u && strcmp(us.key, page_key) != 0);
    ask("GET /api/v1/bridge", HOST, page_key);
    CHECK(has("\"key\":{}") && !has(us.key));
    CHECK(strncmp(api("bridge"), "{\"api\":1,", 9) == 0 && tries == 2u);
    CHECK(api("bridge") != NULL && has("200 OK") && tries == 1u); /* the nonce is good again */
    up_s += 200;
    ask("GET /api/v1/bridge", HOST, page_key);
    CHECK(has("\"key\":{\"used_s\":200}"));

    /* It is no key of the page's, nor the page's one of its. */
    ask("GET /api/v1/zones", HOST, us.key);
    CHECK(has("403") && !has("in_use") && !has("zones"));
    struct client page = us;
    memcpy(page.key, page_key, sizeof page.key);
    api_as(&page, "GET", "/api/v1/zones");
    CHECK(has("401") && !has("stale") && !has("zones"));

    /* Another key, and none: the one before ends at once. */
    struct client old = us;
    const unsigned was = writes;
    key_make(&us);
    CHECK(strcmp(us.key, old.key) != 0);
    api_as(&old, "GET", "/api/v1/zones");
    CHECK(has("401") && !has("stale") && !has("zones"));
    ask("GET /api/v1/bridge", HOST, page_key);
    CHECK(has("\"key\":{}"));
    CHECK(api("zones") != NULL && has("200 OK"));
    store_full = true;
    page_ask("DELETE", "key");
    CHECK(has("not_kept"));
    store_full = false;
    CHECK(api("zones") != NULL && has("200 OK"));
    page_ask("DELETE", "key");
    CHECK(has("204 No Content"));
    api("zones");
    CHECK(has("403") && !has("WWW-Authenticate"));
    key_make(&us);
    CHECK_EQ(writes, was + 4u); /* reading writes nothing */

    /* The page's lock is as it was, whatever an integration does. */
    ask("POST /api/lock", HOST, page_key);
    api("zones");
    CHECK(has("200 OK"));
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("waiting"));
    key_take(page_key);
    api("zones");
    ask("GET /api/unlock", HOST, page_key);
    CHECK(has("waiting"));
    config_page_press();
    step(10);
    api("zones");
    CHECK(has("200 OK"));
    ask("GET /api/unlock", HOST, page_key);
    CHECK(has("\"unlocked\""));
    for (unsigned i = 0; i < 61u; i++) {
        step(10000);
        api("zones");
    }
    ask("GET /api/unlock", HOST, page_key);
    CHECK(has("\"locked\"")); /* and it does not keep the page open */
}

/* --- Who gets in ------------------------------------------------------------------------- */
#define ZONES_PATH "/api/v1/zones"
static void test_api_refused(void) {
    char text[2000];
    api("zones");
    CHECK(has("200 OK"));

    /* Without our header a browser would add what it knows. By a name, a website may be asking. */
    static const char *const STARTS[] = {
        "Host: " HOST "\r\n", "Host: evil.example\r\nX-Bridge-Api: 1\r\n", "X-Bridge-Api: 1\r\n",
        "Host: " HOST "\r\nX-Bridge-Api: \r\n", "Host: " HOST "\r\nHost: evil.example\r\nX-Bridge-Api: 1\r\n"};
    for (unsigned i = 0; i < sizeof STARTS / sizeof STARTS[0]; i++) {
        for (unsigned with = 0; with < 2u; with++) {
            said[0] = '\0';
            if (with) {
                say(&us, "GET", ZONES_PATH);
            }
            snprintf(text, sizeof text, "GET " ZONES_PATH " HTTP/1.1\r\n%s%s\r\n", STARTS[i], said);
            ask_in(text, 13);
            CHECK(has("403 Forbidden") && !has("WWW-Authenticate") && !has("zones"));
        }
    }
    CHECK(strcmp(ask_in("OPTIONS " ZONES_PATH " HTTP/1.1\r\nHost: " HOST "\r\n\r\n", 3),
                 "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n") == 0);

    /* The same request again, and one with a count that was. */
    say(&us, "GET", ZONES_PATH);
    send_said("GET", ZONES_PATH);
    CHECK(has("200 OK"));
    send_said("GET", ZONES_PATH);
    CHECK(has("401") && has("stale=true") && !has("zones"));
    us.nc += 5u;
    CHECK(api("zones") != NULL && has("200 OK") && tries == 1u);
    us.nc -= 3u;
    say(&us, "GET", ZONES_PATH);
    send_said("GET", ZONES_PATH);
    CHECK(has("401") && has("stale=true"));
    /* What was said for one thing, for another. */
    us.nonce[0] = '\0';
    api("zones");
    say(&us, "GET", ZONES_PATH);
    send_said("GET", "/api/v1/devices");
    CHECK(has("401") && !has("stale"));
    send_said("DELETE", ZONES_PATH);
    CHECK(has("401") && !has("stale"));
    send_said("GET", ZONES_PATH);
    CHECK(has("200 OK")); /* it was good for what it was for */

    /* Each letter of it counts. */
    for (unsigned i = 0;; i++) {
        say(&us, "GET", ZONES_PATH);
        const char *s = strstr(said, "Digest ") + 7;
        if (i >= strlen(s) - 2u) {
            break;
        }
        const char was = s[i];
        said[s - said + i] = was == '0' ? '1' : was == '"' ? 'q' : was == ' ' || was == ',' ? '~' : '0';
        send_said("GET", ZONES_PATH);
        CHECK(has("401") && !has("zones"));
    }
    /* Parts that are gone, twice there, or in another form. */
    static const char *const NAMES[] = {"username", "realm", "nonce", "uri", "response", "algorithm", "qop", "nc", "cnonce"};
    for (unsigned i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        say(&us, "GET", ZONES_PATH);
        char find[20];
        snprintf(find, sizeof find, " %s=", NAMES[i]);
        char *at = strstr(said, find);
        CHECK(at != NULL);
        const size_t n = strcspn(at, ",\r");
        char         part[200];
        snprintf(part, sizeof part, "%.*s", (int)n, at);
        memmove(at, at + n, strlen(at + n) + 1u);
        send_said("GET", ZONES_PATH);
        CHECK(has("401") && !has("zones"));
        say(&us, "GET", ZONES_PATH);
        snprintf(said + strlen(said) - 2u, sizeof said - strlen(said), ",%s\r\n", part);
        send_said("GET", ZONES_PATH);
        CHECK(has("401") && !has("zones"));
    }
    static const char *const BAD[] = {"", "Digest", "Digest ", "Digest =", "Digest ,,,", "Digest a", "Digest a=", "Digest a=\"", "Digest a=\"\\",
                                      "Digest a=\"b\"c=d", "Basic YXBpOmE=", "Bearer 1", "Digestusername=\"api\"", "\"", "Digest nc=\"\"",
                                      "Digest username=api, realm=tado-bridge, nonce=a, uri=" ZONES_PATH ", response=b, algorithm=SHA-256, qop=auth, nc=1, cnonce=c"};
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        snprintf(said, sizeof said, "Authorization: %s\r\n", BAD[i]);
        send_said("GET", ZONES_PATH);
        CHECK(has("401") && !has("zones"));
    }
    /* Twice, though each is right by itself; and longer than is kept. */
    say(&us, "GET", ZONES_PATH);
    char first[sizeof said];
    memcpy(first, said, sizeof first);
    say(&us, "GET", ZONES_PATH);
    snprintf(text, sizeof text, "GET " ZONES_PATH " HTTP/1.1\r\nHost: " HOST "\r\nX-Bridge-Api: 1\r\n%s%s\r\n", first, said);
    ask_in(text, 100);
    CHECK(has("401") && !has("zones"));
    say(&us, "GET", ZONES_PATH);
    snprintf(text, sizeof text, "GET " ZONES_PATH " HTTP/1.1\r\nHost: " HOST "\r\nX-Bridge-Api: 1\r\n%.*s, %0400u=\"\", nc=2\r\n\r\n",
             (int)strlen(said) - 2, said, 0u);
    memset(strstr(text, ", 0000") + 2, ' ', 400);
    ask_in(text, 100);
    CHECK(has("401") && !has("zones"));
    /* The program's own part, as long as it can be, and longer. */
    static char own[201];
    for (unsigned n = 63; n <= 200u; n += n < 66u ? 1u : 67u) {
        memset(own, 'c', n);
        own[n] = '\0';
        cnonce = own;
        say(&us, "GET", ZONES_PATH);
        send_said("GET", ZONES_PATH);
        CHECK(has(n <= 64u ? "200 OK" : "401") && !has("stale"));
    }
    cnonce = "0a4f113b";
    /* A nonce that the bridge never gave, though all is right for it. */
    const struct client good = us;
    for (unsigned i = 0; i < 32u; i++) {
        us          = good;
        us.nonce[i] = us.nonce[i] == '0' ? '1' : '0';
        say(&us, "GET", ZONES_PATH);
        send_said("GET", ZONES_PATH);
        CHECK(has("401") && has("stale=true") && !has("zones"));
    }
    /* In any order and case, with things that the bridge does not know. */
    us.nonce[0] = '\0';
    api("zones");
    say(&us, "GET", ZONES_PATH);
    snprintf(text, sizeof text, "GET " ZONES_PATH " HTTP/1.1\r\n%s, opaque=\"\", userhash=false\r\nx-bridge-api: yes\r\nHOST: " HOST ":80\r\n\r\n",
             strtok(strdup(said), "\r"));
    ask_in(text, 1);
    CHECK(has("200 OK"));
}

/* More programs than the bridge remembers nonces of. */
static void test_api_many(void) {
    struct client c[ACCESS_NONCES + 3u];
    for (unsigned i = 0; i < ACCESS_NONCES + 3u; i++) {
        c[i] = us;
        c[i].nonce[0] = '\0';
    }
    for (unsigned round = 0; round < 3u; round++) { /* as many as it does: each is asked once */
        for (unsigned i = 0; i < ACCESS_NONCES; i++) {
            api_as(&c[i], "GET", ZONES_PATH);
            CHECK(has("200 OK") && tries == (round == 0 ? 2u : 1u));
        }
    }
    say(&c[0], "GET", ZONES_PATH);
    char heard[sizeof said];
    memcpy(heard, said, sizeof heard);
    send_said("GET", ZONES_PATH);
    CHECK(has("200 OK"));
    for (unsigned round = 0; round < 3u; round++) { /* more: twice, and never wrongly */
        for (unsigned i = 0; i < ACCESS_NONCES + 3u; i++) {
            api_as(&c[i], "GET", ZONES_PATH);
            CHECK(has("200 OK") && tries <= 2u);
        }
        memcpy(said, heard, sizeof heard); /* what was forgotten is not new */
        send_said("GET", ZONES_PATH);
        CHECK(has("401") && has("stale=true"));
    }
    /* A busy one stays, whoever comes and goes. */
    api_as(&c[0], "GET", ZONES_PATH);
    for (unsigned i = 0; i < 20u; i++) {
        c[1].nonce[0] = '\0';
        api_as(&c[1], "GET", ZONES_PATH);
        api_as(&c[0], "GET", ZONES_PATH);
        CHECK(has("200 OK") && tries == 1u);
    }
    /* One who only asks for nonces does not get in its way. */
    for (unsigned i = 0; i < 50u; i++) {
        said[0] = '\0';
        send_said("GET", ZONES_PATH);
        CHECK(has("401"));
    }
    api_as(&c[0], "GET", ZONES_PATH);
    CHECK(has("200 OK") && tries == 1u);
}

/* --- The page's way in ----------------------------------------------------------------------- */
static void page_unlock(void) {
    ask("POST /api/lock", HOST, page_key);
    step(LOCK_REST_MS + 1000u);
    ask("POST /api/unlock", HOST, "none");
    CHECK(has("waiting"));
    key_take(page_key);
    config_page_press();
    step(10);
}
/* The body, for the unlocked page. */
static const char *paged(const char *path) {
    char all[80];
    snprintf(all, sizeof all, "GET /api/v1/%s", path);
    ask(all, HOST, page_key);
    return strstr(answer, "\r\n\r\n") + 4;
}

/* --- What is read --------------------------------------------------------------------------- */
/* Both ways in, and the same for both. */
static bool is(const char *path, const char *want) {
    const char *got = api(path);
    if (!has("200 OK") || strcmp(got, want) != 0) {
        printf("%s\n%s\nnot %s", path, answer, want);
        return false;
    }
    if (!has("Content-Type: application/json\r\n") || !has("Cache-Control: no-store\r\n") || !has("Connection: close\r\n")) {
        return false;
    }
    got = paged(path);
    return has("200 OK") && strcmp(got, want) == 0 && has("Keep-Alive") && keeps;
}
static void home_clear(void) {
    memset(zones, 0, sizeof zones);
    memset(devices, 0, sizeof devices);
    memset(present, 0, sizeof present);
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        devices[i].demand = BRIDGE_DEMAND_NONE;
    }
    for (unsigned i = 0; i <= BRIDGE_ZONE_NUMBER_MAX; i++) {
        has_schedule[i] = BRIDGE_NO_SCHEDULE;
    }
    water  = (struct bridge_hot_water){0};
    now_rc = BRIDGE_NOT_KNOWN;
    told   = true;
    hot_rc = wall_rc = controller_rc = BRIDGE_NOT_KNOWN;
    controller = BRIDGE_DEVICE_NONE;
    needs = 0;
    is_new = is_unplaced = has_rule = has_apps = false;
    waits = BRIDGE_WAIT_NONE;
    question = 0;
    page_unlock();
}

#define BRIDGE_START "{\"api\":1,\"firmware\":\"abc1234\""
static void test_api_reads(void) {
    home_clear();
#define BRIDGE_ALONE BRIDGE_START ",\"can\":[\"read\",\"change\"],\"ready\":true,\"key\":{\"used_s\":0}}"
    CHECK(is("hot_water", "{\"name\":\"Hot water\",\"schedule\":false,\"reach\":\"unknown\"}\n"));
    CHECK(is("zones", "{\"zones\":[]}\n"));
    CHECK(is("devices", "{\"devices\":[]}\n"));
    CHECK(is("bridge", BRIDGE_ALONE "\n"));
    bridge_serial = "IB0000000000";
    has_listener  = true;
    has_rule      = true;
    has_time      = false;
    rule          = "GMT0BST,M3.5.0/1,M10.5.0";
#define BRIDGE_ALL ",\"serial\":\"IB0000000000\",\"can\":[\"read\",\"change\"],\"ready\":true,\"listening\":false,\"time_zone\":\"GMT0BST,M3.5.0/1,M10.5.0\""
    CHECK(is("bridge", BRIDGE_START BRIDGE_ALL ",\"key\":{\"used_s\":0}}\n"));
    has_time = true;
    CHECK(is("bridge", BRIDGE_START BRIDGE_ALL ",\"day\":6,\"time\":\"23:59\",\"key\":{\"used_s\":0}}\n"));
    has_listener = has_rule = false;

    /* Nothing reported yet: the framework's 20 C, 100 % and 0 % are not passed on. */
    zones[2]   = (struct bridge_zone){.used = true, .zone = 3, .heat = true, .target_c100 = 2000, .measuring = BRIDGE_DEVICE_NONE, .name = "Lou\"nge"};
    present[5] = present[6] = present[7] = true;
    devices[5].kind = BRIDGE_KIND_VALVE;
    devices[5].zone = devices[7].zone = 3;
    devices[6].kind = BRIDGE_KIND_RECEIVER;
#define ZONE_START "{\"id\":3,\"name\":\"Lou\\\"nge\""
#define DEVICE_END ",\"offset\":-1000,\"due\":false,\"needs\":[]}"
    CHECK(is("zones/3", ZONE_START ",\"schedule\":false,\"min\":500,\"max\":2500,\"reach\":\"unknown\",\"measuring\":null}\n"));
    has_schedule[3] = BRIDGE_BUSY;
    CHECK(is("zones/3", ZONE_START ",\"min\":500,\"max\":2500,\"reach\":\"unknown\",\"measuring\":null}\n"));
    has_schedule[3] = BRIDGE_NOT_KEPT; /* there is one that cannot be read */
    CHECK(is("zones/3", ZONE_START ",\"schedule\":true,\"min\":500,\"max\":2500,\"reach\":\"unknown\",\"measuring\":null}\n"));
    has_schedule[3] = BRIDGE_NO_SCHEDULE;
    CHECK(is("devices/XX0000000005", "{\"id\":\"XX0000000005\",\"kind\":\"valve\",\"zone\":3,\"reach\":\"unknown\",\"heard_s\":4294967295" DEVICE_END "\n"));
    CHECK(is("devices/XX0000000006", "{\"id\":\"XX0000000006\",\"kind\":\"receiver\",\"reach\":\"unknown\",\"heard_s\":4294967295" DEVICE_END "\n"));
    CHECK(is("devices/XX0000000007", "{\"id\":\"XX0000000007\",\"kind\":\"unknown\",\"zone\":3,\"reach\":\"unknown\",\"heard_s\":4294967295" DEVICE_END "\n"));
    told = false; /* no serial is known: a device goes by its slot until then */
    CHECK(is("devices/slot5", "{\"id\":\"slot5\",\"kind\":\"valve\",\"zone\":3,\"reach\":\"unknown\",\"due\":false,\"needs\":[]}\n"));
    CHECK(strstr(api("devices"), "{\"id\":\"slot7\",") != NULL);
    CHECK(api("devices/slot05") != NULL && has("404"));
    CHECK(api("devices/slot8") != NULL && has("404"));
    CHECK(api("devices/XX0000000005") != NULL && has("404"));
    told = true;
    CHECK(api("devices/slot5") != NULL && has("404")); /* now it has its own */
    present[7] = false;

    /* All of it. */
    zones[2].flags         = BRIDGE_ZONE_HAS_TEMP | BRIDGE_ZONE_HAS_HUMIDITY;
    zones[2].temp_c100     = -51;
    zones[2].humidity_p100 = 4830;
    zones[2].target_c100   = 2100;
    zones[2].demand        = 35;
    zones[2].reach         = BRIDGE_REACH_HEARD;
    zones[2].measuring     = 5;
    devices[5].flags       = BRIDGE_DEVICE_HAS_TEMP | BRIDGE_DEVICE_HAS_HUMIDITY;
    devices[5].temp_c100   = 2051;
    devices[5].humidity_p100 = 10000;
    devices[5].demand      = 0;
    devices[5].battery[0]  = 1;
    devices[5].reach       = BRIDGE_REACH_QUIET;
    now_rc                 = BRIDGE_OK;
    controller_rc          = BRIDGE_OK;
    controller             = 6;
    says_now               = (struct bridge_schedule_now){.on = true, .c100_known = true, .c100 = 1900, .manual = true};
#define READ ",\"temp\":-51,\"humidity\":4830"
#define ZONE_MID ",\"min\":500,\"max\":2500,\"demand\":35,\"reach\":\"heard\",\"measuring\":\"XX0000000005\""
#define ZONE_END ZONE_MID ",\"controller\":\"XX0000000006\"}"
#define NO_WEEK ZONE_START READ ",\"schedule\":false,\"on\":true,\"target\":2100,\"follows\":false"
    CHECK(is("zones/3", NO_WEEK ZONE_END "\n"));
    CHECK(is("devices/XX0000000005", "{\"id\":\"XX0000000005\",\"kind\":\"valve\",\"zone\":3,\"temp\":2051,\"humidity\":10000,\"demand\":0,"
                                     "\"battery\":80,\"low\":false,\"reach\":\"quiet\",\"heard_s\":4294967295" DEVICE_END "\n"));
    /* Its controller: none, gone, or not known. And a zone that the bridge made. */
    controller = BRIDGE_DEVICE_NONE;
    CHECK(is("zones/3", NO_WEEK ZONE_MID ",\"controller\":null}\n"));
    controller_rc = BRIDGE_CONTROLLER_NOT_READY;
    CHECK(is("zones/3", NO_WEEK ZONE_MID ",\"controller_lost\":true}\n"));
    controller_rc = BRIDGE_CONTROLLER_NOT_KNOWN;
    CHECK(is("zones/3", NO_WEEK ZONE_MID "}\n"));
    controller_rc = BRIDGE_OK;
    controller    = 6;
    is_new        = true;
    CHECK(is("zones/3", NO_WEEK ZONE_MID ",\"controller\":\"XX0000000006\",\"new\":true}\n"));
    is_new = false;
    /* The zone's demand is its measuring device's, though another one reported some. */
    devices[8].zone = 3;
    devices[8].demand = 60;
    present[8] = true;
    devices[5].demand = BRIDGE_DEMAND_NONE;
    CHECK(strstr(api("zones/3"), "demand") == NULL);
    zones[2].measuring = BRIDGE_DEVICE_NONE;
    CHECK(strstr(api("zones/3"), "\"demand\":35") != NULL);
    zones[2].measuring = 9; /* it is in another zone now */
    CHECK(strstr(api("zones/3"), "\"demand\":35") != NULL);
    zones[2].measuring = 5;
    devices[8] = (struct bridge_device){.demand = BRIDGE_DEMAND_NONE};
    present[8] = false;
    devices[5].demand = 0;
    has_schedule[3]    = BRIDGE_OK;
#define SAYS ",\"on\":true,\"target\":2100,\"follows\":false,\"scheduled\":{\"on\":true,\"target\":1900}"
#define MANUAL ZONE_START READ ",\"schedule\":true" SAYS ",\"ends\":\"indefinite\"" ZONE_END
    has_manual = true;
    manual     = (struct bridge_manual){.ends = BRIDGE_ENDS_NEVER};
    CHECK(is("zones/3", MANUAL "\n"));
    CHECK(is("zones", "{\"zones\":[" MANUAL "]}\n"));
    has_schedule[3] = BRIDGE_BUSY; /* the flash is not read yet */
    has_manual      = false;
    CHECK(is("zones/3", ZONE_START READ SAYS ZONE_END "\n"));
    has_schedule[3] = BRIDGE_OK;
    says_now.manual = says_now.on = says_now.c100_known = zones[2].heat = false; /* off has its frost protection */
    CHECK(is("zones/3", ZONE_START READ ",\"schedule\":true,\"on\":false,\"target\":500,\"follows\":true,\"scheduled\":{\"on\":false,\"target\":500}" ZONE_END "\n"));
    zones[9] = (struct bridge_zone){.used = true, .zone = 12, .measuring = BRIDGE_DEVICE_NONE, .name = "B"};
    has_schedule[12] = BRIDGE_OK;
    says_now.manual  = true;
    has_manual       = true;
    manual.ends      = BRIDGE_ENDS_NEXT;
    CHECK(strstr(api("zones/12"), "\"ends\":\"next\"") != NULL);
    CHECK(strstr(api("zones/12"), "\"command\"") == NULL && strstr(answer, "left_s") == NULL);
    /* A duration, whose rest runs by itself and is in no ETag; with no schedule too. */
    has_schedule[12] = BRIDGE_NO_SCHEDULE;
    manual           = (struct bridge_manual){.ends = 3600, .left_s = 3541};
    command          = BRIDGE_COMMAND_SENDING;
    CHECK(strstr(api("zones/12"),
                 "\"follows\":false,\"ends\":3600,\"left_s\":3541,\"command\":\"sending\"")
          != NULL);
    char tag[24], was[24];
    CHECK(sscanf(strstr(answer, "ETag: "), "ETag: %23s", was) == 1);
    manual.left_s = 0;
    CHECK(strstr(api("zones/12"), "\"left_s\":0,") != NULL);
    CHECK(sscanf(strstr(answer, "ETag: "), "ETag: %23s", tag) == 1 && strcmp(tag, was) == 0);
    command = BRIDGE_COMMAND_ARRIVED;
    CHECK(strstr(api("zones/12"), "\"command\":\"arrived\"") != NULL);
    CHECK(sscanf(strstr(answer, "ETag: "), "ETag: %23s", tag) == 1 && strcmp(tag, was) != 0);
    command = BRIDGE_COMMAND_GIVEN_UP;
    CHECK(strstr(api("zones/12"), "\"command\":\"given_up\"") != NULL);
    command          = BRIDGE_COMMAND_NOT_KNOWN;
    has_schedule[12] = BRIDGE_OK;
    has_manual       = false;
    CHECK(strstr(api("zones"), "\"controller\":\"XX0000000006\"},{\"id\":12,") != NULL);
    devices[5].battery[0] = 0;
    devices[5].flags |= BRIDGE_DEVICE_LOW;
    CHECK(strstr(api("devices/XX0000000005"), "\"battery\":0,\"low\":true") != NULL);
    devices[5].zone = 77; /* not a zone that there is */
    CHECK(strstr(api("devices/XX0000000005"), "\"zone\"") == NULL);

    /* What a device needs, waits for, and is set to. */
    present[63]      = true;
    devices[63].kind = BRIDGE_KIND_WALL;
    needs            = 0x7F;
    waits            = BRIDGE_WAIT_CONTROLLER_FULL;
    is_unplaced      = true;
    wall_rc          = BRIDGE_OK;
#define WALL_START "{\"id\":\"XX0000000063\",\"kind\":\"thermostat\",\"reach\":\"unknown\",\"heard_s\":4294967295,\"offset\":-1000,\"due\":true"
    CHECK(is("devices/XX0000000063", WALL_START ",\"needs\":[\"interface\",\"water_max\",\"hot_water\",\"reports\",\"controller\",\"place\",\"circuit\"],"
                                     "\"wait\":\"controller_full\",\"unplaced\":true,\"controls\":false,\"interface\":65535,\"water_max\":75}\n"));
    CHECK(strstr(api("devices/XX0000000005"), "controls") == NULL); /* a valve's say nothing */
    static const char *const WAITS[] = {[BRIDGE_WAIT_NOT_KNOWN] = "kind", [BRIDGE_WAIT_CONTROLLERS] = "controllers", [BRIDGE_WAIT_NO_ZONE] = "no_zone",
                                        [BRIDGE_WAIT_HOME_NOT_KNOWN] = "home"};
    for (unsigned i = 0; i < sizeof WAITS / sizeof WAITS[0]; i++) {
        char want[40];
        if (WAITS[i] != NULL) {
            waits = (enum bridge_wait)i;
            snprintf(want, sizeof want, "\"wait\":\"%s\"", WAITS[i]);
            CHECK(strstr(api("devices/XX0000000063"), want) != NULL);
        }
    }
    needs = 0;
    waits = BRIDGE_WAIT_NONE;
    is_unplaced = false;
    wall_rc = BRIDGE_NOT_KNOWN;
    CHECK(is("devices/XX0000000063", WALL_START ",\"needs\":[]}\n"));

    /* Hot water: a relay, and OpenTherm. */
    has_schedule[0] = BRIDGE_OK;
    says_now        = (struct bridge_schedule_now){.on = true, .c100_known = true, .c100 = 5500};
    water           = (struct bridge_hot_water){.used = true, .on = true, .reach = BRIDGE_REACH_HEARD, .target_c100 = 6000};
#define WATER_START "{\"name\":\"Hot water\""
    CHECK(is("hot_water", WATER_START ",\"schedule\":true,\"on\":true,\"follows\":true,\"scheduled\":{\"on\":true},\"reach\":\"heard\"}\n"));
    water.max_c100  = 6500;
    water.has_temp  = true;
    water.temp_c100 = 4810;
#define WATER_CAN ",\"min\":3000,\"max\":6500,\"tank\":"
    CHECK(is("hot_water", WATER_START WATER_CAN "false,\"temp\":4810,\"schedule\":true,\"on\":true,\"target\":6000,\"follows\":true,\"scheduled\":{\"on\":true,\"target\":5500},\"reach\":\"heard\"}\n"));
    water.on        = false;
    says_now.manual = has_manual = true;
    manual.ends                  = BRIDGE_ENDS_NEXT;
    hot_rc          = BRIDGE_OK;
#define WATER_ALL WATER_START ",\"device\":\"XX0000000063\"" WATER_CAN "true,\"temp\":4810,\"schedule\":true,\"on\":false,\"follows\":false,\"scheduled\":{\"on\":true,\"target\":5500},\"ends\":\"next\",\"reach\":\"heard\",\"control\":null}"
    CHECK(is("hot_water", WATER_ALL "\n"));
    has_manual = false;

    /* A new controller, and the zones that it could take. */
    question = 1u << 2 | 1u << 9;
    CHECK(is("devices/XX0000000063", WALL_START ",\"needs\":[],\"zones_to_take\":[3,12]}\n"));
    CHECK(strstr(api("devices/XX0000000005"), "zones_to_take") == NULL);
    question = 1u << 9;
    CHECK(is("devices/XX0000000063", WALL_START ",\"needs\":[],\"zones_to_take\":[12]}\n"));
    question = 0;

    /* The apps. The code for another one is for the owner alone. */
    CHECK(api("apps") != NULL && has("404"));
    has_apps = true;
    apps_n   = 0;
    CHECK(is("apps", "{\"name\":\"Matter\",\"list\":[]}\n"));
    apps[0] = (struct bridge_app){7, "Home \"1\""};
    apps[1] = (struct bridge_app){65535, ""};
    apps_n  = 2;
#define APPS_LIST ",\"list\":[{\"id\":7,\"name\":\"Home \\\"1\\\"\"},{\"id\":65535,\"name\":\"\"}]}"
    CHECK(is("apps", "{\"name\":\"Matter\"" APPS_LIST "\n"));
    window_s = 899;
    code     = "1234-567-8901";
    CHECK(strcmp(api("apps"), "{\"name\":\"Matter\",\"open_s\":899" APPS_LIST "\n") == 0);
    CHECK(strcmp(paged("apps"), "{\"name\":\"Matter\",\"open_s\":899,\"code\":\"1234-567-8901\"" APPS_LIST "\n") == 0);
    window_s = 0;
    has_apps = false;

    /* What is not there, and what cannot be done yet. */
    static const char *const NOT[] = {"zones/3/", "zones/3/x", "zones/3/schedule/", "zones/3/schedulex", "zones/4/schedule", "zones/0/schedule", "hot_water/", "hot_water/schedul", "devices/slot5", "", "Zones", "home", "zones?since=1", "zones/", "zones/4", "zones/03", "zones/3/", "zones/259", "devices/", "devices/XX0000000008",
                                      "devices/5", "zone", "bridge/x", "a_path_that_is_longer_than_any_that_there_is_0123456789"};
    for (unsigned i = 0; i < sizeof NOT / sizeof NOT[0]; i++) {
        CHECK(strcmp(api(NOT[i]), "{\"error\":\"not_found\"}\n") == 0 && has("404 Not Found"));
    }
    has_listener = is_listening = true;
    CHECK(strcmp(api("zones"), "{\"error\":\"listening\"}\n") == 0 && has("409 Conflict"));
    CHECK(strcmp(paged("zones"), "{\"error\":\"listening\"}\n") == 0 && has("409 Conflict"));
    CHECK(strstr(api("bridge"), "\"listening\":true") != NULL && has("200 OK"));
    has_listener = is_listening = false;
}

static uint32_t tag_get(void) {
    const char *t = strstr(answer, "ETag: W/\"");
    CHECK(t != NULL && t[17] == '"');
    snprintf(more, sizeof more, "If-None-Match: %.*s\r\n", 12, t + 6);
    return (uint32_t)strtoul(t + 9, NULL, 16);
}

/* The unlocked page asks for the same things in its own way, and nobody else does so. */
static void test_api_page(void) {
    page_unlock();
    CHECK(strstr(paged("zones"), "\"zones\":") != NULL && has("200 OK"));
    char other[33];
    memcpy(other, page_key, sizeof other);
    other[0] = other[0] == '0' ? '1' : '0';
    static const char WRONG[] = "{\"state\":\"locked\"}\n";
    ask("GET /api/v1/zones", HOST, other);
    CHECK(has("403") && has(WRONG) && !has("zones"));
    ask("GET /api/v1/zones", HOST, us.key); /* the other kind of key */
    CHECK(has("403") && has(WRONG) && !has("zones"));
    ask("GET /api/v1/zones", "evil.example", page_key);
    CHECK(has("403") && !has("zones") && !has("state"));
    ask("GET /api/v1/zones", HOST, "none");
    CHECK(has("403") && !has("zones") && !has("WWW-") && !has("state"));
    /* Both at once: the page's counts, and a wrong one gets nothing by the other. */
    char all[900];
    say(&us, "GET", ZONES_PATH);
    snprintf(all, sizeof all, "GET " ZONES_PATH " HTTP/1.1\r\nHost: " HOST "\r\nX-Bridge-Api: 1\r\nX-Config-Key: %s\r\n%s\r\n", other, said);
    ask_in(all, 50);
    CHECK(has("403") && has(WRONG) && !has("zones"));
    /* Its tag is that of its own text. */
    CHECK(paged("zones") != NULL && has("ETag: W/"));
    ask("POST /api/lock", HOST, page_key);
    paged("zones");
    CHECK(has("403") && has(WRONG) && !has("zones"));
    CHECK(api("zones") != NULL && has("200 OK")); /* a program does not care */
}

/* A week in the form of the API. */
static void test_api_week(void) {
    home_clear();
    zones[0] = (struct bridge_zone){.used = true, .zone = 3, .name = "Lounge"};
    zones[1] = (struct bridge_zone){.used = true, .zone = 4, .name = "Study"};
    CHECK(strcmp(api("zones/3/schedule"), "{\"error\":\"no_schedule\"}\n") == 0 && has("404 Not Found"));
    has_schedule[3] = BRIDGE_BUSY;
    CHECK(strcmp(api("zones/3/schedule"), "{\"error\":\"busy\"}\n") == 0 && has("503 Service Unavailable\r\nRetry-After: 1\r\n"));
    has_schedule[3] = BRIDGE_NOT_KEPT;
    CHECK(strcmp(api("zones/3/schedule"), "{\"error\":\"not_kept\"}\n") == 0 && has("409"));
    has_schedule[0] = has_schedule[3] = has_schedule[4] = BRIDGE_OK;
    uint8_t *w = week;
    *w++       = 0x1F;
    *w++       = 3;
    bridge_schedule_block_put(w, 0, 170);
    bridge_schedule_block_put(w + 3, 390, 205);
    bridge_schedule_block_put(w + 6, 1439, 0);
    w += 9;
    *w++ = 0x60;
    *w++ = 1;
    bridge_schedule_block_put(w, 0, 190);
    week_n = 16;
#define WEEK "\"week\":[{\"days\":[\"mon\",\"tue\",\"wed\",\"thu\",\"fri\"],\"blocks\":[{\"from\":\"00:00\",\"on\":true,\"target\":1700}," \
             "{\"from\":\"06:30\",\"on\":true,\"target\":2050},{\"from\":\"23:59\",\"on\":false,\"target\":500}]}," \
             "{\"days\":[\"sat\",\"sun\"],\"blocks\":[{\"from\":\"00:00\",\"on\":true,\"target\":1900}]}]}\n"
    CHECK(is("zones/3/schedule", "{\"ends\":\"indefinite\"," WEEK));
    CHECK(is("zones/4/schedule", "{\"ends\":5400," WEEK));
    const unsigned was = week_reads;
    api("zones/4/schedule");
    CHECK_EQ(week_reads, was + 1u); /* once for all its pieces */
    const uint32_t tag = tag_get();
    CHECK(*api("zones/4/schedule") == '\0' && has("304") && tag_get() == tag);
    week[4]++;
    CHECK(api("zones/4/schedule") != NULL && has("200 OK"));
    more[0] = '\0';

    /* The hot water: a relay has no target, OpenTherm has one while it is on. */
    week[0] = 0x7F;
    week[1] = 2;
    bridge_schedule_block_put(week + 2, 0, 0);
    bridge_schedule_block_put(week + 5, 360, 550);
    week_n = 8;
#define EVERY "{\"ends\":\"next\",\"week\":[{\"days\":[\"mon\",\"tue\",\"wed\",\"thu\",\"fri\",\"sat\",\"sun\"],\"blocks\":[{\"from\":\"00:00\",\"on\":false},{\"from\":\"06:00\",\"on\":true"
    CHECK(is("hot_water/schedule", EVERY "}]}]}\n"));
    water.max_c100 = 6500;
    CHECK(is("hot_water/schedule", EVERY ",\"target\":5500}]}]}\n"));

    /* The longest. */
    for (unsigned d = 0; d < 7u; d++) {
        week[d * 38u]      = (uint8_t)(1u << d);
        week[d * 38u + 1u] = 12;
        for (unsigned i = 0; i < 12u; i++) {
            bridge_schedule_block_put(week + d * 38u + 2u + 3u * i, 120u * i, 205);
        }
    }
    week_n         = BRIDGE_SCHEDULE_MAX;
    const char *s  = api("zones/3/schedule");
    unsigned    n  = 0;
    const size_t k = strlen(s);
    CHECK(has("200 OK") && strstr(s, "{\"from\":\"22:00\",\"on\":true,\"target\":2050}]},{\"days\":[\"tue\"],") != NULL);
    CHECK(strcmp(s + k - 6, "}]}]}\n") == 0);
    while ((s = strstr(s, "{\"from\"")) != NULL) {
        n++;
        s++;
    }
    CHECK_EQ(n, 84);
    printf("test_config_page: the longest week is %u bytes\n", (unsigned)k);
}

static void test_api_tag(void) {
    uint32_t tags[8];
    unsigned n = 0;
    more[0]    = '\0';
    api("zones");
    CHECK(has("200 OK"));
    tags[n++] = tag_get();
    told      = true;
    for (unsigned i = 0; i < 2u; i++) {
        CHECK(*api("zones") == '\0' && has("304 Not Modified"));
        CHECK_EQ(tag_get(), tags[0]);
    }
    CHECK(api("devices") != NULL && has("200 OK"));
    (void)tag_get();
    heard_ago = 5; /* that it was heard again is no change */
    CHECK(api("devices") != NULL && has("304"));
    heard_ago = UINT32_MAX;
    CHECK(api("zones") != NULL && has("200 OK"));
    CHECK_EQ(tag_get(), tags[0]);
    /* Each thing that changes. */
    zones[2].temp_c100++;
    CHECK(api("zones") != NULL && has("200 OK"));
    tags[n++] = tag_get();
    zones[2].name[0] = 'M';
    CHECK(api("zones") != NULL && has("200 OK"));
    tags[n++] = tag_get();
    zones[2].reach = BRIDGE_REACH_QUIET;
    CHECK(api("zones") != NULL && has("200 OK"));
    tags[n++] = tag_get();
    says_now.c100++;
    CHECK(api("zones") != NULL && has("200 OK"));
    tags[n++] = tag_get();
    for (unsigned i = 0; i < n; i++) {
        for (unsigned k = 0; k < i; k++) {
            CHECK(tags[i] != tags[k]);
        }
    }
    CHECK(api("zones") != NULL && has("304"));
    CHECK(api("devices") != NULL && has("200 OK")); /* that of another */
    static const char *const OTHERS[] = {"*", "\"\"", "W/\"0\"", "\"0123456g\"", "\"012345678\"", "\"", ""};
    for (unsigned i = 0; i < sizeof OTHERS / sizeof OTHERS[0]; i++) {
        snprintf(more, sizeof more, "If-None-Match: %s\r\n", OTHERS[i]);
        CHECK(api("zones") != NULL && has("200 OK"));
    }
    more[0] = '\0';

    /* It changes while it is sent, and maybe back again, before any piece. Each piece may be made
     * twice, as the network had no room for it. If something else was sent, its tag is not good. */
    char     text[1000];
    unsigned pieces = 1, wrong = 0, right = 0;
    more[0]            = '\0';
    zones[2].temp_c100 = 2051;
    CHECK(api("zones") != NULL);
    (void)tag_get();
    CHECK(api("zones") != NULL && has("304"));
    more[0] = '\0';
    for (unsigned from = 1; from <= pieces; from++) {
        for (unsigned to = from; to <= pieces + 1u; to++) {
          for (unsigned mode = 0; mode < 3u; mode++) { /* it changes both times, the first or the second */
            char                       piece[PAGE_OUT_MAX];
            struct config_page_request r = {0};
            unsigned                   at = 0, no = 0;
            say(&us, "GET", ZONES_PATH);
            snprintf(text, sizeof text, "GET " ZONES_PATH " HTTP/1.1\r\nHost: " HOST "\r\nX-Bridge-Api: 1\r\n%s\r\n", said);
            CHECK(config_page_input(&r, (const uint8_t *)text, strlen(text)));
            size_t all = 0;
            for (;; no++) {
                const bool is_in   = no >= from && no < to;
                unsigned   again   = at;
                zones[2].temp_c100 = (int16_t)(2051 + (is_in && mode != 2u));
                (void)config_page_next(&r, &again, piece);
                zones[2].temp_c100 = (int16_t)(2051 + (is_in && mode != 1u));
                const size_t k = config_page_next(&r, &at, piece);
                if (k == 0) {
                    break;
                }
                memcpy(answer + all, piece, k);
                all += k;
            }
            pieces = no;
            answer[all] = '\0';
            zones[2].temp_c100 = 2051;
            CHECK(has("200 OK"));
            const bool is_other = strstr(answer, "\"temp\":2052") != NULL;
            (void)tag_get();
            CHECK(api("zones") != NULL && has(is_other ? "200 OK" : "304"));
            wrong += is_other;
            right += !is_other;
            more[0] = '\0';
          }
        }
    }
    CHECK(wrong != 0 && right != 0);

    /* HTTP/1.0 has no pieces with a length. */
    say(&us, "GET", ZONES_PATH);
    snprintf(text, sizeof text, "GET " ZONES_PATH " HTTP/1.0\r\nHost: " HOST "\r\nX-Bridge-Api: 1\r\n%s\r\n", said);
    ask_in(text, 50);
    CHECK(has("200 OK") && !has("chunked") && strncmp(body(), "{\"zones\":[{", 11) == 0);
}

/* The longest names and numbers, everywhere: no piece is cut off. */
static void test_api_full(void) {
    home_clear();
    now_rc   = BRIDGE_OK;
    says_now = (struct bridge_schedule_now){.on = true, .c100_known = true, .c100 = 2500, .manual = true};
    has_manual = true;
    manual     = (struct bridge_manual){.ends = BRIDGE_ENDS_MAX_S, .left_s = BRIDGE_ENDS_MAX_S};
    command    = BRIDGE_COMMAND_GIVEN_UP;
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        zones[i] = (struct bridge_zone){.used = true, .zone = (uint8_t)(84u + i), .heat = true, .target_c100 = 2500, .temp_c100 = INT16_MIN,
                                        .humidity_p100 = UINT16_MAX, .demand = 100, .flags = 0xFF, .measuring = 63, .reach = BRIDGE_REACH_QUIET};
        memset(zones[i].name, '"', BRIDGE_ZONE_NAME_MAX - 1u);
        has_schedule[84u + i] = BRIDGE_OK;
    }
    has_schedule[0] = BRIDGE_OK;
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        present[i] = true;
        devices[i] = (struct bridge_device){.zone = (uint8_t)(84u + i % 16u), .kind = BRIDGE_KIND_WALL, .flags = 0xFF, .temp_c100 = INT16_MIN,
                                            .humidity_p100 = UINT16_MAX, .battery = {255, 255}, .demand = 100};
    }
    water = (struct bridge_hot_water){.used = true, .on = true, .max_c100 = 6500, .target_c100 = 6500, .temp_c100 = INT16_MIN, .has_temp = true};
    hot_rc = wall_rc = controller_rc = BRIDGE_OK;
    controller = 62;
    needs = 0x7F;
    waits = BRIDGE_WAIT_CONTROLLER_FULL;
    is_unplaced = is_new = has_rule = has_time = has_listener = has_apps = true;
    rule = "ABCDEFGHIJ-12:34ABCDEFGHI-12:34,M10.5.0/12,M12.";
    question = 0xFFFF;
    window_s = 899;
    apps_n = BRIDGE_APPS_MAX;
    for (unsigned i = 0; i < BRIDGE_APPS_MAX; i++) {
        apps[i].id = 65535;
        memset(apps[i].name, '\\', sizeof apps[i].name - 1u);
    }
    longest_piece = 0;
    static const char *const ALL[] = {"bridge", "zones", "devices", "hot_water", "apps"};
    /* The bridge has its key; the hot water, what is scheduled; the apps, each app. */
    static const unsigned ENDS[] = {2, 1u + 2u * 16u, 1u + 64u, 2, 1u + BRIDGE_APPS_MAX};
    for (unsigned i = 0; i < 5u; i++) {
        unsigned    ends = 0, open = 0;
        const char *s = paged(ALL[i]);
        printf("test_config_page: the longest %s: %u bytes\n", ALL[i], (unsigned)strlen(s));
        for (const char *p = s; *p; p++) {
            if (*p == '"') {
                for (p++; *p != '"'; p++) {
                    p += *p == '\\';
                }
            }
            open += *p == '{';
            ends += *p == '}';
        }
        CHECK_EQ(open, ends);
        json_check(s);
        CHECK_EQ(ends, ENDS[i]);
    }
    printf("test_config_page: the longest piece: %u bytes\n", longest_piece);
    CHECK(longest_piece < PAGE_PIECE_MAX - 1u);
    has_manual = false;
    command    = BRIDGE_COMMAND_NOT_KNOWN;
    /* The lists have the first and the last of theirs. */
    const char *s = paged("devices");
    CHECK(strstr(s, "[{\"id\":\"XX0000000000\"") != NULL && strstr(s, "},{\"id\":\"XX0000000063\"") != NULL);
    s = paged("zones");
    CHECK(strstr(s, "[{\"id\":84,") != NULL && strstr(s, "},{\"id\":99,") != NULL);
    has_listener = has_apps = false;
}

static void test_api(void) {
    test_api_key();
    test_api_refused();
    test_api_many();
    test_api_reads();
    test_api_tag();
    test_api_page();
    test_api_week();
    test_api_full();
}
