/* What the board's screen says (boards/esp32s3/main/screen_text.h). */
#include "test.h"

#include "screen_text.h"

#include <stdlib.h>

static char t[SCREEN_LINES][SCREEN_SIGNS + 1u];

static void
says(const struct screen_facts *f, const char *a, const char *b, const char *c, const char *d) {
    memset(t, 'x', sizeof t);
    screen_text(f, t);
    CHECK(strcmp(t[0], a) == 0);
    CHECK(strcmp(t[1], b) == 0);
    CHECK(strcmp(t[2], c) == 0);
    CHECK(strcmp(t[3], d) == 0);
}

static void test_text(void) {
    struct screen_facts f = {.password = "", .address = ""};
    says(&f, "No Wi-Fi", "Not listening", "", "");
    f.address = "192.168.100.200";
    f.listens = true;
    says(&f, "192.168.100.200", "Radio fault", "No key yet", "Nothing heard");
    f.is_receiving = f.has_key = f.has_heard = true;
    says(&f, "192.168.100.200", "Listening", "0 messages", "Last 0 s ago");
    f.messages = 1;
    f.heard_s  = 119;
    says(&f, "192.168.100.200", "Listening", "1 message", "Last 119 s ago");
    f.messages = 9999999;
    f.heard_s  = 120;
    says(&f, "192.168.100.200", "Listening", "9999999 messages", "Last 2 min ago");
    f.messages = UINT32_MAX;
    f.heard_s  = 7199;
    says(&f, "192.168.100.200", "Listening", "9999999 messages", "Last 119 min ago");
    f.heard_s = 7200;
    says(&f, "192.168.100.200", "Listening", "9999999 messages", "Last 2 h ago");
    f.heard_s = UINT32_MAX;
    says(&f, "192.168.100.200", "Listening", "9999999 messages", "Last 9999 h ago");
    f.asks     = true;
    f.password = "abcdefgh2345";
    says(&f, "The config page", "asks for access.", "Press PRG to", "unlock it.");
    f.is_setup = true;
    says(&f, "Join this Wi-Fi:", "bridge-setup", "abcdefgh2345", "then 192.168.4.1");
}

static bool dot(const uint8_t *o, unsigned x, unsigned y) {
    return o[y / 8u * SCREEN_LINE_PX + x] >> y % 8u & 1u;
}

static void test_draw(void) {
    /* Its own size, so that a write past the end is seen. */
    uint8_t *o = malloc(2u * SCREEN_LINE_PX);
    memset(o, 0xFF, 2u * SCREEN_LINE_PX);
    screen_line_draw("", o);
    for (unsigned i = 0; i < 2u * SCREEN_LINE_PX; i++) {
        CHECK_EQ(o[i], 0);
    }
    /* An L at the second place: its foot is at the right and at the bottom. */
    static const char *const L[8] = {"####....",
                                     ".##.....",
                                     ".##.....",
                                     ".##.....",
                                     ".##...#.",
                                     ".##..##.",
                                     "#######.",
                                     "........"};
    screen_line_draw(" L", o);
    for (unsigned y = 0; y < 16u; y++) {
        for (unsigned x = 0; x < SCREEN_LINE_PX; x++) {
            CHECK_EQ(dot(o, x, y), x >= 8u && x < 16u && L[y / 2u][x - 8u] == '#');
        }
    }
    screen_line_draw("~~~~~~~~~~~~~~~~~~~~", o); /* too long */
    CHECK(dot(o, 120u + 1u, 0));
    screen_line_draw("\x7F\x1F\xC3\xA9", o); /* signs that it has not */
    for (unsigned i = 0; i < 2u * SCREEN_LINE_PX; i++) {
        CHECK_EQ(o[i], 0);
    }
    free(o);
}

static void test_light(void) {
    struct screen_light l = {0};
    CHECK(!screen_light_poll(&l, 5, false, SCREEN_LIT_MS));
    const uint32_t from = UINT32_MAX - 1000u; /* over the clock's wrap */
    CHECK(screen_light_poll(&l, from, true, SCREEN_LIT_MS));
    CHECK(screen_light_poll(&l, from + 59999u, false, SCREEN_LIT_MS));
    CHECK(!screen_light_poll(&l, from + 60000u, false, SCREEN_LIT_MS));
    CHECK(!screen_light_poll(&l, from + 1u, false, SCREEN_LIT_MS)); /* and dark until woken */
    CHECK(screen_light_poll(&l, from + 70000u, true, SCREEN_LIT_MS));
    CHECK(screen_light_poll(&l, from + 129999u, true, SCREEN_LIT_MS));
    CHECK(screen_light_poll(&l, from + 189998u, false, SCREEN_LIT_MS));
    CHECK(!screen_light_poll(&l, from + 189999u, false, SCREEN_LIT_MS));
}

int main(void) {
    test_text();
    test_draw();
    test_light();
    return TEST_REPORT("test_screen_text");
}
