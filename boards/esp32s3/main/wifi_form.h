#ifndef WIFI_FORM_H
#define WIFI_FORM_H

/* The form that takes the home network's name and password from a phone (setup_page.c). Knows no
 * board: tests/host/test_wifi_form.c. */

#include <stddef.h>

#define WIFI_NAME_MAX     33u /* with their NUL */
#define WIFI_PASSWORD_MAX 64u
#define WIFI_FORM_MAX     400u /* the longest that is sent, every byte as %XX */

struct wifi_details {
    char name[WIFI_NAME_MAX];
    char password[WIFI_PASSWORD_MAX]; /* "" for an open network */
};

enum wifi_form_result {
    WIFI_FORM_OK,
    WIFI_FORM_BAD, /* not from our page */
    WIFI_FORM_NAME,
    WIFI_FORM_PASSWORD, /* it has 8 characters or more, or none */
};

/* What a browser sends: name=...&password=... Nothing is in out unless it is OK. */
enum wifi_form_result wifi_form_read(const char *text, size_t n, struct wifi_details *out);

/* A network's name as a choice of the page. 0 if it is none to choose, or cap is too small;
 * WIFI_OPTION_MAX is not. */
#define WIFI_OPTION_MAX (20u + 6u * WIFI_NAME_MAX)
size_t wifi_form_option(const char *name, char *out, size_t cap);

#endif
