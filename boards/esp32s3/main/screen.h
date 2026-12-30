#ifndef SCREEN_H
#define SCREEN_H

/* The board's screen, if the build has one (Kconfig.projbuild): what it says is in screen_text.h.
 * In the bridge's task. Without a screen, or if it does not answer, nothing happens. */

#include "sdkconfig.h"

#include <stdint.h>

#if CONFIG_BRIDGE_SCREEN
void screen_start(void);
void screen_poll(uint32_t now_ms);
void screen_wake(void); /* a short press of the button */
#else
static inline void screen_start(void) {}
static inline void screen_poll(uint32_t now_ms) {
    (void)now_ms;
}
static inline void screen_wake(void) {}
#endif

#endif
