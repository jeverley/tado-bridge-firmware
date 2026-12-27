/* The form for the home network (wifi_form.h). */
#include "wifi_form.h"

#include <stdbool.h>
#include <string.h>

static int hex(char c) {
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}

/* One value, up to the next & or the end. False if it is too long, badly written or has a NUL. */
static bool value_read(const char *s, size_t n, char *out, size_t cap) {
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i] == '+' ? ' ' : s[i];
        if (c == '%') {
            const int a = i + 2u < n ? hex(s[i + 1u]) : -1;
            const int b = i + 2u < n ? hex(s[i + 2u]) : -1;
            if (a < 0 || b < 0) {
                return false;
            }
            c = (char)(a << 4 | b);
            i += 2u;
        }
        if (c == '\0' || k + 1u >= cap) {
            return false;
        }
        out[k++] = c;
    }
    out[k] = '\0';
    return true;
}

static bool starts(const char *s, size_t n, const char *with) {
    const size_t k = strlen(with);
    return n >= k && memcmp(s, with, k) == 0;
}

enum wifi_form_result wifi_form_read(const char *text, size_t n, struct wifi_details *out) {
    static const char     NAME[] = "name=", PASSWORD[] = "password=";
    struct wifi_details   d            = {0};
    bool                  has_name     = false;
    bool                  has_password = false;
    enum wifi_form_result rc           = WIFI_FORM_OK;
    for (size_t at = 0; at <= n;) {
        const char  *s   = text + at;
        const char  *end = at < n ? memchr(s, '&', n - at) : NULL;
        const size_t k   = end != NULL ? (size_t)(end - s) : n - at;
        if (starts(s, k, NAME) && !has_name) {
            has_name = true;
            if (!value_read(s + 5, k - 5u, d.name, sizeof d.name) || d.name[0] == '\0') {
                rc = WIFI_FORM_NAME;
            }
        } else if (starts(s, k, PASSWORD) && !has_password) {
            has_password = true;
            if (!value_read(s + 9, k - 9u, d.password, sizeof d.password)
                || (d.password[0] != '\0' && strlen(d.password) < 8u)) {
                rc = rc == WIFI_FORM_OK ? WIFI_FORM_PASSWORD : rc;
            }
        } else {
            return WIFI_FORM_BAD;
        }
        at += k + 1u;
    }
    if (!has_name || !has_password) {
        return WIFI_FORM_BAD;
    }
    if (rc == WIFI_FORM_OK) {
        *out = d;
    }
    return rc;
}

static bool add(char *out, size_t cap, size_t *n, const char *s, size_t k) {
    if (cap - *n <= k) {
        return false;
    }
    memcpy(out + *n, s, k);
    *n += k;
    out[*n] = '\0';
    return true;
}

size_t wifi_form_option(const char *name, char *out, size_t cap) {
    size_t n  = 0;
    bool   ok = cap != 0 && name[0] != '\0' && add(out, cap, &n, "<option value=\"", 15);
    for (; ok && *name; name++) {
        const char *as = *name == '&'   ? "&amp;"
                         : *name == '<' ? "&lt;"
                         : *name == '>' ? "&gt;"
                         : *name == '"' ? "&quot;"
                                        : NULL;
        ok             = (unsigned char)*name >= 0x20u
                         && add(out, cap, &n, as != NULL ? as : name, as != NULL ? strlen(as) : 1u);
    }
    return ok && add(out, cap, &n, "\">", 2) ? n : 0;
}
