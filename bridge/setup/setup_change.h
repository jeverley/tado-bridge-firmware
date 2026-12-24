#ifndef SETUP_CHANGE_H
#define SETUP_CHANGE_H

/* One change of the home, as the set-up page asks for it (docs/setup-page.md "A change"): its name
 * and what it is made with, a line each. The framework says whether it is valid. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SETUP_CHANGE_MAX 96u /* the longest, with its NUL */

struct setup_result {
    const char *word; /* "ok", or why not */
    uint8_t     room; /* a new one's number, else 0 */
};
/* text is taken apart. False if it is no change of ours: then nothing was done. */
bool setup_change_make(char *text, struct setup_result *out);

#endif
