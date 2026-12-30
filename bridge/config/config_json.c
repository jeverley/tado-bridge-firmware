#include "config/config_json.h"

#include <string.h>

enum at {
    AT_VALUE,
    AT_VALUE_OR_END, /* after [ */
    AT_NAME,
    AT_NAME_OR_END, /* after { */
    AT_COLON,
    AT_COMMA_OR_END,
    AT_STRING,
    AT_ESCAPE, /* after a backslash */
    AT_HEX,
    AT_WORD, /* a number, or true, false and null */
    AT_DONE,
};
#define DEPTH_MAX 8u

static void store(struct config_json *j, char c) {
    if (j->n < sizeof j->text - 1u) {
        j->text[j->n++] = c;
    } else {
        j->is_cut = true;
    }
}

static void store_utf8(struct config_json *j, uint32_t c) {
    if (c == 0) {
        j->is_cut = true; /* it would end the text early */
    } else if (c < 0x80u) {
        store(j, (char)c);
    } else {
        if (c < 0x800u) {
            store(j, (char)(0xC0u | c >> 6));
        } else {
            if (c < 0x10000u) {
                store(j, (char)(0xE0u | c >> 12));
            } else {
                store(j, (char)(0xF0u | c >> 18));
                store(j, (char)(0x80u | (c >> 12 & 0x3Fu)));
            }
            store(j, (char)(0x80u | (c >> 6 & 0x3Fu)));
        }
        store(j, (char)(0x80u | (c & 0x3Fu)));
    }
}

static enum json_state
tell(struct config_json *j, enum json_is is, int32_t v, config_json_take take, void *to) {
    j->text[j->n]    = '\0';
    const char *text = j->is_cut ? NULL : j->text;
    j->n             = 0;
    j->is_cut        = false;
    return take(to, is, text, v) ? JSON_GOES_ON : JSON_REFUSED;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

/* False if it is no number as JSON has them. *v is good if *is_whole. */
static bool number_read(const char *s, bool *is_whole, int32_t *v) {
    const bool  minus  = *s == '-';
    const char *digits = s += minus;
    *v                 = 0;
    for (; is_digit(*s); s++) {
        *v = s - digits < 6 ? *v * 10 + (*s - '0') : *v;
    }
    if (s == digits || (*digits == '0' && s != digits + 1)) {
        return false;
    }
    *is_whole = *s == '\0' && s - digits <= 6;
    *v        = minus ? -*v : *v;
    if (*s == '.') {
        s++;
        if (!is_digit(*s)) {
            return false;
        }
        while (is_digit(*s)) {
            s++;
        }
    }
    if (*s == 'e' || *s == 'E') {
        s++;
        s += *s == '+' || *s == '-';
        if (!is_digit(*s)) {
            return false;
        }
        while (is_digit(*s)) {
            s++;
        }
    }
    return *s == '\0';
}

static enum json_state word_end(struct config_json *j, config_json_take take, void *to) {
    static const char *const WORDS[] = {"true", "false", "null"};
    int32_t                  v       = 0;
    bool                     whole   = false;
    j->text[j->n]                    = '\0';
    j->at                            = AT_COMMA_OR_END;
    for (unsigned i = 0; i < 3u; i++) {
        if (strcmp(j->text, WORDS[i]) == 0) {
            return tell(j, (enum json_is)(JSON_TRUE + i), 0, take, to);
        }
    }
    if (!j->is_cut && !number_read(j->text, &whole, &v)) {
        return JSON_BAD;
    }
    j->is_cut = !whole;
    return tell(j, JSON_NUMBER, v, take, to);
}

/* The four digits after a \u are in. Beyond 0xFFFF a letter is written as a pair of them. */
static enum json_state hex_end(struct config_json *j) {
    const uint32_t c    = j->hex;
    const bool     low  = c >= 0xDC00u && c < 0xE000u;
    const bool     high = c >= 0xD800u && c < 0xDC00u;
    if (low != (j->high != 0)) {
        return JSON_BAD;
    }
    if (low) {
        store_utf8(j, 0x10000u + ((uint32_t)(j->high - 0xD800u) << 10) + (c - 0xDC00u));
        j->high = 0;
    } else if (high) {
        j->high = j->hex;
    } else {
        store_utf8(j, c);
    }
    j->at = AT_STRING;
    return JSON_GOES_ON;
}

static enum json_state string_put(struct config_json *j, char c, config_json_take take, void *to) {
    static const char FROM[] = "\"\\/bfnrt", INTO[] = "\"\\/\b\f\n\r\t";
    const char       *at;
    if (j->at == AT_HEX) {
        const char d = c >= 'A' && c <= 'F' ? (char)(c + 'a' - 'A') : c;
        if (!is_digit(d) && (d < 'a' || d > 'f')) {
            return JSON_BAD;
        }
        j->hex = (uint16_t)(j->hex << 4 | (is_digit(d) ? d - '0' : d - 'a' + 10));
        return ++j->digits == 4u ? hex_end(j) : JSON_GOES_ON;
    }
    if (j->at == AT_ESCAPE) {
        j->at     = c == 'u' ? AT_HEX : AT_STRING;
        j->digits = 0;
        j->hex    = 0;
        if (c == 'u') {
            return JSON_GOES_ON;
        }
        if (j->high != 0 || c == '\0' || (at = strchr(FROM, c)) == NULL) {
            return JSON_BAD;
        }
        store(j, INTO[at - FROM]);
        return JSON_GOES_ON;
    }
    if (c == '\\') {
        j->at = AT_ESCAPE;
        return JSON_GOES_ON;
    }
    if (j->high != 0 || (unsigned char)c < 0x20u) {
        return JSON_BAD;
    }
    if (c != '"') {
        store(j, c);
        return JSON_GOES_ON;
    }
    j->at = j->is_name ? AT_COLON : AT_COMMA_OR_END;
    return tell(j, j->is_name ? JSON_NAME : JSON_STRING, 0, take, to);
}

static enum json_state value_start(struct config_json *j, char c, config_json_take take, void *to) {
    if (c == '{' || c == '[') {
        if (j->depth == DEPTH_MAX) {
            return JSON_REFUSED;
        }
        const uint8_t bit = (uint8_t)(1u << j->depth++);
        j->arrays         = (uint8_t)(c == '[' ? j->arrays | bit : j->arrays & ~bit);
        j->at             = c == '[' ? AT_VALUE_OR_END : AT_NAME_OR_END;
        return tell(j, c == '[' ? JSON_ARRAY : JSON_OBJECT, 0, take, to);
    }
    if (c == '"') {
        j->is_name = false;
        j->at      = AT_STRING;
        return JSON_GOES_ON;
    }
    if (is_digit(c) || c == '-' || (c >= 'a' && c <= 'z')) {
        j->at = AT_WORD;
        store(j, c);
        return JSON_GOES_ON;
    }
    return JSON_BAD;
}

enum json_state config_json_put(struct config_json *j, char c, config_json_take take, void *to) {
    if (j->at == AT_STRING || j->at == AT_ESCAPE || j->at == AT_HEX) {
        return string_put(j, c, take, to);
    }
    if (j->at == AT_WORD) {
        if (is_digit(c) || c == '-' || c == '+' || c == '.' || c == 'E' || (c >= 'a' && c <= 'z')) {
            store(j, c);
            return JSON_GOES_ON;
        }
        const enum json_state s = word_end(j, take, to);
        if (s != JSON_GOES_ON) {
            return s;
        }
    }
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        return JSON_GOES_ON;
    }
    const bool in_array = j->depth != 0 && (j->arrays >> (j->depth - 1u) & 1u);
    if ((c == ']' && in_array && (j->at == AT_VALUE_OR_END || j->at == AT_COMMA_OR_END))
        || (c == '}' && !in_array && j->depth != 0
            && (j->at == AT_NAME_OR_END || j->at == AT_COMMA_OR_END))) {
        j->at = --j->depth == 0 ? AT_DONE : AT_COMMA_OR_END;
        return tell(j, in_array ? JSON_ARRAY_END : JSON_OBJECT_END, 0, take, to);
    }
    if (j->at == AT_VALUE || j->at == AT_VALUE_OR_END) {
        return value_start(j, c, take, to);
    }
    if ((j->at == AT_NAME || j->at == AT_NAME_OR_END) && c == '"') {
        j->is_name = true;
        j->at      = AT_STRING;
        return JSON_GOES_ON;
    }
    if (j->at == AT_COLON && c == ':') {
        j->at = AT_VALUE;
        return JSON_GOES_ON;
    }
    if (j->at == AT_COMMA_OR_END && c == ',' && j->depth != 0) {
        j->at = in_array ? AT_VALUE : AT_NAME;
        return JSON_GOES_ON;
    }
    return JSON_BAD;
}

bool config_json_is_whole(const struct config_json *j) {
    return j->at == AT_DONE;
}
