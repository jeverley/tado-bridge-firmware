#ifndef CONFIG_EDIT_H
#define CONFIG_EDIT_H

/* A change that comes by the API (docs/integration-api.md "Step 3: changes"): which methods each
 * path takes, what is in the body, and the change itself. The state is struct config_edit
 * (config_page.h). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bridge.h"
#include "config/config_state.h"
#include "config_page.h"

/* The path is what config_state_find() found. False if it does not take the method. */
bool config_edit_start(struct config_edit *e, const struct state_of *of, const char *method);
/* The methods that it takes, "GET, PATCH", into out. */
#define EDIT_METHODS_MAX 32u
void config_edit_methods_get(uint8_t kind, char out[EDIT_METHODS_MAX]);

/* The body as it comes in. Nothing is changed before config_edit_make(). */
void config_edit_put(struct config_edit *e, char c);

struct edit_result {
    uint16_t    code;     /* HTTP's */
    const char *word;     /* why not */
    uint8_t     zone;     /* a new one's number, else 0 */
    bool        made_key; /* the integrations' (config_access.h) */
};
/* week is a place for BRIDGE_SCHEDULE_MAX bytes. */
void config_edit_make(
    struct config_edit *e, bool is_owner, uint32_t now_ms, uint8_t *week, struct edit_result *out);
/* The code for the framework's answer to one. */
uint16_t config_edit_code(enum bridge_rc rc);

#endif
