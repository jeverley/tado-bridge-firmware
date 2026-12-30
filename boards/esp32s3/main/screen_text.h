#ifndef SCREEN_TEXT_H
#define SCREEN_TEXT_H

/* What the board's screen says, when it is lit, and its dots (docs/config-page.md, "The screen").
 * It knows no hardware. Host test tests/host/test_screen_text.c. */

#include <stdbool.h>
#include <stdint.h>

#define SCREEN_LINES   4u
#define SCREEN_SIGNS   16u  /* in a line */
#define SCREEN_LINE_PX 128u /* a line is 128 dots wide and 16 high */

struct screen_facts {
    bool        asks;     /* a browser waits for the button */
    bool        is_setup; /* the board's own Wi-Fi is on, for the details of the home's */
    const char *password; /* of that one */
    const char *address;  /* in the home network, empty for none */
    bool        listens, is_receiving, has_key, has_heard;
    uint32_t    messages, heard_s;
};
void screen_text(const struct screen_facts *f, char out[SCREEN_LINES][SCREEN_SIGNS + 1u]);

/* A line's dots as an SSD1306 takes them: two rows of bytes, each byte eight dots downwards. */
void screen_line_draw(const char *line, uint8_t out[2u * SCREEN_LINE_PX]);

/* Whether it is lit: for a while after it was woken, as its dots wear and it may disturb the
 * radio. All zero at first, which is dark. */
#define SCREEN_LIT_MS   60000u
#define SCREEN_SETUP_MS 600000u /* while it has the setup's password */
struct screen_light {
    bool     is_on;
    uint32_t since_ms;
};
bool screen_light_poll(struct screen_light *l, uint32_t now_ms, bool wakes, uint32_t for_ms);

#endif
