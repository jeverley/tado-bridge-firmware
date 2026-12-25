#ifndef BRIDGE_APPS_H
#define BRIDGE_APPS_H

/* The apps that a local protocol is paired with, for the config page (docs/local-apps.md, B). The
 * protocol gives these functions once at its start. An image whose protocol has none shows nothing
 * of apps. The framework's task alone, both ways, and none of them waits. */

#include "bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BRIDGE_APPS_MAX     16u
#define BRIDGE_APP_NAME_MAX 33u /* with its NUL */
#define BRIDGE_APP_CODE_MAX 16u /* with its NUL */

struct bridge_app {
    uint16_t id; /* not used again until a restart, so that a late remove() cannot reach another */
    char     name[BRIDGE_APP_NAME_MAX]; /* as the app chose it, or "" */
};

struct bridge_apps {
    const char *name; /* the protocol's, for people: "Matter" */
    /* Seconds until pairing closes, 0 if it is closed. The code as people are to read it, "" while
     * it is being made. */
    uint32_t (*window_get)(char code[BRIDGE_APP_CODE_MAX]);
    /* Opens it with a new code. BRIDGE_FULL: no space for another app. */
    enum bridge_rc (*window_open)(void);
    void (*window_close)(void);
    /* The app at place i, from 0; false after the last. */
    bool (*get)(unsigned i, struct bridge_app *out);
    /* It can do nothing more once this gives BRIDGE_OK, and is no longer listed. BRIDGE_NO_APP: it
     * is gone already. */
    enum bridge_rc (*remove)(uint16_t id);
};

/* apps stays where it is. */
void                      bridge_apps_set(const struct bridge_apps *apps);
const struct bridge_apps *bridge_apps_get(void); /* NULL for none */

#endif
