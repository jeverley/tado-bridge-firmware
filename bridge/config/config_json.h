#ifndef CONFIG_JSON_H
#define CONFIG_JSON_H

/* Reads JSON (RFC 8259) letter by letter, as it comes in, and tells what it finds. Only the name or
 * value at hand is kept, so the text can be longer than the memory. Its state is struct config_json
 * (config_page.h), all zero at first. */

#include <stdbool.h>
#include <stdint.h>

#include "config_page.h"

enum json_is {
    JSON_OBJECT,
    JSON_OBJECT_END,
    JSON_ARRAY,
    JSON_ARRAY_END,
    JSON_NAME, /* of what comes next */
    JSON_STRING,
    JSON_NUMBER,
    JSON_TRUE,
    JSON_FALSE,
    JSON_NULL,
};
/* text is a name's or a string's, v a number. text is NULL for one that nothing here has: a longer
 * string or one with a NUL, or a number that is not whole or of more than 6 digits. False ends it.
 */
typedef bool (*config_json_take)(void *to, enum json_is is, const char *text, int32_t v);

enum json_state {
    JSON_GOES_ON,
    JSON_BAD,     /* it is none */
    JSON_REFUSED, /* take() said false */
};
enum json_state config_json_put(struct config_json *j, char c, config_json_take take, void *to);
bool            config_json_is_whole(const struct config_json *j);

#endif
