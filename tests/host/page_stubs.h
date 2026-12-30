#ifndef PAGE_STUBS_H
#define PAGE_STUBS_H
/* What config_page.c needs of the rest, for the tests that are not about the home: a list
 * of 80 pieces, one change, and nothing else. Included by test_web_tcp.c and test_page_update.c. */
#include "bridge.h"
#include "bridge_listener.h"
#include "config/config_access.h"
#include "config/config_change.h"
#include "config/config_edit.h"
#include "config/config_state.h"
#include "config/config_status.h"
#include "config_page.h"

/* The integrations' requests have a test of their own (test_config_api.c). */
bool config_access_get(uint8_t key[16]) {
    return false;
}
enum access config_access_check(char *said, const char *target) {
    return ACCESS_NO;
}
uint32_t config_access_nonce_next(void) {
    return 0;
}
void config_access_nonce_text(uint32_t nonce, char out[ACCESS_NONCE_MAX]) {
    *out = 0;
}
static unsigned changes, taken;
bool config_edit_start(struct config_edit *e, const struct state_of *of, const char *method) {
    taken = 0;
    return strcmp(method, "PATCH") == 0;
}
void config_edit_methods_get(uint8_t kind, char out[EDIT_METHODS_MAX]) {
    out[0] = '\0';
}
void config_edit_put(struct config_edit *e, char c) {
    CHECK(c == "a change"[taken]);
    taken++;
}
void config_edit_make(struct config_edit *e,
                      bool                is_owner,
                      uint32_t            now_ms,
                      uint8_t            *week,
                      struct edit_result *out) {
    CHECK(taken == 8u && is_owner);
    changes++;
    *out = (struct edit_result){.code = 201, .zone = 7};
}
uint16_t config_edit_code(enum bridge_rc rc) {
    return 409;
}
bool config_state_find(const char *path, struct state_of *of) {
    of->kind = STATE_ZONES;
    return strcmp(path, "zones") == 0;
}
uint32_t config_state_sum(uint32_t sum, const char *s, size_t n) {
    return sum;
}
size_t config_week_next(
    unsigned *at, uint8_t zone, const uint8_t *week, size_t n, uint32_t ends, char *out) {
    return 0;
}
const char *config_change_word(enum bridge_rc rc) {
    return "";
}
enum bridge_rc bridge_schedule_get(uint8_t zone, uint8_t out[BRIDGE_SCHEDULE_MAX], size_t *n) {
    return BRIDGE_NO_ZONE;
}
enum bridge_rc bridge_schedule_ends_get(uint8_t zone, uint32_t *ends) {
    return BRIDGE_NO_ZONE;
}
#define PIECES 80u
size_t config_state_next(const struct state_of *of, unsigned *at, char *out, uint32_t *sum) {
    return *at == PIECES ? 0 : (size_t)snprintf(out, PAGE_PIECE_MAX, "piece %03u%0300u\n", (*at)++, 0u);
}
size_t config_listener_text(char *out) {
    return 0 * (size_t)out[0];
}
const struct bridge_listener *bridge_listener_get(void) {
    return NULL;
}
size_t config_status_text(char *out) {
    return (size_t)snprintf(out, PAGE_PIECE_MAX, "how it is\n");
}

#endif
