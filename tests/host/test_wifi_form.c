/* The form for the Wi-Fi details (boards/esp32s3/main/wifi_form.h). */
#include "test.h"

#include "wifi_form.h"

#include <stdlib.h>

static struct wifi_details d;

/* From a buffer of its own size, so that a read past the end is seen. */
static enum wifi_form_result read_n(const char *s, size_t n) {
    char *own = malloc(n ? n : 1u);
    memcpy(own, s, n);
    memset(&d, 'x', sizeof d);
    const enum wifi_form_result rc = wifi_form_read(own, n, &d);
    free(own);
    if (rc != WIFI_FORM_OK) {
        CHECK(d.name[0] == 'x' && d.password[0] == 'x');
    }
    return rc;
}
static enum wifi_form_result read_(const char *s) {
    return read_n(s, strlen(s));
}

static void test_read(void) {
    CHECK_EQ(read_("name=A+home&password=12345678"), WIFI_FORM_OK);
    CHECK(strcmp(d.name, "A home") == 0 && strcmp(d.password, "12345678") == 0);
    CHECK_EQ(read_("password=%26%3D%2b%25+a%C3%A9&name=caf%c3%A9"), WIFI_FORM_OK);
    CHECK(strcmp(d.name, "caf\xC3\xA9") == 0 && strcmp(d.password, "&=+% a\xC3\xA9") == 0);
    CHECK_EQ(read_("name=open&password="), WIFI_FORM_OK);
    CHECK(d.password[0] == '\0');

    CHECK_EQ(read_("name=&password=12345678"), WIFI_FORM_NAME);
    CHECK_EQ(read_("name=a%00b&password=12345678"), WIFI_FORM_NAME);
    CHECK_EQ(read_("name=a%4&password=12345678"), WIFI_FORM_NAME);
    CHECK_EQ(read_("name=a%zz&password=short"), WIFI_FORM_NAME);
    CHECK_EQ(read_("name=a&password=1234567"), WIFI_FORM_PASSWORD);
    CHECK_EQ(read_("name=a&password=1234567%"), WIFI_FORM_PASSWORD);
    CHECK_EQ(read_n("name=a&password=1234567\0" "9", 25), WIFI_FORM_PASSWORD);
    static const char *const BAD[] = {"", "&", "name=a", "password=12345678", "name=a&name=b&password=12345678",
                                      "name=a&password=12345678&x=1", "name=a&password=12345678&", "Name=a&password=12345678"};
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        CHECK_EQ(read_(BAD[i]), WIFI_FORM_BAD);
    }
    /* The longest, every byte written as three, fits; one more of either does not. */
    char s[WIFI_FORM_MAX + 10u];
    for (unsigned name = 32; name <= 33u; name++) {
        for (unsigned pw = 63; pw <= 64u; pw++) {
            strcpy(s, "name=");
            for (unsigned i = 0; i < name; i++) {
                strcat(s, "%41");
            }
            strcat(s, "&password=");
            for (unsigned i = 0; i < pw; i++) {
                strcat(s, "%42");
            }
            CHECK(strlen(s) <= WIFI_FORM_MAX);
            CHECK_EQ(read_(s), name > 32u ? WIFI_FORM_NAME : pw > 63u ? WIFI_FORM_PASSWORD : WIFI_FORM_OK);
        }
    }
    CHECK_EQ(read_("name=12345678901234567890123456789012&password=12345678"), WIFI_FORM_OK);
    CHECK_EQ(strlen(d.name), 32);
    /* Anything at all. */
    static const char SIGNS[] = "name=password&%+0aF\0\xFF";
    srand(1);
    for (unsigned i = 0; i < 200000u; i++) {
        size_t n = (size_t)rand() % 60u, k = 0;
        if (i & 1u) {
            k = (size_t)sprintf(s, "name=a%%4&password=");
            k -= (size_t)rand() % 3u;
        }
        while (k < n) {
            s[k++] = SIGNS[(size_t)rand() % (sizeof SIGNS - 1u)];
        }
        if (read_n(s, k) == WIFI_FORM_OK) {
            CHECK(d.name[0] != '\0' && strlen(d.name) < sizeof d.name && strlen(d.password) < sizeof d.password);
        }
    }
}

static void test_option(void) {
    char out[WIFI_OPTION_MAX], name[WIFI_NAME_MAX];
    CHECK_EQ(wifi_form_option("A home", out, sizeof out), strlen("<option value=\"A home\">"));
    CHECK(strcmp(out, "<option value=\"A home\">") == 0);
    CHECK(wifi_form_option("\"><b>&'", out, sizeof out) != 0);
    CHECK(strcmp(out, "<option value=\"&quot;&gt;&lt;b&gt;&amp;'\">") == 0);
    CHECK_EQ(wifi_form_option("", out, sizeof out), 0);
    CHECK_EQ(wifi_form_option("a\nb", out, sizeof out), 0);
    memset(name, '"', 32);
    name[32] = '\0';
    CHECK(wifi_form_option(name, out, sizeof out) != 0);
    for (size_t cap = 0; cap < 24u; cap++) { /* never past its place */
        char *own = malloc(cap ? cap : 1u);
        CHECK_EQ(wifi_form_option("A home", own, cap), cap < 24u ? 0 : 23);
        free(own);
    }
}

int main(void) {
    test_read();
    test_option();
    return TEST_REPORT("test_wifi_form");
}
