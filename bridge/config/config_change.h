#ifndef CONFIG_CHANGE_H
#define CONFIG_CHANGE_H

/* One change of the home, as the config page asks for it (docs/config-page.md "A change"): its name
 * and what it is made with, a line each. The framework says whether it is valid. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bridge.h"

#define CHANGE_TEXT_MAX 560u /* the longest, with its NUL */

struct config_result {
    const char *word;     /* "ok", or why not */
    uint8_t     zone;     /* a new one's number, else 0 */
    bool        made_key; /* the integrations' (config_access.h) */
};
/* text is taken apart. False if it is no change of ours: then nothing was done. */
bool config_change_make(char *text, uint32_t now_ms, struct config_result *out);
/* The word for the framework's answer. */
const char *config_change_word(enum bridge_rc rc);

#endif
