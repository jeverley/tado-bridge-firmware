/* The local protocol's key-value store: the arena in RAM, its record in
 * two storage slots (src/local/model/local_kvs.h). */
#include "local_kvs.h"

#include "local/framework_port.h"

#include <string.h>

#define ENTRY_HDR 4u

static uint8_t  arena[LOCAL_KVS_ARENA];
static uint16_t used;
static bool     ready;
static bool     flash_ok;

/* The net task bumps gen on every change; the radio task writes the arena
 * and then records the gen it wrote. changed_at: when gen last moved. */
static uint32_t gen, written_gen, changed_at;
/* After a failed write: when, and how long until the next try (0: none failed). */
static uint32_t failed_at, retry_ms;

/* The newest valid slot (0: A, 1: B) and its seq, if any. */
static bool     have_newest;
static unsigned newest;
static uint32_t newest_seq;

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
        if (len > LOCAL_KVS_VALUE_MAX || len > n - at - ENTRY_HDR) {
            return false;
        }
        at += ENTRY_HDR + len;
    }
    return true;
}

/* --- Radio task -------------------------------------------------------------- */

/* A slot's record, if valid: its seq and length. The arena bytes are read
 * into arena only when into_arena is set. */
static bool slot_check(unsigned s, uint32_t *seq, uint16_t *len, bool into_arena) {
    uint8_t hdr[LOCAL_KVS_HDR];
    if (!port_flash_read(PORT_AREA_RECORD, s * PORT_FLASH_UNIT, hdr, sizeof hdr)) {
        return false;
    }
    uint16_t n = get16(hdr + 6);
    if (get32(hdr) != LOCAL_KVS_MAGIC || get16(hdr + 4) != LOCAL_KVS_VERSION
        || n > LOCAL_KVS_ARENA) {
        return false;
    }
    uint32_t c = crc_update(0xFFFFFFFFu, hdr, sizeof hdr);
    uint8_t  buf[PORT_FLASH_XFER];
    for (uint32_t at = 0; at < n;) {
        size_t k = n - at < sizeof buf ? n - at : sizeof buf;
        if (!port_flash_read(PORT_AREA_RECORD, s * PORT_FLASH_UNIT + LOCAL_KVS_HDR + at, buf, k)) {
            return false;
        }
        c = crc_update(c, buf, k);
        if (into_arena) {
            memcpy(arena + at, buf, k);
        }
        at += (uint32_t)k;
    }
    uint8_t tail[4];
    if (!port_flash_read(
            PORT_AREA_RECORD, s * PORT_FLASH_UNIT + LOCAL_KVS_HDR + n, tail, sizeof tail)
        || get32(tail) != ~c) {
        return false;
    }
    *seq = get32(hdr + 8);
    *len = n;
    return true;
}

void local_kvs_boot(bool flash, struct local_kvs_boot_info *info) {
    memset(info, 0, sizeof *info);
    flash_ok    = flash;
    info->flash = flash;
    if (flash) {
        uint32_t seq[2];
        uint16_t len[2];
        bool     ok[2];
        for (unsigned s = 0; s < 2; s++) {
            ok[s] = slot_check(s, &seq[s], &len[s], false);
        }
        if (ok[0] || ok[1]) {
            unsigned pick = (ok[0] && (!ok[1] || seq[0] >= seq[1])) ? 0u : 1u;
            /* The next write must rank above every valid record, loaded or
             * not, or a boot would take an older one over it. */
            have_newest = true;
            newest      = pick;
            newest_seq  = seq[pick];
            /* The newest, read again into the arena; if that read goes
             * badly, the other valid record, so a passing read error does
             * not lose the pairings. The next write then goes over the slot
             * that read badly. */
            for (unsigned k = 0; k < 2u && !info->found; k++) {
                unsigned s = k == 0u ? pick : 1u - pick;
                uint32_t s2;
                uint16_t l2;
                if (ok[s] && slot_check(s, &s2, &l2, true) && s2 == seq[s]
                    && arena_well_formed(arena, l2)) {
                    used        = l2;
                    newest      = s;
                    info->found = true;
                    info->seq   = s2;
                    info->used  = l2;
                } else {
                    memset(arena, 0, sizeof arena); /* a record that read badly is not used */
                }
            }
        }
    }
    gen = written_gen = 0;
    retry_ms          = 0;
    __atomic_store_n(&ready, true, __ATOMIC_RELEASE);
}

bool local_kvs_due(uint32_t now_ms) {
    if (!flash_ok || !__atomic_load_n(&ready, __ATOMIC_ACQUIRE)
        || (retry_ms != 0 && now_ms - failed_at < retry_ms)) {
        return false;
    }
    port_lock();
    bool due = gen != written_gen && now_ms - changed_at >= LOCAL_KVS_SETTLE_MS;
    port_unlock();
    return due;
}

/* Chunked programming that never crosses a page: the record starts on a
 * sector boundary and chunks are PORT_FLASH_XFER-aligned within it. */
struct writer {
    unsigned slot;
    uint32_t at;
    uint8_t  buf[PORT_FLASH_XFER];
    size_t   fill;
    uint32_t crc;
    bool     ok;
};

static void w_flush(struct writer *w) {
    if (w->ok && w->fill) {
        w->ok = port_flash_program(
            PORT_AREA_RECORD, w->slot * PORT_FLASH_UNIT + w->at, w->buf, w->fill);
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
static bool stored(uint32_t g, uint16_t n) {
    uint32_t seq;
    uint16_t len;
    bool     same = have_newest && slot_check(newest, &seq, &len, false) && len == n;
    for (uint32_t at = 0; at < n && same;) {
        uint8_t buf[PORT_FLASH_XFER];
        size_t  k = n - at < sizeof buf ? n - at : sizeof buf;
        same      = port_flash_read(
            PORT_AREA_RECORD, newest * PORT_FLASH_UNIT + LOCAL_KVS_HDR + at, buf, k);
        port_lock();
        same = same && gen == g && memcmp(buf, arena + at, k) == 0;
        port_unlock();
        at += (uint32_t)k;
    }
    return same;
}

enum local_kvs_run_rc local_kvs_run(uint32_t now_ms, uint32_t *seq) {
    port_lock();
    uint32_t g = gen;
    uint16_t n = used;
    port_unlock();

    unsigned target = have_newest ? 1u - newest : 0u;
    uint32_t s      = have_newest ? newest_seq + 1u : 1u;
    *seq            = s;

    if (stored(g, n)) { /* a change that was undone: no erase (wear) */
        *seq = newest_seq;
        port_lock();
        written_gen = g;
        port_unlock();
        retry_ms = 0;
        return LOCAL_KVS_SAME;
    }
    port_lock();
    const bool moved = gen != g;
    port_unlock();
    if (moved) {
        return LOCAL_KVS_CHANGED; /* before the erase, so it costs none */
    }

    port_flash_open(PORT_AREA_RECORD);
    enum local_kvs_run_rc rc = LOCAL_KVS_FLASH_FAIL;
    if (port_flash_erase(PORT_AREA_RECORD, target)) {
        struct writer w = {.slot = target, .crc = 0xFFFFFFFFu, .ok = true};
        uint8_t       hdr[LOCAL_KVS_HDR];
        put32(hdr, LOCAL_KVS_MAGIC);
        put16(hdr + 4, LOCAL_KVS_VERSION);
        put16(hdr + 6, n);
        put32(hdr + 8, s);
        w_put(&w, hdr, sizeof hdr, true);
        bool same = true;
        for (uint32_t at = 0; at < n && w.ok && same;) {
            uint8_t chunk[PORT_FLASH_XFER];
            size_t  k = n - at < sizeof chunk ? n - at : sizeof chunk;
            port_lock();
            same = gen == g;
            memcpy(chunk, arena + at, k);
            port_unlock();
            if (same) {
                w_put(&w, chunk, k, true);
                at += (uint32_t)k;
            }
        }
        port_lock();
        same = same && gen == g;
        port_unlock();
        if (!same) {
            rc = LOCAL_KVS_CHANGED; /* the CRC is never written: the slot stays invalid */
        } else if (w.ok) {
            uint8_t tail[4];
            put32(tail, ~w.crc);
            w_put(&w, tail, sizeof tail, false);
            w_flush(&w);
            uint32_t back_seq;
            uint16_t back_len;
            if (w.ok && slot_check(target, &back_seq, &back_len, false) && back_seq == s
                && back_len == n) {
                have_newest = true;
                newest      = target;
                newest_seq  = s;
                port_lock();
                written_gen = g;
                port_unlock();
                rc = LOCAL_KVS_WROTE;
            }
        }
    }
    port_flash_close(PORT_AREA_RECORD);
    if (rc == LOCAL_KVS_FLASH_FAIL) {
        /* Each try erases a sector, so a flash that keeps failing is tried
         * ever less often. */
        failed_at = now_ms;
        retry_ms  = retry_ms == 0                            ? LOCAL_KVS_SETTLE_MS
                    : retry_ms < LOCAL_KVS_RETRY_MAX_MS / 2u ? 2u * retry_ms
                                                             : LOCAL_KVS_RETRY_MAX_MS;
    } else if (rc == LOCAL_KVS_WROTE) {
        retry_ms = 0;
    }
    return rc;
}

/* Reset: 0 none, 1 requested, 3 being applied, 2 applied. Whichever task
 * moves it from 1 to 3 applies it (local_kvs_reset_apply()). */
static uint8_t reset_state;
static uint8_t reset_drop[LOCAL_KVS_RESET_DROP_MAX];
static size_t  reset_ndrop;
static bool    frozen;

void local_kvs_reset_request(const uint8_t *drop, size_t n) {
    n = n < LOCAL_KVS_RESET_DROP_MAX ? n : LOCAL_KVS_RESET_DROP_MAX;
    memcpy(reset_drop, drop, n);
    reset_ndrop = n;
    __atomic_store_n(&reset_state, 1u, __ATOMIC_RELEASE);
}

bool local_kvs_reset_applied(void) {
    return __atomic_load_n(&reset_state, __ATOMIC_ACQUIRE) == 2u;
}

bool local_kvs_reset_finish(uint32_t now_ms) {
    if (!local_kvs_reset_applied() || !flash_ok) {
        return false;
    }
    uint32_t                    seq;
    const enum local_kvs_run_rc rc = local_kvs_run(now_ms, &seq);
    if (rc != LOCAL_KVS_WROTE && rc != LOCAL_KVS_SAME) {
        return false; /* the old record stands: the reset did not happen */
    }
    port_flash_open(PORT_AREA_RECORD);
    bool ok = port_flash_erase(PORT_AREA_RECORD, 1u - newest);
    port_flash_close(PORT_AREA_RECORD);
    return ok;
}

/* --- Net task ---------------------------------------------------------------- */

bool local_kvs_ready(void) {
    return __atomic_load_n(&ready, __ATOMIC_ACQUIRE);
}

bool local_kvs_saved(void) {
    port_lock();
    const bool saved = flash_ok && gen == written_gen;
    port_unlock();
    return saved;
}

uint32_t local_kvs_writes(void) {
    return __atomic_load_n(&newest_seq, __ATOMIC_RELAXED);
}

size_t local_kvs_used(void) {
    return used;
}

/* Offset of the entry, or -1. Net task: it is the only writer, so it reads
 * without the lock. */
static long find(uint8_t domain, uint8_t key) {
    for (size_t at = 0; at < used; at += ENTRY_HDR + get16(arena + at + 2)) {
        if (arena[at] == domain && arena[at + 1] == key) {
            return (long)at;
        }
    }
    return -1;
}

/* Called with the lock held. */
static void changed(uint32_t now_ms) {
    gen++;
    changed_at = now_ms;
}

static void cut(size_t at, uint32_t now_ms) {
    size_t len = ENTRY_HDR + get16(arena + at + 2);
    port_lock();
    memmove(arena + at, arena + at + len, used - at - len);
    used = (uint16_t)(used - len);
    memset(arena + used, 0, len);
    changed(now_ms);
    port_unlock();
}

bool local_kvs_reset_pending(void) {
    return __atomic_load_n(&reset_state, __ATOMIC_ACQUIRE) == 1u;
}

static void purge(uint8_t domain, uint32_t now_ms);

void local_kvs_reset_apply(uint32_t now_ms) {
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

bool local_kvs_get(uint8_t domain, uint8_t key, void *out, size_t max, size_t *len, bool *found) {
    *found = false;
    if (len) {
        *len = 0;
    }
    if (!local_kvs_ready()) {
        return false;
    }
    long at = find(domain, key);
    if (at >= 0) {
        size_t n = get16(arena + at + 2);
        if (out && max) {
            memcpy(out, arena + at + ENTRY_HDR, n < max ? n : max);
        }
        if (len) {
            *len = n;
        }
        *found = true;
    }
    return true;
}

bool local_kvs_set(uint8_t domain, uint8_t key, const void *val, size_t len, uint32_t now_ms) {
    if (!local_kvs_ready() || closed() || len > LOCAL_KVS_VALUE_MAX || (len && val == NULL)) {
        return false;
    }
    long at = find(domain, key);
    if (at >= 0 && get16(arena + at + 2) == len) {
        if (memcmp(arena + at + ENTRY_HDR, val, len) == 0) {
            return true; /* unchanged: nothing to write */
        }
        port_lock();
        memcpy(arena + at + ENTRY_HDR, val, len);
        changed(now_ms);
        port_unlock();
        return true;
    }
    size_t free_bytes = LOCAL_KVS_ARENA - used + (at >= 0 ? ENTRY_HDR + get16(arena + at + 2) : 0u);
    if (ENTRY_HDR + len > free_bytes) {
        return false;
    }
    if (at >= 0) {
        cut((size_t)at, now_ms);
    }
    port_lock();
    uint8_t *e = arena + used;
    e[0]       = domain;
    e[1]       = key;
    put16(e + 2, (uint16_t)len);
    if (len) {
        memcpy(e + ENTRY_HDR, val, len);
    }
    used = (uint16_t)(used + ENTRY_HDR + len);
    changed(now_ms);
    port_unlock();
    return true;
}

bool local_kvs_remove(uint8_t domain, uint8_t key, uint32_t now_ms) {
    if (!local_kvs_ready() || closed()) {
        return false;
    }
    long at = find(domain, key);
    if (at >= 0) {
        cut((size_t)at, now_ms);
    }
    return true;
}

static void purge(uint8_t domain, uint32_t now_ms) {
    for (size_t at = 0; at < used;) {
        if (arena[at] == domain) {
            cut(at, now_ms);
        } else {
            at += ENTRY_HDR + get16(arena + at + 2);
        }
    }
}

bool local_kvs_purge(uint8_t domain, uint32_t now_ms) {
    if (!local_kvs_ready() || closed()) {
        return false;
    }
    purge(domain, now_ms);
    return true;
}

bool local_kvs_each(uint8_t domain, bool (*fn)(void *ctx, uint8_t key), void *ctx) {
    if (!local_kvs_ready()) {
        return false;
    }
    for (size_t at = 0; at < used;) {
        if (arena[at] != domain) {
            at += ENTRY_HDR + get16(arena + at + 2);
            continue;
        }
        uint8_t  key    = arena[at + 1];
        uint16_t before = used;
        if (!fn(ctx, key)) {
            break;
        }
        if (used == before) {
            at += ENTRY_HDR + get16(arena + at + 2); /* not removed: step over it */
        }
    }
    return true;
}
