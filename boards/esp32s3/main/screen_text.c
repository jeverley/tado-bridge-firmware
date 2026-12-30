/* What the screen says (screen_text.h). */
#include "screen_text.h"

#include "screen_font.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void say(char out[SCREEN_SIGNS + 1u], const char *form, ...) {
    va_list ap;
    va_start(ap, form);
    (void)vsnprintf(out, SCREEN_SIGNS + 1u, form, ap);
    va_end(ap);
}

static unsigned long at_most(uint32_t v, uint32_t most) {
    return v < most ? v : most;
}

static void say_heard(char out[SCREEN_SIGNS + 1u], uint32_t s) {
    if (s < 120u) {
        say(out, "Last %lu s ago", (unsigned long)s);
    } else if (s < 7200u) {
        say(out, "Last %lu min ago", (unsigned long)(s / 60u));
    } else {
        say(out, "Last %lu h ago", at_most(s / 3600u, 9999u));
    }
}

void screen_text(const struct screen_facts *f, char out[SCREEN_LINES][SCREEN_SIGNS + 1u]) {
    memset(out, 0, SCREEN_LINES * (SCREEN_SIGNS + 1u));
    if (f->is_setup) {
        say(out[0], "Join this Wi-Fi:");
        say(out[1], "bridge-setup");
        say(out[2], "%s", f->password);
        say(out[3], "then 192.168.4.1");
        return;
    }
    if (f->asks) {
        say(out[0], "The config page");
        say(out[1], "asks for access.");
        say(out[2], "Press PRG to");
        say(out[3], "unlock it.");
        return;
    }
    say(out[0], "%s", f->address[0] != '\0' ? f->address : "No Wi-Fi");
    if (!f->listens) {
        say(out[1], "Not listening");
        return;
    }
    say(out[1], f->is_receiving ? "Listening" : "Radio fault");
    if (f->has_key) {
        say(out[2],
            f->messages == 1u ? "%lu message" : "%lu messages",
            at_most(f->messages, 9999999u));
    } else {
        say(out[2], "No key yet");
    }
    if (f->has_heard) {
        say_heard(out[3], f->heard_s);
    } else {
        say(out[3], "Nothing heard");
    }
}

/* Each dot of the font is one wide and two high. */
void screen_line_draw(const char *line, uint8_t out[2u * SCREEN_LINE_PX]) {
    memset(out, 0, 2u * SCREEN_LINE_PX);
    for (unsigned i = 0; i < SCREEN_SIGNS && line[i] != '\0'; i++) {
        const unsigned c = (unsigned char)line[i];
        if (c < ' ' || c > '~') {
            continue;
        }
        for (unsigned y = 0; y < 16u; y++) {
            for (unsigned x = 0; x < 8u; x++) {
                if (FONT[c - ' '][y / 2u] >> x & 1u) {
                    out[y / 8u * SCREEN_LINE_PX + 8u * i + x] |= (uint8_t)(1u << y % 8u);
                }
            }
        }
    }
}

bool screen_light_poll(struct screen_light *l, uint32_t now_ms, bool wakes, uint32_t for_ms) {
    if (wakes) {
        l->is_on    = true;
        l->since_ms = now_ms;
    } else if (now_ms - l->since_ms >= for_ms) {
        l->is_on = false;
    }
    return l->is_on;
}
