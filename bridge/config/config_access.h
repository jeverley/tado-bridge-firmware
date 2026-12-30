#ifndef CONFIG_ACCESS_H
#define CONFIG_ACCESS_H

/* The key of the integrations (docs/integration-api.md "The key"): one for the home, kept in the
 * framework's store, and how a program shows that it has it. That is HTTP Digest with SHA-256
 * (RFC 7616): the key itself is never sent. Each answer covers a number that the bridge gave out
 * and a count that goes up, so one that was overheard is worth nothing a second time. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ACCESS_KEY_LEN 16u
#define ACCESS_USER    "api"
#define ACCESS_REALM   "tado-bridge"
/* A program that sends no nonce of the last ACCESS_NONCES that were used only has to ask twice. */
#define ACCESS_NONCES    4u
#define ACCESS_NONCE_MAX 33u /* as text, with its NUL */

/* A new key takes the place of the old one, which ends at once. False if it was not kept. */
bool config_access_make(uint32_t now_ms);
bool config_access_remove(uint32_t now_ms);
bool config_access_get(uint8_t key[ACCESS_KEY_LEN]); /* false if there is none */
/* How long ago the key was last used. False if it was not since the bridge started. */
bool config_access_used_get(uint32_t *ago_s);

enum access {
    ACCESS_NO,
    ACCESS_STALE, /* the key is right, the nonce is not: it asks again with a new one */
    ACCESS_OK,
};
/* What follows "Authorization:", which is taken apart. target: "GET:/api/v1/zones". */
enum access config_access_check(char *said, const char *target);
/* The next nonce to give out, and its text. */
uint32_t config_access_nonce_next(void);
void     config_access_nonce_text(uint32_t nonce, char out[ACCESS_NONCE_MAX]);

#endif
