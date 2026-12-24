#ifndef SETUP_HOME_H
#define SETUP_HOME_H

/* The home as the set-up page lists it (docs/setup-page.md "The home"), as JSON, in pieces. */

#include <stddef.h>

/* The next piece into out, SETUP_PAGE_PIECE_MAX bytes with its NUL. *at starts as 0. Returns its
 * length, 0 at the end. The same *at gives the same piece again. */
size_t setup_home_next(unsigned *at, char *out);

#endif
