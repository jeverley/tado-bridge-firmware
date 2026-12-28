#ifndef CONFIG_STATUS_H
#define CONFIG_STATUS_H

/* How the bridge is doing, as JSON, for the config page (docs/config-page.md). Anyone on the
 * home network may read it before the page is unlocked, so it counts devices and names none. */
#include <stddef.h>

/* Into out (PAGE_PIECE_MAX bytes). Returns its length. */
size_t config_status_text(char *out);

/* How the listener is doing. Only with one that is on. */
size_t config_listener_text(char *out);

#endif
