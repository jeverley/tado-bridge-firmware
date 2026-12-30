/* The API's changes (docs/integration-api.md "Step 3: changes"), part of test_config_page.c: what
 * each request does and when it is refused, and the JSON reader under it. */
#include "config/config_edit.h"
#include "config/config_json.h"

/* --- The reader --------------------------------------------------------------------------- */
static char told_is[400];
static bool json_told(void *to, enum json_is is, const char *text, int32_t v) {
    const size_t n = strlen(told_is);
    CHECK(to == &told_is && n < sizeof told_is - 80u);
    if (text == NULL) {
        strcat(told_is, "?");
    } else if (is == JSON_NAME || is == JSON_STRING) {
        sprintf(told_is + n, is == JSON_NAME ? "%s:" : "'%s'", text);
    } else if (is == JSON_NUMBER) {
        sprintf(told_is + n, "%d", v);
    } else {
        sprintf(told_is + n, "%c", "{}[]...tf0"[is]);
    }
    return true;
}
/* What it found, with "!" if it is no JSON or not whole. */
static const char *json_read(const char *s) {
    struct config_json j  = {0};
    enum json_state    at = JSON_GOES_ON;
    told_is[0]            = '\0';
    for (; *s && at == JSON_GOES_ON; s++) {
        at = config_json_put(&j, *s, json_told, &told_is);
    }
    if (at != JSON_GOES_ON || !config_json_is_whole(&j)) {
        strcat(told_is, "!");
    }
    return told_is;
}

static void test_json(void) {
    static const struct {
        const char *text, *want;
    } ALL[] = {
        {"{}", "{}"},
        {" { \t\r\n} \n", "{}"},
        {"[]", "[]"},
        {"{\"a\":1,\"b\":[true,false,null,-20,0,-0]}", "{a:1b:[tf0-2000]}"},
        {"{\"a\" : { \"b\" : [ [ ] , { } ] } }", "{a:{b:[[]{}]}}"},
        {"[999999,-999999,1000000,1.0,2050e0,1E+2,1e-2,0.5]", "[999999-999999??????]"},
        {"[\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"]", "['\"\\/\b\f\n\r\t']"},
        {"[\"\\u00fc\\u20AC\\ud83D\\uDE00\\u0041\"]",
         "['\xC3\xBC\xE2\x82\xAC\xF0\x9F\x98\x80"
         "A']"},
        {"[\"K\xC3\xBC"
         "che\"]",
         "['K\xC3\xBC"
         "che']"},
        {"[\"\\u0000\",\"a\"]", "[?'a']"},
        {"[\"0123456789012345678901234567890123456789012345678901234\"]",
         "['0123456789012345678901234567890123456789012345678901234']"},
        {"[\"01234567890123456789012345678901234567890123456789012345\",\"b\"]", "[?'b']"},
        {"[[[[[[[[1]]]]]]]]", "[[[[[[[[1]]]]]]]]"},
        /* None. */
        {"", "!"},
        {"{", "{!"},
        {"{]", "{!"},
        {"[}", "[!"},
        {"[1,]", "[1!"},
        {"{\"a\":1,}", "{a:1!"},
        {"{,}", "{!"},
        {"[,1]", "[!"},
        {"{\"a\"}", "{a:!"},
        {"{\"a\":}", "{a:!"},
        {"{\"a\" 1}", "{a:!"},
        {"{a:1}", "{!"},
        {"{1:1}", "{!"},
        {"{'a':1}", "{!"},
        {"[1 2]", "[1!"},
        {"{}{}", "{}!"},
        {"{},", "{}!"},
        {"{} x", "{}!"},
        {"[]]", "[]!"},
        {"]", "!"},
        {",", "!"},
        {":", "!"},
        {"[01]", "[!"},
        {"[-]", "[!"},
        {"[+1]", "[!"},
        {"[1.]", "[!"},
        {"[.5]", "[!"},
        {"[1e]", "[!"},
        {"[1e+]", "[!"},
        {"[--1]", "[!"},
        {"[1-1]", "[!"},
        {"[True]", "[!"},
        {"[tru]", "[!"},
        {"[truefalse]", "[!"},
        {"[nul]", "[!"},
        {"[NaN]", "[!"},
        {"[a]", "[!"},
        {"[\"\\x\"]", "[!"},
        {"[\"\\u12g4\"]", "[!"},
        {"[\"\\u12\"]", "[!"},
        {"[\"\\ud83d\"]", "[!"},
        {"[\"\\ud83dx\"]", "[!"},
        {"[\"\\ud83d\\n\"]", "[!"},
        {"[\"\\ude00\"]", "[!"},
        {"[\"\\ud83d\\ud83d\"]", "[!"},
        {"[\"\\ud83d\\u0041\"]", "[!"},
        {"[\"a", "[!"},
        {"[\"a\n\"]", "[!"},
        {"[\"a\\", "[!"},
        {"[[[[[[[[[1]]]]]]]]]", "[[[[[[[[!"},
        {"\"a", "!"},
        {"5", "!"},
        {"[1", "[!"},
        {"{\"a\":1", "{a:!"},
        {"/**/{}", "!"},
        {"\xEF\xBB\xBF{}", "!"},
    };
    for (unsigned i = 0; i < sizeof ALL / sizeof ALL[0]; i++) {
        const char *got = json_read(ALL[i].text);
        if (strcmp(got, ALL[i].want) != 0) {
            printf("%s: %s, want %s\n", ALL[i].text, got, ALL[i].want);
        }
        CHECK(strcmp(got, ALL[i].want) == 0);
    }
}

/* --- A request ------------------------------------------------------------------------------- */
static const char *
sent_body(const char *method, const char *path, const char *text, bool owner, size_t step_n) {
    static char all[9500];
    const char *headers = owner ? "X-Config-Key: " : "X-Bridge-Api: 1\r\n";
    char        full[80];
    snprintf(full, sizeof full, "/api/v1/%s", path);
    for (unsigned i = 0; i < 2u; i++) {
        if (!owner) {
            say(&us, method, full);
        }
        snprintf(all,
                 sizeof all,
                 "%s %s HTTP/1.1\r\nHost: " HOST "\r\n%s%s%s",
                 method,
                 full,
                 headers,
                 owner ? page_key : said,
                 owner ? "\r\n" : "");
        if (text != NULL) {
            snprintf(all + strlen(all),
                     sizeof all - strlen(all),
                     "Content-Type: application/json\r\nContent-Length: %u\r\n",
                     (unsigned)strlen(text));
        }
        strcat(all, "\r\n");
        strcat(all, text != NULL ? text : "");
        ask_in(all, step_n);
        if (!has("401")) {
            break;
        }
        nonce_take(&us);
    }
    CHECK(!keeps);
    const char *at = strstr(answer, "\r\n\r\n");
    return at != NULL ? at + 4 : answer;
}
/* What is made, once, whoever asks and however it comes in. */
static bool makes(const char *method, const char *path, const char *text, const char *want) {
    static const size_t STEPS[] = {1, 7, 10000};
    for (unsigned owner = 0; owner < 2u; owner++) {
        for (unsigned i = 0; i < 3u; i++) {
            made[0]         = '\0';
            const char *got = sent_body(method, path, text, owner, STEPS[i]);
            if (strcmp(made, want) != 0 || *got != '\0'
                || strcmp(answer, "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n") != 0) {
                printf("%s %s %s\nmade %s\nwant %s\n%s\n",
                       method,
                       path,
                       text != NULL ? text : "",
                       made,
                       want,
                       answer);
                made[0] = '\0';
                return false;
            }
        }
    }
    made[0] = '\0';
    return true;
}
/* Refused with nothing made. */
static bool refuses(
    const char *method, const char *path, const char *text, const char *status, const char *word) {
    char want[60], start[60];
    snprintf(want, sizeof want, "{\"error\":\"%s\"}\n", word);
    snprintf(start, sizeof start, "HTTP/1.1 %s ", status);
    made[0]         = '\0';
    const char *got = sent_body(method, path, text, false, 11);
    if (made[0] != '\0' || strcmp(got, want) != 0 || strncmp(answer, start, strlen(start)) != 0) {
        printf("%s %s %s\nmade %s\nwant %s %s\n%s\n",
               method,
               path,
               text != NULL ? text : "",
               made,
               status,
               word,
               answer);
        made[0] = '\0';
        return false;
    }
    return true;
}

static void edit_home(void) {
    home_clear();
    zones[0]   = (struct bridge_zone){.used = true, .zone = 3, .name = "Lounge"};
    zones[1]   = (struct bridge_zone){.used = true, .zone = 99, .name = "Study"};
    present[5] = present[63] = true;
    has_listener = has_apps = true;
    apps[0]                 = (struct bridge_app){7, "One"};
    apps[1]                 = (struct bridge_app){65535, "Two"};
    apps_n                  = 2;
    water                   = (struct bridge_hot_water){.used = true};
    says                    = BRIDGE_OK;
    made[0]                 = '\0';
}
#define FIVE "devices/XX0000000005"

static void test_edit_each(void) {
    edit_home();
    CHECK(makes("PATCH",
                "zones/3",
                "{\"name\":\"K\\u00fcche \\\"2\\\"\"}",
                "name 3 K\xC3\xBC"
                "che \"2\""));
    CHECK(
        makes("PATCH", "zones/99", " {\n \"measuring\" : \"XX0000000005\" } \n", "measuring 99 5"));
    CHECK(makes("PATCH", "zones/3", "{\"controller\":\"XX0000000063\"}", "controller 3 63"));
    CHECK(makes("PATCH", "zones/3", "{\"controller\":null}", "controller 3 255"));
    CHECK(makes("PATCH", "zones/3", "{\"new\":false}", "done 3"));
    CHECK(makes("PATCH", FIVE, "{\"zone\":99}", "zone 5 99"));
    CHECK(makes("PATCH", FIVE, "{\"offset\":-150}", "offset 5 -150"));
    CHECK(makes("PATCH", FIVE, "{\"controls\":true}", "controls 5 1"));
    CHECK(makes("PATCH", FIVE, "{\"controls\":false}", "controls 5 0"));
    CHECK(makes("PATCH", FIVE, "{\"interface\":71}", "interface 5 71"));
    CHECK(makes("PATCH", FIVE, "{\"water_max\":0}", "water 5 0"));
    CHECK(makes("PATCH", FIVE, "{\"take_zones\":true}", "question 5 1"));
    CHECK(makes("PATCH", FIVE, "{\"take_zones\":false}", "question 5 0"));
    CHECK(makes("DELETE", FIVE, NULL, "remove 5"));
    CHECK(makes("DELETE", FIVE, "", "remove 5"));
    CHECK(makes("DELETE", FIVE, "{}", "remove 5"));
    CHECK(makes("PATCH", "hot_water", "{\"name\":\"Tank\"}", "hot name Tank"));
    CHECK(makes("PATCH", "hot_water", "{\"device\":\"XX0000000063\"}", "hot 63"));
    CHECK(makes("PATCH", "hot_water", "{\"device\":null}", "hot 255"));
    CHECK(makes("PATCH", "hot_water", "{\"control\":\"XX0000000005\"}", "hot control 5"));
    CHECK(makes("PATCH", "hot_water", "{\"control\":null}", "hot control 255"));
    CHECK(makes("PATCH",
                "bridge",
                "{\"time_zone\":\"<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45\"}",
                "time zone <+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45"));
    saved = false; /* it would be lost with the restart */
    CHECK(refuses("PATCH", "bridge", "{\"listening\":true}", "503", "busy"));
    saved = true;
    CHECK(makes("PATCH", "bridge", "{\"listening\":true}", "listen 1"));
    CHECK(makes("PATCH", "bridge", "{\"listening\":false}", "listen 0"));
    CHECK(makes("DELETE", "listener/key", NULL, "forget"));
    CHECK(makes("DELETE", "apps/7", NULL, "app remove 7"));
    CHECK(makes("DELETE", "apps/65535", NULL, "app remove 65535"));
    CHECK(makes("DELETE", "apps/window", NULL, "app close"));
    has_schedule[0] = has_schedule[3] = BRIDGE_OK;
    CHECK(makes("PATCH", "zones/3/schedule", "{\"ends\":\"indefinite\"}", "ends 3 never"));
    CHECK(makes("PATCH", "hot_water/schedule", "{\"ends\":\"next\"}", "ends 0 next"));
    CHECK(makes("DELETE", "zones/3/schedule", NULL, "clear 3"));
    CHECK(makes("DELETE", "hot_water/schedule", NULL, "clear 0"));
    CHECK(makes("PATCH", "zones/3/schedule", "{\"ends\":60}", "ends 3 60"));
    CHECK(makes("PATCH", "zones/3/schedule", "{\"ends\":86400}", "ends 3 86400"));
    CHECK(makes("DELETE", "zones/3/manual", NULL, "follow 3"));
    CHECK(makes("DELETE", "hot_water/manual", NULL, "follow 0"));
    /* To follow a schedule there must be one. That it was not sent has no reason. */
    has_schedule[3] = BRIDGE_NO_ZONE;
    CHECK(refuses("DELETE", "zones/3/manual", NULL, "409", "no_zone"));
    has_schedule[3] = BRIDGE_NO_SCHEDULE;
    CHECK(refuses("DELETE", "zones/3/manual", NULL, "404", "no_schedule"));
    can_end = true; /* but one with a duration ends */
    CHECK(makes("DELETE", "zones/3/manual", NULL, "end 3"));
    can_end         = false;
    has_schedule[3] = BRIDGE_BUSY; /* only when its manual change ends is not read yet */
    CHECK(makes("DELETE", "zones/3/manual", NULL, "follow 3"));
    says = BRIDGE_INVALID;
    (void)sent_body("DELETE", "zones/3/manual", NULL, true, 9);
    CHECK(strcmp(made, "follow 3") == 0 && has(BRIDGE_SEND ? "503" : "not_here"));
    made[0] = '\0';
    says = BRIDGE_OK;
    told = false; /* a device without a serial yet */
    CHECK(makes("DELETE", "devices/slot5", NULL, "remove 5"));
    told = true;

    /* A new zone, with its two in any order. */
    for (unsigned owner = 0; owner < 2u; owner++) {
        CHECK(
            strcmp(sent_body(
                       "POST", "zones", "{\"device\":\"XX0000000005\",\"name\":\"New\"}", owner, 9),
                   "{\"id\":12}\n")
            == 0);
        CHECK(has("HTTP/1.1 201 Created\r\nContent-Type: application/json\r\n")
              && strcmp(made, "create New 5") == 0);
        made[0] = '\0';
    }
    CHECK(refuses("POST", "zones", "{\"name\":\"New\"}", "400", "invalid"));
    CHECK(refuses("POST", "zones", "{\"device\":\"XX0000000005\"}", "400", "invalid"));
    CHECK(refuses(
        "POST", "zones", "{\"device\":\"XX0000000009\",\"name\":\"New\"}", "409", "no_device"));
}

/* A change by hand. */
static void test_edit_manual(void) {
    static const char Z[] = "zones/3/manual", W[] = "hot_water/manual";
    edit_home();
    now_rc          = BRIDGE_OK;
    has_schedule[3] = has_schedule[0] = BRIDGE_OK;
    CHECK(makes("PUT", Z, "{\"on\":true,\"target\":2100}", "target 3 2100 default"));
    CHECK(makes("PUT", Z, "{\"ends\":3600,\"target\":500,\"on\":true}", "target 3 500 3600"));
    CHECK(makes("PUT", Z, "{\"on\":true,\"target\":2500,\"ends\":\"next\"}", "target 3 2500 next"));
    CHECK(makes("PUT", Z, "{\"on\":false,\"ends\":\"indefinite\"}", "mode 3 0 never"));
    CHECK(makes("PUT", Z, "{\"on\":false}", "mode 3 0 default"));
    CHECK(makes("PUT", W, "{\"on\":true,\"ends\":60}", "water 0 1 60"));
    CHECK(makes("PUT", W, "{\"on\":false,\"ends\":86400}", "water 0 0 86400"));
    CHECK(refuses("PUT", W, "{\"on\":true,\"target\":5000}", "400", "invalid"));
    water.max_c100 = 6500;
    CHECK(makes("PUT", W, "{\"on\":true,\"target\":3000}", "target 0 3000 default"));
    CHECK(makes("PUT", W, "{\"on\":true,\"target\":6500}", "target 0 6500 default"));
    CHECK(refuses("PUT", W, "{\"on\":true,\"target\":6501}", "400", "invalid"));
    CHECK(refuses("PUT", W, "{\"on\":true,\"target\":2999}", "400", "invalid"));
    CHECK(refuses("PUT", W, "{\"on\":true}", "400", "invalid"));
    static const char *const INVALID[] = {"{}",
                                          "{\"on\":true}",
                                          "{\"target\":2100}",
                                          "{\"ends\":3600}",
                                          "{\"target\":2100,\"ends\":3600}",
                                          "{\"on\":false,\"target\":2100}",
                                          "{\"on\":true,\"target\":499}",
                                          "{\"on\":true,\"target\":2501}",
                                          "{\"on\":true,\"target\":67636}",
                                          "{\"on\":true,\"target\":21.5}",
                                          "{\"on\":true,\"target\":null}",
                                          "{\"on\":1,\"target\":2100}",
                                          "{\"on\":true,\"target\":2100,\"ends\":3601}",
                                          "{\"on\":true,\"target\":2100,\"ends\":\"changed\"}",
                                          "{\"on\":true,\"on\":true,\"target\":2100}",
                                          "{\"on\":true,\"target\":2100,\"week\":[]}"};
    for (unsigned i = 0; i < sizeof INVALID / sizeof INVALID[0]; i++) {
        CHECK(refuses("PUT", Z, INVALID[i], "400", "invalid"));
    }
    /* With no schedule there is no next change. */
    has_schedule[3] = BRIDGE_NO_SCHEDULE;
    CHECK(refuses("PUT", Z, "{\"on\":false,\"ends\":\"next\"}", "409", "no_schedule"));
    CHECK(makes("PUT", Z, "{\"on\":false,\"ends\":600}", "mode 3 0 600"));
    CHECK(makes("PUT", Z, "{\"on\":false}", "mode 3 0 default"));
    has_schedule[3] = BRIDGE_NO_ZONE;
    CHECK(refuses("PUT", Z, "{\"on\":false}", "409", "no_zone"));
    /* Not sent: this build sends none, its devices have not reported, or the queue is full. */
    has_schedule[3] = BRIDGE_OK;
    now_rc          = BRIDGE_NOT_KNOWN;
    if (BRIDGE_SEND) {
        CHECK(refuses("PUT", Z, "{\"on\":false}", "409", "not_known"));
    }
    now_rc = BRIDGE_OK;
    says   = BRIDGE_INVALID;
    (void)sent_body("PUT", Z, "{\"on\":false}", true, 9);
    CHECK(strcmp(made, "mode 3 0 default") == 0);
    CHECK(has(BRIDGE_SEND ? "503" : "409") && has(BRIDGE_SEND ? "busy" : "not_here"));
    made[0] = '\0';
    says    = BRIDGE_OK;
}

static void test_edit_refused(void) {
    static const char *const INVALID[][2] = {
        {"zones/3", "{}"},
        {"zones/3", "[]"},
        {"zones/3", "{\"nam\":\"A\"}"},
        {"zones/3", "{\"name\":5}"},
        {"zones/3", "{\"name\":null}"},
        {"zones/3", "{\"name\":{}}"},
        {"zones/3", "{\"name\":\"A\",\"name\":\"B\"}"},
        {"zones/3", "{\"name\":\"A\",\"new\":false}"},
        {"zones/3", "{\"name\":\"A\\u0000\"}"},
        {"zones/3", "{\"name\":\"0123456789012345678901234567890123456789012345678\"}"},
        {"zones/3", "{\"name\":\"0123456789012345678901234567890123456789012345678901234567890\"}"},
        {"zones/3", "{\"measuring\":null}"},
        {"zones/3", "{\"measuring\":5}"},
        {"zones/3", "{\"new\":true}"},
        {"zones/3", "{\"offset\":5}"},
        {"zones/3", "{\"controller\":false}"},
        {"zones/3", "{\"on\":true}"},
        {FIVE, "{\"zone\":0}"},
        {FIVE, "{\"zone\":100}"},
        {FIVE, "{\"zone\":\"3\"}"},
        {FIVE, "{\"zone\":null}"},
        {FIVE, "{\"zone\":3.0}"},
        {FIVE, "{\"offset\":32768}"},
        {FIVE, "{\"offset\":-32769}"},
        {FIVE, "{\"offset\":0.5}"},
        {FIVE, "{\"controls\":1}"},
        {FIVE, "{\"controls\":\"yes\"}"},
        {FIVE, "{\"interface\":65536}"},
        {FIVE, "{\"interface\":-1}"},
        {FIVE, "{\"water_max\":256}"},
        {FIVE, "{\"take_zones\":null}"},
        {"bridge", "{\"listening\":\"yes\"}"},
        {"bridge", "{\"time_zone\":null}"},
        {"zones/3/schedule", "{\"ends\":\"never\"}"},
        {"zones/3/schedule", "{\"ends\":\"changed\"}"},
        {"zones/3/schedule", "{\"ends\":\"3600\"}"},
        {"zones/3/schedule", "{\"ends\":0}"},
        {"zones/3/schedule", "{\"ends\":-60}"},
        {"zones/3/schedule", "{\"ends\":59}"},
        {"zones/3/schedule", "{\"ends\":90}"},
        {"zones/3/schedule", "{\"ends\":86460}"},
        {"zones/3/schedule", "{\"ends\":null}"},
        {"zones/3/schedule", "{\"ends\":true}"},
        {"zones/3/schedule", "{\"week\":[]}"}};
    edit_home();
    has_schedule[3] = BRIDGE_OK;
    for (unsigned i = 0; i < sizeof INVALID / sizeof INVALID[0]; i++) {
        CHECK(refuses("PATCH", INVALID[i][0], INVALID[i][1], "400", "invalid"));
    }
    CHECK(refuses("DELETE", FIVE, "{\"a\":1}", "400", "invalid"));
    static const char *const NOT_JSON[] = {"",
                                           "{",
                                           "{\"name\":\"A\"",
                                           "{\"name\":\"A\"}}",
                                           "name=A",
                                           "{\"name\":\"A\"} x",
                                           "{'name':'A'}",
                                           "{\"name\":\"\\ud83d\"}"};
    for (unsigned i = 0; i < sizeof NOT_JSON / sizeof NOT_JSON[0]; i++) {
        CHECK(refuses("PATCH", "zones/3", NOT_JSON[i], "400", "not_json"));
    }
    CHECK(refuses("PATCH", "zones/3", NULL, "400", "not_json"));

    /* A device that is not there: in the path, and in the body. */
    CHECK(refuses("PATCH", "devices/XX0000000009", "{\"zone\":3}", "404", "not_found"));
    CHECK(refuses("PATCH", "zones/3", "{\"controller\":\"XX0000000009\"}", "409", "no_device"));
    CHECK(refuses("PATCH", "zones/3", "{\"measuring\":\"\"}", "409", "no_device"));
    CHECK(refuses("PATCH", "zones/4", "{\"name\":\"A\"}", "404", "not_found"));
    CHECK(refuses("DELETE", "apps/8", NULL, "404", "not_found"));
    CHECK(refuses("DELETE", "apps/07", NULL, "404", "not_found"));
    has_apps = has_listener = false;
    CHECK(refuses("DELETE", "apps/7", NULL, "404", "not_found"));
    CHECK(refuses("DELETE", "apps/window", NULL, "404", "not_found"));
    CHECK(refuses("DELETE", "listener/key", NULL, "404", "not_found"));
    CHECK(refuses("PATCH", "bridge", "{\"listening\":true}", "409", "not_here"));
    edit_home();

    /* What each path takes. */
    static const struct {
        const char *path, *method, *allow;
    } METHODS[] = {
        {"bridge", "DELETE", "GET, PATCH"},
        {"zones", "PATCH", "GET, POST"},
        {"zones/3", "PUT", "GET, PATCH"},
        {"devices", "POST", "GET"},
        {FIVE, "POST", "GET, PATCH, DELETE"},
        {"hot_water", "DELETE", "GET, PATCH"},
        {"zones/3/schedule", "POST", "GET, PATCH, PUT, DELETE"},
        {"hot_water/schedule", "OPTIONS", "GET, PATCH, PUT, DELETE"},
        {"zones/3/manual", "GET", "PUT, DELETE"},
        {"apps", "DELETE", "GET"},
        {"apps/7", "PATCH", "DELETE"},
        {"apps/window", "GET", "POST, DELETE"},
        {"listener/key", "GET", "DELETE"},
        {"key", "GET", "POST, DELETE"},
        {"zones/3", "patch", "GET, PATCH"},
        {"zones/3", "get", "GET, PATCH"},
    };
    for (unsigned i = 0; i < sizeof METHODS / sizeof METHODS[0]; i++) {
        char allow[60];
        snprintf(allow, sizeof allow, "\r\nAllow: %s\r\n", METHODS[i].allow);
        CHECK(refuses(METHODS[i].method, METHODS[i].path, NULL, "405", "not_allowed"));
        CHECK(has("405 Method Not Allowed") && has(allow));
    }

    /* What the framework refuses. */
    static const struct {
        enum bridge_rc rc;
        const char    *code, *word;
    } RCS[] = {{BRIDGE_BUSY, "503", "busy"},
               {BRIDGE_INVALID, "400", "invalid"},
               {BRIDGE_NO_ZONE, "409", "no_zone"},
               {BRIDGE_FULL, "409", "full"},
               {BRIDGE_NO_SCHEDULE, "404", "no_schedule"},
               {BRIDGE_NOT_KEPT, "409", "not_kept"},
               {BRIDGE_CONTROLLERS_FULL, "409", "controllers_full"}};
    for (unsigned i = 0; i < sizeof RCS / sizeof RCS[0]; i++) {
        char start[40], want[60];
        says = RCS[i].rc;
        snprintf(start, sizeof start, "HTTP/1.1 %s ", RCS[i].code);
        snprintf(want, sizeof want, "{\"error\":\"%s\"}\n", RCS[i].word);
        CHECK(strcmp(sent_body("PATCH", FIVE, "{\"zone\":3}", false, 5), want) == 0
              && strncmp(answer, start, strlen(start)) == 0);
        CHECK(has("Retry-After: 1\r\n") == (says == BRIDGE_BUSY) && strcmp(made, "zone 5 3") == 0);
        made[0] = '\0';
    }
    CHECK(strcmp(sent_body(
                     "POST", "zones", "{\"device\":\"XX0000000005\",\"name\":\"New\"}", false, 9),
                 "{\"error\":\"controllers_full\"}\n")
          == 0);
    made[0] = '\0';
    says    = BRIDGE_OK;

    /* It listens in place of running a home. */
    is_listening = true;
    CHECK(refuses("PATCH", "zones/3", "{\"name\":\"A\"}", "409", "listening"));
    CHECK(refuses("PATCH", "bridge", "{\"time_zone\":\"GMT0\"}", "409", "listening"));
    CHECK(refuses("DELETE", "key", NULL, "409", "listening"));
    CHECK(makes("PATCH", "bridge", "{\"listening\":false}", "listen 0"));
    CHECK(makes("DELETE", "listener/key", NULL, "forget"));
    is_listening = false;
}

/* The key and another app are for the one who can press the button. */
static void test_edit_button(void) {
    edit_home();
    const unsigned was = writes;
    CHECK(refuses("POST", "key", NULL, "403", "needs_button"));
    CHECK(refuses("DELETE", "key", NULL, "403", "needs_button"));
    CHECK(refuses("POST", "apps/window", NULL, "403", "needs_button"));
    CHECK(refuses("POST", "apps/window", "{}", "403", "needs_button"));
    CHECK_EQ(writes, was);
    CHECK(*sent_body("POST", "apps/window", NULL, true, 3) == '\0' && has("204")
          && strcmp(made, "app open") == 0);
    made[0] = '\0';
    char old[33];
    memcpy(old, us.key, sizeof old);
    const char *got = sent_body("POST", "key", "", true, 3);
    CHECK(has("201 Created") && strncmp(got, "{\"key\":\"", 8) == 0
          && strcmp(got + 40, "\"}\n") == 0);
    key_take(us.key);
    us.nonce[0] = '\0';
    CHECK(strcmp(us.key, old) != 0);
    CHECK(api("bridge") != NULL && has("200 OK"));
    store_full = true;
    CHECK(strcmp(sent_body("POST", "key", NULL, true, 3), "{\"error\":\"not_kept\"}\n") == 0
          && has("409") && !has("\"key\""));
    store_full = false;
    CHECK(*sent_body("DELETE", "key", NULL, true, 3) == '\0' && has("204") && !has_stored);
    api("bridge");
    CHECK(has("403"));
    sent_body("POST", "key", NULL, true, 3);
    key_take(us.key);
    us.nonce[0] = '\0';
}

/* Who may not gets nothing done, whatever the body says, and an answer once it is all in. */
static void test_edit_who(void) {
    static char       all[70000];
    static const char NAME[] = "{\"name\":\"A\"}";
    edit_home();
    static const char *const HEADS[] = {
        "Host: " HOST "\r\n",
        "Host: evil.example\r\nX-Bridge-Api: 1\r\n",
        "Host: " HOST "\r\nX-Bridge-Api: 1\r\n",
        "Host: " HOST "\r\nX-Config-Key: none\r\n",
        "Host: " HOST "\r\nX-Config-Key: 00000000000000000000000000000000\r\n",
        "Host: " HOST "\r\nX-Bridge-Api: 1\r\nAuthorization: Basic YXBpOmE=\r\n"};
    for (unsigned i = 0; i < sizeof HEADS / sizeof HEADS[0]; i++) {
        for (size_t by = 1; by < 300u; by += 13u) {
            snprintf(all,
                     sizeof all,
                     "PATCH /api/v1/zones/3 HTTP/1.1\r\n%sContent-Length: %u\r\n\r\n%s",
                     HEADS[i],
                     (unsigned)strlen(NAME),
                     NAME);
            ask_in(all, by); /* it checks that nothing was made */
            CHECK(has(i == 2u || i == 5u ? "401" : "403") && !keeps);
        }
    }
    /* A proof for another thing. */
    api("zones/3");
    say(&us, "GET", "/api/v1/zones/3");
    snprintf(all,
             sizeof all,
             "PATCH /api/v1/zones/3 HTTP/1.1\r\nHost: " HOST
             "\r\nX-Bridge-Api: 1\r\n%sContent-Length: %u\r\n\r\n%s",
             said,
             (unsigned)strlen(NAME),
             NAME);
    ask_in(all, 5);
    CHECK(has("401"));
    /* The page is locked while the body comes. */
    struct config_page_request r = {0};
    char                       piece[PAGE_OUT_MAX];
    unsigned                   at = 0;
    snprintf(all,
             sizeof all,
             "PATCH /api/v1/zones/3 HTTP/1.1\r\nHost: " HOST
             "\r\nX-Config-Key: %s\r\nContent-Length: %u\r\n\r\n%s",
             page_key,
             (unsigned)strlen(NAME),
             NAME);
    CHECK(!config_page_input(&r, (const uint8_t *)all, strlen(all) - 1u));
    step(2u * LOCK_UNLOCKED_MS);
    CHECK(config_page_input(&r, (const uint8_t *)"}", 1));
    CHECK(config_page_next(&r, &at, piece) != 0 && strncmp(piece, "HTTP/1.1 403", 12) == 0
          && made[0] == '\0');
    page_unlock();
    /* The device goes while the body comes, and its slot has another one. */
    memset(&r, 0, sizeof r);
    at = 0;
    snprintf(all,
             sizeof all,
             "DELETE /api/v1/" FIVE " HTTP/1.1\r\nHost: " HOST
             "\r\nX-Config-Key: %s\r\nContent-Length: 2\r\n\r\n{}",
             page_key);
    CHECK(!config_page_input(&r, (const uint8_t *)all, strlen(all) - 1u));
    told = false;
    CHECK(config_page_input(&r, (const uint8_t *)"}", 1));
    CHECK(config_page_next(&r, &at, piece) != 0 && strncmp(piece, "HTTP/1.1 404", 12) == 0
          && made[0] == '\0');
    told = true;
    /* A change keeps it open; a refused one, or a program's, does not. */
    for (unsigned mode = 0; mode < 3u; mode++) {
        for (unsigned i = 0; i < 4u; i++) {
            step(LOCK_IDLE_MS / 2u - 1000u);
            (void)sent_body("PATCH", "zones/3", mode == 1u ? "{}" : NAME, mode != 2u, 50);
            made[0] = '\0';
        }
        ask("GET /api/unlock", HOST, page_key);
        CHECK(has("\"unlocked\"") == (mode == 0));
        page_unlock();
    }

    /* How long it says it is. */
    static const struct {
        const char *length;
        unsigned    n;
        const char *want;
    } LONG[] = {{"8192", 8192, "HTTP/1.1 400"},
                {"8193", 8193, "HTTP/1.1 413"},
                {"65534", 65534, "HTTP/1.1 413"},
                {"65535", 0, "HTTP/1.1 413"},
                {"99999999999", 0, "HTTP/1.1 413"},
                {"-5", 0, "HTTP/1.1 413"},
                {"", 0, "HTTP/1.1 413"},
                {"5\r\nContent-Length: 5", 0, "HTTP/1.1 413"}};
    for (unsigned i = 0; i < sizeof LONG / sizeof LONG[0]; i++) {
        snprintf(all,
                 sizeof all,
                 "PATCH /api/v1/zones/3 HTTP/1.1\r\nHost: " HOST
                 "\r\nX-Config-Key: %s\r\nContent-Length: %s\r\n\r\n",
                 page_key,
                 LONG[i].length);
        const size_t n = strlen(all);
        memset(all + n, ' ', LONG[i].n);
        all[n + LONG[i].n] = '\0';
        ask_in(all, i == 7u ? 200 : 1000);
        CHECK(strncmp(answer, LONG[i].want, 12) == 0);
    }
    snprintf(all,
             sizeof all,
             "PATCH /api/v1/zones/3 HTTP/1.1\r\nHost: " HOST
             "\r\nX-Config-Key: %s\r\nTransfer-Encoding: chunked\r\n\r\n",
             page_key);
    ask_in(all, 9);
    CHECK(has("411 Length Required") && has("no_length"));
}

/* --- A week -------------------------------------------------------------------------------------
 */
#define DAY(days, blocks) "{\"days\":[" days "],\"blocks\":[" blocks "]}"
#define WEEK_OF(all)      "{\"week\":[" all "]}"
#define ALL_DAYS          "\"mon\",\"tue\",\"wed\",\"thu\",\"fri\",\"sat\",\"sun\""
#define FROM_0            "{\"from\":\"00:00\",\"on\":true,\"target\":2000}"
static void test_edit_week(void) {
    edit_home();
    CHECK(
        makes("PUT", "zones/3/schedule", WEEK_OF(DAY(ALL_DAYS, FROM_0)), "schedule 3 7f01004006"));
    /* Any order of names, days and programs; an off block's target; how it ends. */
    CHECK(makes(
        "PUT",
        "zones/3/schedule",
        "{\"ends\":\"indefinite\",\"week\":[{\"blocks\":[{\"target\":1700,\"on\":true,\"from\":"
        "\"00:"
        "00\"},{\"from\":\"23:59\",\"on\":false,\"target\":500}],"
        "\"days\":[\"sun\",\"mon\"]}," DAY("\"tue\"", "{\"from\":\"00:00\",\"on\":false}") "]}",
        "schedule 3 41020050059f05000201000000ends 3 never"));
    CHECK(makes("PUT",
                "zones/3/schedule",
                "{\"week\":[" DAY(ALL_DAYS, FROM_0) "],\"ends\":\"next\"}",
                "schedule 3 7f01004006ends 3 next"));
    /* The hot water: 55 C if it is only on or off. */
    CHECK(makes("PUT",
                "hot_water/schedule",
                WEEK_OF(DAY(ALL_DAYS,
                            "{\"from\":\"00:00\",\"on\":true},{\"from\":\"01:00\",\"on\":false}")),
                "schedule 0 7f020030113c0000"));
    CHECK(makes("PUT",
                "hot_water/schedule",
                WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true,\"target\":6000}")),
                "schedule 0 7f0100c012"));
    CHECK(refuses("PUT",
                  "zones/3/schedule",
                  WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true}")),
                  "400",
                  "invalid"));
    water.max_c100 = 6500;
    CHECK(refuses("PUT",
                  "hot_water/schedule",
                  WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true}")),
                  "400",
                  "invalid"));

    static const char *const BAD[] = {
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":false,\"target\":\"x\"}")),
        "{}",
        "{\"ends\":\"next\"}",
        "{\"week\":[]}",
        "{\"week\":{}}",
        "{\"week\":null}",
        WEEK_OF("5"),
        WEEK_OF("{}"),
        WEEK_OF("[]"),
        WEEK_OF("{\"days\":[\"mon\"]}"),
        WEEK_OF("{\"blocks\":[]}"),
        WEEK_OF("{\"days\":{},\"blocks\":[]}"),
        WEEK_OF("{\"days\":[\"mon\"],\"blocks\":{}}"),
        WEEK_OF("{\"days\":[\"mon\"],\"blocks\":[],\"x\":1}"),
        WEEK_OF("{\"days\":[\"mon\"],\"days\":[\"tue\"],\"blocks\":[]}"),
        WEEK_OF(DAY("\"Mon\"", FROM_0)),
        WEEK_OF(DAY("\"monday\"", FROM_0)),
        WEEK_OF(DAY("\"on \"", FROM_0)),
        WEEK_OF(DAY("\"\"", FROM_0)),
        WEEK_OF(DAY("0", FROM_0)),
        WEEK_OF(DAY("\"mon\",\"mon\"", FROM_0)),
        WEEK_OF(DAY("[]", FROM_0)),
        WEEK_OF(DAY(ALL_DAYS, "5")),
        WEEK_OF(DAY(ALL_DAYS, "{}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\"}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"on\":false}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"0:00\",\"on\":false}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"24:00\",\"on\":false}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:60\",\"on\":false}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:000\",\"on\":false}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:0\",\"on\":false}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"\",\"on\":false}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":0,\"on\":false}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":0}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":false,\"on\":false}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":false,\"x\":0}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true,\"target\":2055}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true,\"target\":0}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true,\"target\":-10}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true,\"target\":10240}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true,\"target\":20.5}")),
        WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true,\"target\":null}")),
        "{\"week\":[" DAY(ALL_DAYS, FROM_0) "],\"week\":[" DAY(ALL_DAYS, FROM_0) "]}",
        "{\"week\":[" DAY(ALL_DAYS, FROM_0) "],\"ends\":\"later\"}"};
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        CHECK(refuses("PUT", "zones/3/schedule", BAD[i], "400", "invalid"));
    }

    /* One that is there already is not written again, as each writing wears the flash. */
    static const uint8_t THERE[] = {0x7f, 1, 0, 0x40, 6};
    has_schedule[3]              = BRIDGE_OK;
    memcpy(week, THERE, sizeof THERE);
    week_n = 5;
    CHECK(makes("PUT", "zones/3/schedule", WEEK_OF(DAY(ALL_DAYS, FROM_0)), ""));
    CHECK(makes("PUT",
                "zones/3/schedule",
                "{\"week\":[" DAY(ALL_DAYS, FROM_0) "],\"ends\":\"next\"}",
                "ends 3 next"));
    CHECK(makes("PUT",
                "zones/3/schedule",
                WEEK_OF(DAY(ALL_DAYS, "{\"from\":\"00:00\",\"on\":true,\"target\":2010}")),
                "schedule 3 7f01004806"));
    week_n = 4;
    CHECK(
        makes("PUT", "zones/3/schedule", WEEK_OF(DAY(ALL_DAYS, FROM_0)), "schedule 3 7f01004006"));
    has_schedule[3] = BRIDGE_NOT_KEPT; /* it cannot be read, so it is written */
    CHECK(
        makes("PUT", "zones/3/schedule", WEEK_OF(DAY(ALL_DAYS, FROM_0)), "schedule 3 7f01004006"));
    has_schedule[3] = BRIDGE_BUSY;
    CHECK(refuses("PUT", "zones/3/schedule", WEEK_OF(DAY(ALL_DAYS, FROM_0)), "503", "busy"));
    has_schedule[3] = BRIDGE_NO_SCHEDULE;
    says            = BRIDGE_NO_TIME_ZONE;
    CHECK(strcmp(sent_body("PUT",
                           "zones/3/schedule",
                           "{\"ends\":\"next\",\"week\":[" DAY(ALL_DAYS, FROM_0) "]}",
                           false,
                           9),
                 "{\"error\":\"no_time_zone\"}\n")
          == 0);
    CHECK(has("409") && strcmp(made, "schedule 3 7f01004006") == 0); /* and how it ends is left */
    made[0] = '\0';
    says    = BRIDGE_OK;

    /* The longest, as it is read, is taken back as it is; one block or program more is not. */
    static char all[9000];
    for (unsigned d = 0; d < 7u; d++) {
        week[d * 38u]      = (uint8_t)(1u << d);
        week[d * 38u + 1u] = 12;
        for (unsigned i = 0; i < 12u; i++) {
            bridge_schedule_block_put(week + d * 38u + 2u + 3u * i, 120u * i, i % 2u ? 0 : 205);
        }
    }
    week_n          = BRIDGE_SCHEDULE_MAX;
    has_schedule[3] = BRIDGE_OK;
    strcpy(all, api("zones/3/schedule"));
    CHECK(makes("PUT", "zones/3/schedule", all, "ends 3 never")); /* the same */
    has_schedule[3] = BRIDGE_NO_SCHEDULE;
    char want[600]  = "schedule 3 ";
    for (unsigned i = 0; i < BRIDGE_SCHEDULE_MAX; i++) {
        snprintf(want + strlen(want), 3, "%02x", week[i]);
    }
    strcat(want, "ends 3 never");
    CHECK(makes("PUT", "zones/3/schedule", all, want));
    for (unsigned i = 0; i < 2u; i++) {
        static const char *const MORE_OF[] = {",{\"from\":\"23:00\",\"on\":false}]}]}\n",
                                              "]},{\"days\":[],\"blocks\":[]}]}\n"};
        has_schedule[3]                    = BRIDGE_OK;
        strcpy(all, api("zones/3/schedule"));
        has_schedule[3] = BRIDGE_NO_SCHEDULE;
        strcpy(all + strlen(all) - 5u, MORE_OF[i]);
        CHECK(refuses("PUT", "zones/3/schedule", all, "400", "invalid"));
    }
}

/* Good ones with letters changed, gone or doubled: nothing breaks, and what is made is in form. */
static void test_edit_damage(void) {
    static const char *const GOOD_ONES[] = {
        "{\"ends\":\"indefinite\",\"week\":[" DAY(
            "\"mon\",\"tue\"",
            FROM_0
            ",{\"from\":\"06:30\",\"on\":false}") "," DAY("\"wed\",\"thu\",\"fri\",\"sat\",\"sun\"",
                                                          FROM_0) "]}",
        "{\"name\":\"K\\u00fcche \\ud83d\\ude00\"}",
        "{\"name\":\"New\",\"device\":\"XX0000000005\"}"};
    static const char LETTERS[] = "{}[]\",:\\u0159-.eEtrufalsnd \n\x01\xC3";
    uint32_t          x         = 1;
    edit_home();
    unsigned did = 0;
    for (unsigned round = 0; round < 300000u; round++) {
        char                  text[400];
        struct config_edit    e;
        struct edit_result    out;
        uint8_t               old[BRIDGE_SCHEDULE_MAX];
        const unsigned        which = round % 3u;
        const struct state_of of    = {.kind = which == 0    ? STATE_SCHEDULE
                                               : which == 1u ? STATE_ZONE
                                                             : STATE_ZONES,
                                       .one  = which == 2u ? 0 : 3};
        strcpy(text, GOOD_ONES[which]);
        for (unsigned k = 0; k <= round % 4u; k++) {
            x                = x * 1103515245u + 12345u;
            const size_t   n = strlen(text), at = (x >> 8) % n;
            const unsigned how = x >> 28 & 3u;
            if (how == 0) {
                memmove(text + at, text + at + 1, n - at);
            } else if (how == 1u) {
                memmove(text + at + 1, text + at, n - at + 1u);
            } else {
                text[at] = LETTERS[(x >> 20) % (sizeof LETTERS - 1u)];
            }
        }
        made[0] = '\0';
        CHECK(config_edit_start(&e, &of, which == 0 ? "PUT" : which == 1u ? "PATCH" : "POST"));
        for (const char *s = text; *s; s++) {
            config_edit_put(&e, *s);
        }
        config_edit_make(&e, false, now, old, &out);
        did += out.code < 300u;
        CHECK((out.code == 400u || (out.code == 409u && which == 2u)) == (made[0] == '\0'));
        CHECK(out.code < 300u || out.word != NULL);
    }
    made[0] = '\0';
    CHECK(did > 1000u && did < 250000u);
    has_listener = has_apps = false;
}

static void test_edit(void) {
    test_json();
    test_edit_each();
    test_edit_manual();
    test_edit_refused();
    test_edit_button();
    test_edit_who();
    test_edit_week();
    test_edit_damage();
}
