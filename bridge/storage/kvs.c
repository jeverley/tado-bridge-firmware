/* The key-value stores of the framework and a local protocol: an arena in RAM each, its record in
 * two storage slots (bridge/storage/kvs.h). */
#include "storage/kvs.h"

#include "board_interface.h"
#include "bridge_internal.h"

#include <string.h>

#define ENTRY_HDR 4u

#if defined BRIDGE_RECORDS && BRIDGE_RECORDS && BRIDGE_PROTOCOL_KVS
#error "a local protocol has records or a key-value store: both use the same units"
#endif

struct store {
    enum board_area area;
    uint8_t        *arena;
    uint16_t        size;
    uint16_t        used;
    /* The net task bumps gen on every change; the radio task writes the arena
     * and then records the gen it wrote. changed_at: when gen last moved. */
    uint32_t gen, written_gen, changed_at;
    /* After a failed write: when, and how long until the next try (0: none failed). */
    uint32_t failed_at, retry_ms;
    bool     hurry; /* the next write does not wait for more changes */
    /* The newest valid slot (0: A, 1: B) and its seq, if any. */
    bool     have_newest;
    unsigned newest;
    uint32_t newest_seq;
};

static uint8_t framework_arena[KVS_ARENA];
#if BRIDGE_PROTOCOL_KVS
static uint8_t protocol_arena[KVS_PROTOCOL_ARENA];
#endif
static struct store stores[KVS_STORES] = {
    [KVS_FRAMEWORK] = {.area  = BOARD_AREA_RECORD,
                       .arena = framework_arena,
                       .size  = sizeof framework_arena},
#if BRIDGE_PROTOCOL_KVS
    [KVS_PROTOCOL] = {.area  = BOARD_AREA_PROTOCOL,
                      .arena = protocol_arena,
                      .size  = sizeof protocol_arena},
#endif
};
static bool ready;
static bool flash_ok;

/* The store that has a domain; NULL if this image keeps none for a protocol. */
static struct store *store_of(uint8_t domain) {
    const unsigned s = domain == BRIDGE_KVS_DOMAIN_FRAMEWORK ? KVS_FRAMEWORK : KVS_PROTOCOL;
    return s < KVS_STORES ? &stores[s] : NULL;
}

static uint32_t slot_at(unsigned slot) {
    return slot * BOARD_FLASH_UNIT;
}

static uint32_t crc_update(uint32_t c, const uint8_t *p, size_t n) {
    while (n--) {
        c ^= *p++;
        for (unsigned b = 0; b < 8; b++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return c;
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v) {
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16);
}

/* Does the arena's first n bytes hold whole entries and nothing else? */
static bool arena_well_formed(const uint8_t *a, size_t n) {
    size_t at = 0;
    while (at < n) {
        if (n - at < ENTRY_HDR) {
            return false;
        }
        size_t len = get16(a + at + 2);
        if (len > KVS_VALUE_MAX || len > n - at - ENTRY_HDR) {
            return false;
        }
        at += ENTRY_HDR + len;
    }
    return true;
}

/* --- Radio task -------------------------------------------------------------- */

/* A slot's record, if valid: its seq and length. The arena bytes are read
 * into arena only when into_arena is set. */
static bool slot_check(struct store *k, unsigned s, uint32_t *seq, uint16_t *len, bool into_arena) {
    uint8_t hdr[KVS_HDR];
    if (!board_flash_read(k->area, slot_at(s), hdr, sizeof hdr)) {
        return false;
    }
    uint16_t n = get16(hdr + 6);
    if (get32(hdr) != KVS_MAGIC || get16(hdr + 4) != KVS_VERSION || n > k->size) {
        return false;
    }
    uint32_t c = crc_update(0xFFFFFFFFu, hdr, sizeof hdr);
    uint8_t  buf[BOARD_FLASH_XFER];
    for (uint32_t at = 0; at < n;) {
        size_t m = n - at < sizeof buf ? n - at : sizeof buf;
        if (!board_flash_read(k->area, slot_at(s) + KVS_HDR + at, buf, m)) {
            return false;
        }
        c = crc_update(c, buf, m);
        if (into_arena) {
            memcpy(k->arena + at, buf, m);
        }
        at += (uint32_t)m;
    }
    uint8_t tail[4];
    if (!board_flash_read(k->area, slot_at(s) + KVS_HDR + n, tail, sizeof tail)
        || get32(tail) != ~c) {
        return false;
    }
    *seq = get32(hdr + 8);
    *len = n;
    return true;
}

/* A record that another image could take, newer than the other slot's if that is valid. */
static bool too_long(const struct store *k, unsigned s, bool other, uint32_t other_seq) {
    uint8_t hdr[KVS_HDR];
    return board_flash_read(k->area, slot_at(s), hdr, sizeof hdr) && get32(hdr) == KVS_MAGIC
           && get16(hdr + 4) == KVS_VERSION && get16(hdr + 6) > k->size
           && get16(hdr + 6) <= KVS_ARENA_MAX && (!other || get32(hdr + 8) > other_seq);
}

static void load(struct store *k, struct kvs_boot_info *info) {
    uint32_t seq[2] = {0};
    uint16_t len[2];
    bool     ok[2];
    for (unsigned s = 0; s < 2; s++) {
        ok[s] = slot_check(k, s, &seq[s], &len[s], false);
    }
    info->too_long =
        (!ok[0] && too_long(k, 0, ok[1], seq[1])) || (!ok[1] && too_long(k, 1, ok[0], seq[0]));
    if (!ok[0] && !ok[1]) {
        return;
    }
    unsigned pick = (ok[0] && (!ok[1] || seq[0] >= seq[1])) ? 0u : 1u;
    /* The next write must rank above every valid record, loaded or
     * not, or a boot would take an older one over it. */
    k->have_newest = true;
    k->newest      = pick;
    k->newest_seq  = seq[pick];
    /* The newest, read again into the arena; if that read goes
     * badly, the other valid record, so a passing read error does
     * not lose the pairings. The next write then goes over the slot
     * that read badly. */
    for (unsigned i = 0; i < 2u && !info->found; i++) {
        unsigned s = i == 0u ? pick : 1u - pick;
        uint32_t s2;
        uint16_t l2;
        if (ok[s] && slot_check(k, s, &s2, &l2, true) && s2 == seq[s]
            && arena_well_formed(k->arena, l2)) {
            k->used     = l2;
            k->newest   = s;
            info->found = true;
            info->seq   = s2;
            info->used  = l2;
        } else {
            memset(k->arena, 0, k->size); /* a record that read badly is not used */
        }
    }
}

void kvs_boot(bool flash, struct kvs_boot_info info[KVS_STORES]) {
    memset(info, 0, KVS_STORES * sizeof *info);
    flash_ok = flash;
    for (unsigned i = 0; i < KVS_STORES; i++) {
        info[i].flash = flash;
        if (flash) {
            load(&stores[i], &info[i]);
        }
        stores[i].gen = stores[i].written_gen = 0;
        stores[i].retry_ms                    = 0;
        stores[i].hurry                       = false;
    }
    __atomic_store_n(&ready, true, __ATOMIC_RELEASE);
}

/* The other task may have noted `since` after now_ms was read. */
static bool passed(uint32_t now_ms, uint32_t since, uint32_t ms) {
    return !bridge_is_older(now_ms, since) && now_ms - since >= ms;
}

bool kvs_is_due(enum kvs_store s, uint32_t now_ms) {
    const struct store *k = &stores[s];
    if (!flash_ok || !__atomic_load_n(&ready, __ATOMIC_ACQUIRE)
        || (k->retry_ms != 0 && !passed(now_ms, k->failed_at, k->retry_ms))) {
        return false;
    }
    board_lock();
    bool due =
        k->gen != k->written_gen && passed(now_ms, k->changed_at, k->hurry ? 0u : KVS_SETTLE_MS);
    board_unlock();
    return due;
}

/* Chunked programming that never crosses a page: the record starts on a
 * sector boundary and chunks are BOARD_FLASH_XFER-aligned within it. */
struct writer {
    const struct store *k;
    unsigned            slot;
    uint32_t            at;
    uint8_t             buf[BOARD_FLASH_XFER];
    size_t              fill;
    uint32_t            crc;
    bool                ok;
};

static void w_flush(struct writer *w) {
    if (w->ok && w->fill) {
        w->ok = board_flash_program(w->k->area, slot_at(w->slot) + w->at, w->buf, w->fill);
        w->at += (uint32_t)w->fill;
        w->fill = 0;
    }
}

static void w_put(struct writer *w, const uint8_t *p, size_t n, bool crc) {
    if (crc) {
        w->crc = crc_update(w->crc, p, n);
    }
    while (n && w->ok) {
        size_t k = sizeof w->buf - w->fill;
        k        = k < n ? k : n;
        memcpy(w->buf + w->fill, p, k);
        w->fill += k;
        p += k;
        n -= k;
        if (w->fill == sizeof w->buf) {
            w_flush(w);
        }
    }
}

/* Does the newest record, valid as a boot would find it, already hold the
 * arena as it was at gen g? */
static bool stored(struct store *k, uint32_t g, uint16_t n) {
    uint32_t seq;
    uint16_t len;
    bool     same = k->have_newest && slot_check(k, k->newest, &seq, &len, false) && len == n;
    for (uint32_t at = 0; at < n && same;) {
        uint8_t buf[BOARD_FLASH_XFER];
        size_t  m = n - at < sizeof buf ? n - at : sizeof buf;
        same      = board_flash_read(k->area, slot_at(k->newest) + KVS_HDR + at, buf, m);
        board_lock();
        same = same && k->gen == g && memcmp(buf, k->arena + at, m) == 0;
        board_unlock();
        at += (uint32_t)m;
    }
    return same;
}

static enum kvs_run_rc run(struct store *k, uint32_t now_ms, uint32_t *seq) {
    board_lock();
    uint32_t g = k->gen;
    uint16_t n = k->used;
    board_unlock();

    unsigned target = k->have_newest ? 1u - k->newest : 0u;
    uint32_t s      = k->have_newest ? k->newest_seq + 1u : 1u;
    *seq            = s;

    if (stored(k, g, n)) { /* a change that was undone: no erase (wear) */
        *seq = k->newest_seq;
        board_lock();
        k->written_gen = g;
        k->hurry       = k->hurry && k->gen != g; /* one for a newer change stays */
        board_unlock();
        k->retry_ms = 0;
        return KVS_SAME;
    }
    board_lock();
    const bool moved = k->gen != g;
    board_unlock();
    if (moved) {
        return KVS_CHANGED; /* before the erase, so it costs none */
    }

    board_flash_open(k->area);
    enum kvs_run_rc rc = KVS_FLASH_FAIL;
    if (board_flash_erase(k->area, target)) {
        struct writer w = {.k = k, .slot = target, .crc = 0xFFFFFFFFu, .ok = true};
        uint8_t       hdr[KVS_HDR];
        put32(hdr, KVS_MAGIC);
        put16(hdr + 4, KVS_VERSION);
        put16(hdr + 6, n);
        put32(hdr + 8, s);
        w_put(&w, hdr, sizeof hdr, true);
        bool same = true;
        for (uint32_t at = 0; at < n && w.ok && same;) {
            uint8_t chunk[BOARD_FLASH_XFER];
            size_t  m = n - at < sizeof chunk ? n - at : sizeof chunk;
            board_lock();
            same = k->gen == g;
            memcpy(chunk, k->arena + at, m);
            board_unlock();
            if (same) {
                w_put(&w, chunk, m, true);
                at += (uint32_t)m;
            }
        }
        board_lock();
        same = same && k->gen == g;
        board_unlock();
        if (!same) {
            rc = KVS_CHANGED; /* the CRC is never written: the slot stays invalid */
        } else if (w.ok) {
            uint8_t tail[4];
            put32(tail, ~w.crc);
            w_put(&w, tail, sizeof tail, false);
            w_flush(&w);
            uint32_t back_seq;
            uint16_t back_len;
            if (w.ok && slot_check(k, target, &back_seq, &back_len, false) && back_seq == s
                && back_len == n) {
                k->have_newest = true;
                k->newest      = target;
                k->newest_seq  = s;
                board_lock();
                k->written_gen = g;
                k->hurry       = k->hurry && k->gen != g; /* one for a newer change stays */
                board_unlock();
                rc = KVS_WROTE;
            }
        }
    }
    board_flash_close(k->area);
    if (rc == KVS_FLASH_FAIL) {
        /* Each try erases a sector, so a flash that keeps failing is tried
         * ever less often. */
        k->failed_at = now_ms;
        k->retry_ms  = k->retry_ms == 0                      ? KVS_SETTLE_MS
                       : k->retry_ms < KVS_RETRY_MAX_MS / 2u ? 2u * k->retry_ms
                                                             : KVS_RETRY_MAX_MS;
    } else if (rc == KVS_WROTE) {
        k->retry_ms = 0;
    }
    return rc;
}

enum kvs_run_rc kvs_run(enum kvs_store s, uint32_t now_ms, uint32_t *seq) {
    return run(&stores[s], now_ms, seq);
}

/* Reset: 0 none, 1 requested, 3 being applied, 2 applied. Whichever task
 * moves it from 1 to 3 applies it (bridge_kvs_reset_apply()). */
static uint8_t reset_state;
static uint8_t reset_drop[KVS_RESET_DROP_MAX];
static size_t  reset_ndrop;
static bool    frozen;

void bridge_kvs_reset_request(const uint8_t *drop, size_t n) {
    n = n < KVS_RESET_DROP_MAX ? n : KVS_RESET_DROP_MAX;
    memcpy(reset_drop, drop, n);
    reset_ndrop = n;
    __atomic_store_n(&reset_state, 1u, __ATOMIC_RELEASE);
}

bool bridge_kvs_reset_is_applied(void) {
    return __atomic_load_n(&reset_state, __ATOMIC_ACQUIRE) == 2u;
}

static bool finish(struct store *k, uint32_t now_ms) {
    uint32_t              seq;
    const enum kvs_run_rc rc = run(k, now_ms, &seq);
    if (rc != KVS_WROTE && rc != KVS_SAME) {
        return false; /* the old record stands: the reset did not happen */
    }
    board_flash_open(k->area);
    bool ok = board_flash_erase(k->area, 1u - k->newest);
    board_flash_close(k->area);
    return ok;
}

bool kvs_reset_finish(uint32_t now_ms) {
    if (!bridge_kvs_reset_is_applied() || !flash_ok) {
        return false;
    }
    bool ok = true;
    for (unsigned i = KVS_STORES; i-- > 0;) { /* the protocol's keys first */
        ok = finish(&stores[i], now_ms) && ok;
    }
    return ok;
}

/* --- Net task ---------------------------------------------------------------- */

bool bridge_kvs_is_ready(void) {
    return __atomic_load_n(&ready, __ATOMIC_ACQUIRE);
}

uint32_t kvs_hurry(enum kvs_store s) {
    struct store *k = &stores[s];
    board_lock();
    k->hurry         = k->gen != k->written_gen;
    const uint32_t g = k->gen;
    board_unlock();
    return g;
}

bool kvs_is_written(enum kvs_store s, uint32_t state) {
    board_lock();
    const bool written = !flash_ok || (int32_t)(stores[s].written_gen - state) >= 0;
    board_unlock();
    return written;
}

bool kvs_is_saved(void) {
    bool saved = flash_ok;
    board_lock();
    for (unsigned i = 0; i < KVS_STORES; i++) {
        saved = saved && stores[i].gen == stores[i].written_gen;
    }
    board_unlock();
    return saved;
}

uint32_t bridge_kvs_writes_get(void) {
    return __atomic_load_n(&stores[KVS_FRAMEWORK].newest_seq, __ATOMIC_RELAXED);
}

size_t kvs_used_get(enum kvs_store s) {
    return stores[s].used;
}

/* Offset of the entry, or -1. Net task: it is the only writer, so it reads
 * without the lock. */
static long find(const struct store *k, uint8_t domain, uint8_t key) {
    for (size_t at = 0; k != NULL && at < k->used; at += ENTRY_HDR + get16(k->arena + at + 2)) {
        if (k->arena[at] == domain && k->arena[at + 1] == key) {
            return (long)at;
        }
    }
    return -1;
}

/* Called with the lock held. */
static void changed(struct store *k, uint32_t now_ms) {
    k->gen++;
    k->changed_at = now_ms;
}

static void cut(struct store *k, size_t at, uint32_t now_ms) {
    size_t len = ENTRY_HDR + get16(k->arena + at + 2);
    board_lock();
    memmove(k->arena + at, k->arena + at + len, k->used - at - len);
    k->used = (uint16_t)(k->used - len);
    memset(k->arena + k->used, 0, len);
    changed(k, now_ms);
    board_unlock();
}

bool bridge_kvs_reset_is_pending(void) {
    return __atomic_load_n(&reset_state, __ATOMIC_ACQUIRE) == 1u;
}

static void purge(uint8_t domain, uint32_t now_ms);

void bridge_kvs_reset_apply(uint32_t now_ms) {
    /* The net task and, if the net task does not answer, the radio task
     * both try: only the one that claims the reset applies it. */
    uint8_t want = 1u;
    if (!__atomic_compare_exchange_n(
            &reset_state, &want, 3u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return;
    }
    for (size_t i = 0; i < reset_ndrop; i++) {
        purge(reset_drop[i], now_ms);
    }
    frozen = true; /* nothing the ADK does now may come back */
    __atomic_store_n(&reset_state, 2u, __ATOMIC_RELEASE);
}

/* From the reset's request on, the store refuses changes from the net
 * task: only the reset itself changes the arena. */
static bool closed(void) {
    return frozen || __atomic_load_n(&reset_state, __ATOMIC_ACQUIRE) != 0u;
}

bool bridge_kvs_get(uint8_t domain, uint8_t key, void *out, size_t max, size_t *len, bool *found) {
    *found = false;
    if (len) {
        *len = 0;
    }
    if (!bridge_kvs_is_ready()) {
        return false;
    }
    struct store *k  = store_of(domain);
    long          at = find(k, domain, key);
    if (at >= 0) {
        size_t n = get16(k->arena + at + 2);
        if (out && max) {
            memcpy(out, k->arena + at + ENTRY_HDR, n < max ? n : max);
        }
        if (len) {
            *len = n;
        }
        *found = true;
    }
    return true;
}

bool kvs_is_same(uint8_t domain, uint8_t key, size_t len, size_t off, const void *val, size_t n) {
    const struct store *k  = store_of(domain);
    const long          at = bridge_kvs_is_ready() ? find(k, domain, key) : -1;
    return at >= 0 && get16(k->arena + at + 2) == len && off <= len && n <= len - off
           && memcmp(k->arena + at + ENTRY_HDR + off, val, n) == 0;
}

bool bridge_kvs_set(uint8_t domain, uint8_t key, const void *val, size_t len, uint32_t now_ms) {
    if (!bridge_kvs_is_ready() || closed() || len > KVS_VALUE_MAX || (len && val == NULL)) {
        return false;
    }
    struct store *k  = store_of(domain);
    long          at = find(k, domain, key);
    if (at >= 0 && get16(k->arena + at + 2) == len) {
        if (memcmp(k->arena + at + ENTRY_HDR, val, len) == 0) {
            return true; /* unchanged: nothing to write */
        }
        board_lock();
        memcpy(k->arena + at + ENTRY_HDR, val, len);
        changed(k, now_ms);
        board_unlock();
        return true;
    }
    if (k == NULL) {
        return false;
    }
    size_t free_bytes = k->size - k->used + (at >= 0 ? ENTRY_HDR + get16(k->arena + at + 2) : 0u);
    if (ENTRY_HDR + len > free_bytes) {
        return false;
    }
    if (at >= 0) {
        cut(k, (size_t)at, now_ms);
    }
    board_lock();
    uint8_t *e = k->arena + k->used;
    e[0]       = domain;
    e[1]       = key;
    put16(e + 2, (uint16_t)len);
    if (len) {
        memcpy(e + ENTRY_HDR, val, len);
    }
    k->used = (uint16_t)(k->used + ENTRY_HDR + len);
    changed(k, now_ms);
    board_unlock();
    return true;
}

bool bridge_kvs_remove(uint8_t domain, uint8_t key, uint32_t now_ms) {
    if (!bridge_kvs_is_ready() || closed()) {
        return false;
    }
    struct store *k  = store_of(domain);
    long          at = find(k, domain, key);
    if (at >= 0) {
        cut(k, (size_t)at, now_ms);
    }
    return true;
}

static void purge(uint8_t domain, uint32_t now_ms) {
    struct store *k = store_of(domain);
    for (size_t at = 0; k != NULL && at < k->used;) {
        if (k->arena[at] == domain) {
            cut(k, at, now_ms);
        } else {
            at += ENTRY_HDR + get16(k->arena + at + 2);
        }
    }
}

bool bridge_kvs_purge(uint8_t domain, uint32_t now_ms) {
    if (!bridge_kvs_is_ready() || closed()) {
        return false;
    }
    purge(domain, now_ms);
    return true;
}

bool bridge_kvs_visit(uint8_t domain, bool (*fn)(void *ctx, uint8_t key), void *ctx) {
    if (!bridge_kvs_is_ready()) {
        return false;
    }
    const struct store *k = store_of(domain);
    for (size_t at = 0; k != NULL && at < k->used;) {
        if (k->arena[at] != domain) {
            at += ENTRY_HDR + get16(k->arena + at + 2);
            continue;
        }
        uint8_t  key    = k->arena[at + 1];
        uint16_t before = k->used;
        if (!fn(ctx, key)) {
            break;
        }
        if (k->used == before) {
            at += ENTRY_HDR + get16(k->arena + at + 2); /* not removed: step over it */
        }
    }
    return true;
}
