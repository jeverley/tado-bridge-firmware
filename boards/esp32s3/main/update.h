#ifndef UPDATE_H
#define UPDATE_H

/* Updates from the config page (docs/coordinator.md, "Updating the bridge"), with ESP-IDF's two
 * places for an image and its rollback: a new image runs on trial until it confirms itself, and any
 * restart before that brings the old one back. */

#include <stdint.h>

#define UPDATE_CONFIRM_MS 60000u  /* with an address in the home network this long: kept */
#define UPDATE_TRIAL_MS   600000u /* not kept by then: the old image */
#define UPDATE_RESTART_MS 3000u   /* for the last answer to go out */
#define UPDATE_RETRY_MS   10000u

/* From the bridge's task: once, before the framework, and then every pass. */
void update_start(void);
void update_poll(uint32_t now_ms);

#endif
