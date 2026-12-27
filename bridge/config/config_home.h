#ifndef CONFIG_HOME_H
#define CONFIG_HOME_H

/* The home as the config page lists it (docs/config-page.md "The home"), as JSON, in pieces. */

#include <stddef.h>

/* The next piece into out, PAGE_PIECE_MAX bytes with its NUL. *at starts as 0. Returns its
 * length, 0 at the end. The same *at gives the same piece again. */
size_t config_home_next(unsigned *at, char *out);

#endif
