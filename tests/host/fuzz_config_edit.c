/* The body of an API change under libFuzzer, which looks for new paths by itself: the first byte
 * chooses the path and method. By hand:
 *   clang -std=gnu11 -O1 -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
 *       -DBRIDGE_COORDINATOR=1 -I. -I../../bridge/include -I../../bridge fuzz_config_edit.c \
 *       ../../bridge/config/config_json.c -o <folder>/fuzz && <folder>/fuzz -max_total_time=300
 * <corpus> With -DAGAINST it is a program that says of each line on stdin whether it is JSON. */
#include "config/config_edit.c"

#include <stdio.h>
#include <stdlib.h>

/* What the framework says is not looked at here. */
bool config_state_device_find(const char *id, uint8_t *dev) {
    *dev = (uint8_t)(strlen(id) % 64u);
    return *id != 'x';
}
static struct bridge_hot_water hot = {.used = true};
const struct bridge_hot_water *bridge_hot_water_get(void) {
    return &hot;
}
enum bridge_rc bridge_schedule_get(uint8_t zone, uint8_t out[BRIDGE_SCHEDULE_MAX], size_t *n) {
    memset(out, 0, BRIDGE_SCHEDULE_MAX);
    *n = 0;
    return zone == 3u ? BRIDGE_NO_SCHEDULE : BRIDGE_OK;
}
/* In form: programs of blocks, up to the end. */
enum bridge_rc bridge_schedule_set(uint8_t zone, const uint8_t *s, size_t n) {
    size_t at = 0;
    while (at < n) {
        if (at + 2u > n || s[at] > 0x7Fu) {
            abort();
        }
        at += 2u + 3u * s[at + 1u];
    }
    if (at != n || n > BRIDGE_SCHEDULE_MAX) {
        abort();
    }
    return BRIDGE_OK;
}
enum bridge_rc bridge_schedule_ends_set(uint8_t zone, uint32_t ends) {
    if (ends != BRIDGE_ENDS_NEXT && ends != BRIDGE_ENDS_NEVER
        && (ends < 60u || ends > BRIDGE_ENDS_MAX_S || ends % 60u != 0)) {
        abort();
    }
    return BRIDGE_OK;
}
bool config_change_is_off(enum change_what what) {
    return false;
}
const char *config_change_word(enum bridge_rc rc) {
    return "a word";
}
enum bridge_rc config_change_do(enum change_what          what,
                                const struct change_with *w,
                                uint32_t                  now_ms,
                                uint8_t                  *zone) {
    if (strlen(w->name) >= EDIT_NAME_MAX || w->dev > BRIDGE_DEVICE_NONE) {
        abort();
    }
    *zone = 5;
    return BRIDGE_OK;
}

int LLVMFuzzerTestOneInput(const uint8_t *p, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *p, size_t n) {
    static struct config_edit e;
    struct edit_result        out;
    uint8_t                   week[BRIDGE_SCHEDULE_MAX];
    if (n == 0) {
        return 0;
    }
    const struct state_of of = {.kind = p[0] & 15u, .one = p[0] >> 6};
    if (!config_edit_start(&e, &of, METHODS[p[0] >> 4 & 3u])) {
        return 0;
    }
    for (size_t i = 1; i < n; i++) {
        config_edit_put(&e, (char)p[i]);
    }
    config_edit_make(&e, true, 0, week, &out);
    if (out.code < 200u || out.code > 409u || (out.code >= 300u && out.word == NULL)) {
        abort();
    }
    return 0;
}

#ifdef AGAINST
static bool any(void *to, enum json_is is, const char *text, int32_t v) {
    return true;
}
int main(void) {
    static char line[10000];
    while (fgets(line, sizeof line, stdin) != NULL) {
        struct config_json j = {0};
        enum json_state    s = JSON_GOES_ON;
        for (const char *c = line; *c != '\n' && s == JSON_GOES_ON; c++) {
            s = config_json_put(&j, *c, any, NULL);
        }
        puts(s == JSON_REFUSED                               ? "deep"
             : s == JSON_GOES_ON && config_json_is_whole(&j) ? "yes"
                                                             : "no");
    }
}
#endif
