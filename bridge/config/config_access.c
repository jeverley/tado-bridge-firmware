#include "config/config_access.h"

#include "board_interface.h"
#include "bridge.h"
#include "bridge_manage.h"

#include <stdio.h>
#include <string.h>

/* In BRIDGE_KVS_DOMAIN_FRAMEWORK, after coordinator/zone_config.h's. */
#define ACCESS_KVS_KEY 0x07u
#define SHA_LEN        32u
#define CNONCE_MAX     64u

/* A nonce is its number and a hash of that with the secret, so the bridge knows its own without a
 * list of them. The list has those that were used, the last one first, with the highest count. One
 * that is not in it is good only if it is newer than each that fell out of it. */
static struct {
    uint8_t  secret[16];
    bool     has_secret; /* a new one each start, and with each key */
    bool     was_used;
    uint32_t used_s; /* the bridge's uptime then */
    uint32_t last, floor;
    struct {
        uint32_t nonce, count;
    } seen[ACCESS_NONCES];
} access;

/* --- The key -------------------------------------------------------------------- */
static uint32_t up_s(void) {
    struct bridge_info info;
    bridge_info_get(&info);
    return info.up_s;
}

bool config_access_get(uint8_t key[ACCESS_KEY_LEN]) {
    size_t n     = 0;
    bool   found = false;
    return bridge_kvs_get(
               BRIDGE_KVS_DOMAIN_FRAMEWORK, ACCESS_KVS_KEY, key, ACCESS_KEY_LEN, &n, &found)
           && found && n == ACCESS_KEY_LEN;
}

bool config_access_make(uint32_t now_ms) {
    uint8_t key[ACCESS_KEY_LEN];
    board_random_get(key, sizeof key);
    if (!bridge_kvs_set(BRIDGE_KVS_DOMAIN_FRAMEWORK, ACCESS_KVS_KEY, key, sizeof key, now_ms)) {
        return false;
    }
    memset(&access, 0, sizeof access);
    return true;
}

bool config_access_remove(uint32_t now_ms) {
    if (!bridge_kvs_remove(BRIDGE_KVS_DOMAIN_FRAMEWORK, ACCESS_KVS_KEY, now_ms)) {
        return false;
    }
    memset(&access, 0, sizeof access);
    return true;
}

bool config_access_used_get(uint32_t *ago_s) {
    *ago_s = access.was_used ? up_s() - access.used_s : 0;
    return access.was_used;
}

/* --- Nonces ---------------------------------------------------------------------- */
static void hex_of(const uint8_t *b, size_t n, char *out) {
    static const char DIGITS[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        *out++ = DIGITS[b[i] >> 4];
        *out++ = DIGITS[b[i] & 15u];
    }
    *out = '\0';
}

void config_access_nonce_text(uint32_t nonce, char out[ACCESS_NONCE_MAX]) {
    uint8_t in[sizeof access.secret + 4u], sha[SHA_LEN];
    if (!access.has_secret) {
        board_random_get(access.secret, sizeof access.secret);
        access.has_secret = true;
    }
    memcpy(in, access.secret, sizeof access.secret);
    for (unsigned i = 0; i < 4u; i++) {
        in[sizeof access.secret + i] = (uint8_t)(nonce >> (24u - 8u * i));
    }
    board_sha256_get(in, sizeof in, sha);
    hex_of(in + sizeof access.secret, 4u, out);
    hex_of(sha, (ACCESS_NONCE_MAX - 1u) / 2u - 4u, out + 8);
}

uint32_t config_access_nonce_next(void) {
    return ++access.last;
}

/* Eight digits. */
static bool number_read(const char *s, uint32_t *v) {
    unsigned i = 0;
    for (*v = 0; i < 8u; i++, s++) {
        const char c = *s;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
        *v = *v << 4 | (uint32_t)(c <= '9' ? c - '0' : c - 'a' + 10);
    }
    return true;
}

/* All of it is looked at, so the time it takes does not tell where they differ. */
static bool is_same(const char *a, const char *b, size_t n) {
    uint8_t x = 0;
    while (n--) {
        x |= (uint8_t)(*a++ ^ *b++);
    }
    return x == 0;
}

/* True if the nonce is ours and was not used with this count or a higher one. */
static bool nonce_use(const char *text, uint32_t count) {
    char     ours[ACCESS_NONCE_MAX];
    uint32_t nonce;
    if (!number_read(text, &nonce)) {
        return false;
    }
    config_access_nonce_text(nonce, ours);
    if (!is_same(text, ours, sizeof ours - 1u)) {
        return false;
    }
    unsigned i = 0;
    while (i < ACCESS_NONCES && access.seen[i].nonce != nonce) {
        i++;
    }
    if (i == ACCESS_NONCES) {
        if (nonce <= access.floor || count == 0) {
            return false;
        }
        i = ACCESS_NONCES - 1u; /* the one that was not used for longest goes */
        if (access.seen[i].nonce > access.floor) {
            access.floor = access.seen[i].nonce;
        }
    } else if (count <= access.seen[i].count) {
        return false;
    }
    memmove(&access.seen[1], &access.seen[0], i * sizeof access.seen[0]);
    access.seen[0].nonce = nonce;
    access.seen[0].count = count;
    return true;
}

/* --- What a program says ----------------------------------------------------------- */
enum { USER, REALM, NONCE, URI, RESPONSE, QOP, COUNT, CNONCE, ALGORITHM, SAID_N };

static bool is_named(const char *s, size_t n, const char *name) {
    for (; n != 0 && *name; n--, s++, name++) {
        if ((*s >= 'A' && *s <= 'Z' ? (char)(*s + 'a' - 'A') : *s) != *name) {
            return false;
        }
    }
    return n == 0 && *name == '\0';
}

/* Each value ends with a NUL in its place. False if it is not in the header's form, or something is
 * said twice. */
static bool said_read(char *s, const char *said[SAID_N]) {
    static const char *const NAMES[SAID_N] = {
        "username", "realm", "nonce", "uri", "response", "qop", "nc", "cnonce", "algorithm"};
    if (!is_named(s, strcspn(s, " "), "digest")) {
        return false;
    }
    s += 6;
    for (;;) {
        s += strspn(s, " \t,");
        if (*s == '\0') {
            return true;
        }
        const char  *name = s;
        const size_t n    = strcspn(s, " \t=");
        s += n;
        s += strspn(s, " \t");
        if (n == 0 || *s++ != '=') {
            return false;
        }
        s += strspn(s, " \t");
        char *value;
        if (*s == '"') {
            value = ++s;
            s += strcspn(s, "\"\\"); /* nothing that we take has a character to escape */
            if (*s != '"') {
                return false;
            }
            *s++ = '\0';
            if (*s != '\0' && strchr(" \t,", *s) == NULL) {
                return false;
            }
        } else {
            value = s;
            s += strcspn(s, " \t,");
            if (*s != '\0') {
                *s++ = '\0';
            }
        }
        for (unsigned i = 0; i < SAID_N; i++) {
            if (is_named(name, n, NAMES[i])) {
                if (said[i] != NULL) {
                    return false;
                }
                said[i] = value;
            }
        }
    }
}

static void sha_text(const char *s, char out[2u * SHA_LEN + 1u]) {
    uint8_t sha[SHA_LEN];
    board_sha256_get((const uint8_t *)s, strlen(s), sha);
    hex_of(sha, sizeof sha, out);
}

enum access config_access_check(char *text, const char *target) {
    const char *said[SAID_N] = {0};
    uint8_t     key[ACCESS_KEY_LEN];
    uint32_t    count;
    if (!config_access_get(key) || !said_read(text, said)) {
        return ACCESS_NO;
    }
    for (unsigned i = 0; i < SAID_N; i++) {
        if (said[i] == NULL) {
            return ACCESS_NO;
        }
    }
    const char *uri = strchr(target, ':');
    if (strcmp(said[USER], ACCESS_USER) != 0 || strcmp(said[REALM], ACCESS_REALM) != 0
        || strcmp(said[ALGORITHM], "SHA-256") != 0 || strcmp(said[QOP], "auth") != 0 || uri == NULL
        || strcmp(said[URI], uri + 1) != 0 || strlen(said[NONCE]) != ACCESS_NONCE_MAX - 1u
        || strlen(said[RESPONSE]) != 2u * SHA_LEN || strlen(said[COUNT]) != 8u
        || !number_read(said[COUNT], &count) || strlen(said[CNONCE]) > CNONCE_MAX) {
        return ACCESS_NO;
    }
    /* SHA-256 of "<that of user:realm:key>:nonce:nc:cnonce:auth:<that of the target>" */
    char       all[2u * (2u * SHA_LEN) + ACCESS_NONCE_MAX + 8u + CNONCE_MAX + 11u];
    const char start[] = ACCESS_USER ":" ACCESS_REALM ":";
    memcpy(all, start, sizeof start);
    hex_of(key, sizeof key, all + sizeof start - 1u);
    sha_text(all, all);
    size_t n = 2u * SHA_LEN;
    n += (size_t)snprintf(
        all + n, sizeof all - n, ":%s:%s:%s:auth:", said[NONCE], said[COUNT], said[CNONCE]);
    sha_text(target, all + n);
    sha_text(all, all);
    if (!is_same(all, said[RESPONSE], 2u * SHA_LEN)) {
        return ACCESS_NO;
    }
    if (!nonce_use(said[NONCE], count)) {
        return ACCESS_STALE;
    }
    access.was_used = true;
    access.used_s   = up_s();
    return ACCESS_OK;
}
