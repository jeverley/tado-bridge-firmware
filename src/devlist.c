/* The devices of our network kept over reboots (#61). See devlist.h. */
#include "devlist.h"

#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"

#include <string.h>

/* The list in RAM. Written by the radio task alone (devlist_bind(),
 * devlist_heard(), devlist_remove()) under `gen`; read by the radio task
 * (its own) and by the net task under `gen`. New entries go after list.n;
 * an entry changes in place when it is removed, comes back, or its slot is
 * reused, and devlist_bind() empties the list for a new network. */
static struct store_devlist list;
/* A frame handled while the flash works (src/mx25r.h) runs inside
 * devlist_run(), which writes the list as it is: during a write, entries
 * below list.n do not change. A removal, or a removed device pairing
 * again, waits in these until the write ends; a slot is not reused
 * (devlist_room() is false and the joiner's next beacon gets it). */
static bool     writing;
static uint64_t pend_remove, pend_back;
/* A sequence lock over `list`, one writer: odd while the radio task changes
 * it, +2 per change. The net task copies an entry only between two equal
 * even reads. No critical section: the radio task never waits for it. */
static uint32_t gen;
static bool     ready; /* release/acquire, as etag_ready() */

/* From the net task (devlist_serial(), devlist_remove_ask()): a ring with one producer
 * (the net task, which moves put) and one consumer (the radio task, which
 * moves got), so neither waits for the other. */
struct note {
    bool    remove; /* the device goes; no serial */
    uint8_t slot;
    uint8_t iid[8];
    uint8_t serial[8];
};
static struct note notes[DEVLIST_NOTES];
static uint32_t    notes_put, notes_got;

/* Radio task only. */
static bool     flash;                       /* the flash was read at boot: write changes */
static bool     bound;                       /* list.net_id is the active network's */
static bool     loaded_ok;                   /* a valid record was loaded at boot ... */
static uint8_t  loaded_id[STORE_DEVLIST_ID]; /* ... for this network ... */
static unsigned loaded_n;                    /* ... with this many devices */
static bool     first_bind;                  /* devlist_bind() has not run since the boot */
static unsigned saved;                       /* entries in the record last written or loaded */
static uint64_t dirty;                       /* slots the flash does not hold as they are */
static uint64_t urgent;                      /* ... of which a paired or removed device's */
static bool     failed;                      /* the last write failed */
static uint32_t last_ms;                     /* the boot, or the last write started or failed */
static uint32_t refused;                     /* not added: full */
static bool     erased;                      /* devlist_erase() ran: nothing more */

void devlist_net_id(uint16_t      pan,
                    uint8_t       channel,
                    const uint8_t key[16],
                    uint8_t       id[STORE_DEVLIST_ID]) {
    static const char tag[] = "tado-bridge device list v1";
    uint8_t           in[sizeof tag - 1u + 3u + 16u], h[32];
    memcpy(in, tag, sizeof tag - 1u);
    in[sizeof tag - 1u]      = (uint8_t)pan;
    in[sizeof tag - 1u + 1u] = (uint8_t)(pan >> 8);
    in[sizeof tag - 1u + 2u] = channel;
    memcpy(in + sizeof tag - 1u + 3u, key, 16u);
    (void)mbedtls_sha256(in, sizeof in, h, 0);
    memcpy(id, h, STORE_DEVLIST_ID);
    mbedtls_platform_zeroize(in, sizeof in); /* it holds the key */
    mbedtls_platform_zeroize(h, sizeof h);
}

/* Radio task: change `list` under the sequence lock. */
static void lock(void) {
    uint32_t g = __atomic_load_n(&gen, __ATOMIC_RELAXED);
    __atomic_store_n(&gen, g + 1u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
}

static void unlock(void) {
    uint32_t g = __atomic_load_n(&gen, __ATOMIC_RELAXED);
    __atomic_store_n(&gen, g + 1u, __ATOMIC_RELEASE);
}

void devlist_boot(bool flash_ok, uint32_t now_ms, struct devlist_boot_info *info) {
    uint32_t seq = 0;
    lock();
    loaded_ok = flash_ok && store_devlist_load(&list, &seq);
    loaded_n  = loaded_ok ? list.n : 0u;
    memset(loaded_id, 0, sizeof loaded_id);
    if (loaded_ok) {
        memcpy(loaded_id, list.net_id, STORE_DEVLIST_ID);
    }
    /* Not this network's yet: nothing listed until devlist_bind(). The
     * loaded devices stay in `list` (n 0) for the first bind to take. */
    list.n = 0;
    unlock();
    *info = (struct devlist_boot_info){
        .flash = flash_ok, .found = loaded_ok, .n = loaded_n, .seq = loaded_ok ? seq : 0u};
    flash       = flash_ok;
    bound       = false;
    first_bind  = true;
    saved       = 0;
    dirty       = 0;
    urgent      = 0;
    pend_remove = pend_back = 0;
    failed                  = false;
    last_ms                 = now_ms;
    refused                 = 0;
    erased                  = false;
}

enum devlist_bind_rc devlist_bind(const uint8_t net_id[STORE_DEVLIST_ID]) {
    if (bound && memcmp(list.net_id, net_id, STORE_DEVLIST_ID) == 0) {
        return DEVLIST_BIND_SAME;
    }
    bool take = first_bind && loaded_ok && memcmp(loaded_id, net_id, STORE_DEVLIST_ID) == 0;
    enum devlist_bind_rc rc = take        ? DEVLIST_BIND_LOADED
                              : loaded_ok ? DEVLIST_BIND_OTHER
                                          : DEVLIST_BIND_NONE;
    lock();
    if (take) {
        list.n = (uint8_t)loaded_n; /* the loaded entries are still in place */
    } else {
        memset(&list, 0, sizeof list);
        memcpy(list.net_id, net_id, STORE_DEVLIST_ID);
    }
    unlock();
    first_bind = false; /* a later bind (a new network) never takes the record */
    /* The net task may ask, devlist_is_bound(): after the list is in place. */
    __atomic_store_n(&bound, !erased, __ATOMIC_RELEASE);
    saved       = list.n; /* what a boot loads for this network now */
    dirty       = 0;
    urgent      = 0;
    pend_remove = pend_back = 0;
    failed                  = false;
    return rc;
}

void devlist_publish(void) {
    __atomic_store_n(&ready, true, __ATOMIC_RELEASE);
}

/* The entry of iid, or list.n if it is not listed. */
static unsigned index_of(const uint8_t iid[8]) {
    unsigned i = 0;
    while (i < list.n && memcmp(list.iid[i], iid, 8) != 0) {
        i++;
    }
    return i;
}

static bool listed(const uint8_t iid[8]) {
    return index_of(iid) < list.n;
}

static uint64_t bit(unsigned i) {
    return (uint64_t)1 << i;
}

static unsigned rank(unsigned i) {
    return list.flags[i] & STORE_DEVLIST_RANK;
}

/* Removed entries; and the one removed longest ago (rank 1), or list.n. */
static unsigned removed(unsigned *oldest) {
    unsigned r = 0;
    *oldest    = list.n;
    for (unsigned i = 0; i < list.n; i++) {
        if (rank(i)) {
            r++;
            if (rank(i) == 1u) {
                *oldest = i;
            }
        }
    }
    return r;
}

/* Entry i is no longer removed: the ranks above its own close up. Under
 * the lock. */
static void unrank(unsigned i) {
    unsigned r = rank(i);
    for (unsigned j = 0; r && j < list.n; j++) {
        if (rank(j) > r) {
            list.flags[j]--;
        }
    }
    list.flags[i] &= STORE_DEVLIST_GEN;
}

static void changed(unsigned i, bool now) {
    dirty |= bit(i);
    if (now) {
        urgent |= bit(i);
    }
}

/* joining: it is about to be handed the network key. */
static void heard(const uint8_t ipv6[16], bool paired, bool joining) {
    static const uint8_t ll[8] = {0xFE, 0x80, 0, 0, 0, 0, 0, 0};
    const uint8_t       *iid   = ipv6 + 8;
    if (!bound || memcmp(ipv6, ll, sizeof ll) != 0 || !store_devlist_entry_ok(iid)) {
        return;
    }
    unsigned i = index_of(iid);
    if (i < list.n) {
        if (paired && writing && (rank(i) || (pend_remove & bit(i)))) {
            pend_remove &= ~bit(i);
            pend_back |= rank(i) ? bit(i) : 0u;
        } else if (paired && rank(i)) {
            /* A removed device paired again: back in its own slot. Its
             * uplinks alone never bring it back. */
            lock();
            unrank(i);
            unlock();
            changed(i, true);
        } else if (paired && (dirty & bit(i))) {
            /* Listed when its d/pair went (devlist_take()), or by an
             * uplink: its pairing makes a write not yet done due at once. */
            urgent |= bit(i);
        }
        return;
    }
    unsigned k = list.n;
    /* A device that is only heard takes no removed one's slot: it may be one
     * that was removed itself and whose slot is taken, which still holds the
     * key and would push out the next. */
    if (list.n >= STORE_DEVLIST_MAX && (!(paired || joining) || writing || removed(&k) == 0u)) {
        refused++;
        return;
    }
    lock();
    if (k == list.n) {
        memcpy(list.iid[list.n], iid, 8);
        list.n++;
    } else {
        /* Full: the slot of the device removed longest ago, under the
         * slot's other generation. */
        unrank(k);
        memcpy(list.iid[k], iid, 8);
        memset(list.serial[k], 0, 8); /* the last device's */
        list.flags[k] ^= STORE_DEVLIST_GEN;
    }
    unlock();
    changed(k, paired);
}

bool devlist_has(const uint8_t ipv6[16]) {
    static const uint8_t ll[8] = {0xFE, 0x80, 0, 0, 0, 0, 0, 0};
    return memcmp(ipv6, ll, sizeof ll) == 0 && listed(ipv6 + 8);
}

int devlist_slot_of(const uint8_t ipv6[16]) {
    return devlist_has(ipv6) ? (int)index_of(ipv6 + 8) : -1;
}

void devlist_iid(unsigned i, uint8_t iid[8]) {
    memcpy(iid, list.iid[i], 8);
}

bool devlist_gen(unsigned i) {
    return (list.flags[i] & STORE_DEVLIST_GEN) != 0u;
}

void devlist_heard(const uint8_t ipv6[16], bool paired) {
    heard(ipv6, paired, false);
}

static void remove_now(unsigned i) {
    unsigned oldest;
    unsigned r = removed(&oldest);
    lock();
    list.flags[i] = (uint8_t)((list.flags[i] & STORE_DEVLIST_GEN) | (r + 1u));
    unlock();
    changed(i, true);
}

bool devlist_remove(const uint8_t iid[8]) {
    unsigned i = index_of(iid);
    if (!bound || i >= list.n) {
        return false;
    }
    if (writing) {
        bool was = rank(i) ? !(pend_back & bit(i)) : (pend_remove & bit(i)) != 0u;
        pend_back &= ~bit(i);
        pend_remove |= rank(i) ? 0u : bit(i);
        return !was;
    }
    if (rank(i)) {
        return false;
    }
    remove_now(i);
    return true;
}

/* What waited for the write (above): in slot order. */
static void apply_pending(void) {
    for (unsigned i = 0; (pend_remove | pend_back) != 0u && i < list.n; i++) {
        if (pend_back & bit(i)) {
            lock();
            unrank(i);
            unlock();
            changed(i, true);
        } else if (pend_remove & bit(i)) {
            remove_now(i);
        }
    }
    pend_remove = pend_back = 0;
}

bool devlist_room(const uint8_t ipv6[16]) {
    unsigned oldest;
    return !bound || list.n < STORE_DEVLIST_MAX || listed(ipv6 + 8)
           || (!writing && removed(&oldest) != 0u);
}

bool devlist_take(const uint8_t ipv6[16]) {
    if (!devlist_room(ipv6)) {
        refused++;
        return false;
    }
    heard(ipv6, false, true);
    return true;
}

bool devlist_due(uint32_t now_ms, bool pairing) {
    return flash && bound && dirty != 0u
           && ((urgent != 0u && !failed) || (!pairing && now_ms - last_ms >= DEVLIST_GAP_MS));
}

enum devlist_run_rc devlist_run(uint32_t now_ms, bool pairing, unsigned *n, uint32_t *seq) {
    *n   = 0;
    *seq = 0;
    if (!devlist_due(now_ms, pairing)) {
        return DEVLIST_RUN_IDLE;
    }
    /* Entries below k do not change during the write (`writing`, above);
     * a device heard during it goes after them, into a later write.
     * devlist_bind() does not run inside flash work. */
    unsigned k = list.n;
    uint64_t d = dirty, u = urgent;
    bool     wrote = false;
    *n             = k;
    dirty          = 0;
    urgent         = 0;
    writing        = true;
    devlist_port_area(true);
    bool ok = store_devlist_save(&list, k, &wrote, seq);
    devlist_port_area(false);
    writing = false;
    apply_pending();
    if (wrote || !ok) {
        last_ms = now_ms;
    }
    failed = !ok;
    if (!ok) {
        dirty |= d;
        urgent |= u;
        return DEVLIST_RUN_FAILED;
    }
    saved = k;
    return wrote ? DEVLIST_RUN_WRITTEN : DEVLIST_RUN_SAME;
}

void devlist_poll(void) {
    uint32_t put = __atomic_load_n(&notes_put, __ATOMIC_ACQUIRE);
    while (!writing && notes_got != put) {
        const struct note *e = &notes[notes_got % DEVLIST_NOTES];
        unsigned           i = e->slot;
        if (e->remove) {
            (void)devlist_remove(e->iid); /* not listed any more: nothing to do */
        } else if (bound && i < list.n && memcmp(list.iid[i], e->iid, 8) == 0
                   && memcmp(list.serial[i], e->serial, 8) != 0) {
            lock();
            memcpy(list.serial[i], e->serial, 8);
            unlock();
            changed(i, false);
        }
        __atomic_store_n(&notes_got, notes_got + 1u, __ATOMIC_RELEASE);
    }
}

static bool note_put(unsigned i, const uint8_t iid[8], const uint8_t *serial) {
    uint32_t got = __atomic_load_n(&notes_got, __ATOMIC_ACQUIRE);
    if (notes_put - got >= DEVLIST_NOTES) {
        return false;
    }
    struct note *e = &notes[notes_put % DEVLIST_NOTES];
    e->remove      = serial == NULL;
    e->slot        = (uint8_t)i;
    memcpy(e->iid, iid, 8);
    if (serial != NULL) {
        memcpy(e->serial, serial, 8);
    }
    __atomic_store_n(&notes_put, notes_put + 1u, __ATOMIC_RELEASE);
    return true;
}

bool devlist_serial(unsigned i, const uint8_t iid[8], const uint8_t serial[8]) {
    return i < STORE_DEVLIST_MAX && note_put(i, iid, serial);
}

bool devlist_remove_ask(const uint8_t iid[8]) {
    return note_put(0, iid, NULL);
}

bool devlist_erase(void) {
    erased = true;
    bound  = false; /* nothing added or due from now on */
    devlist_port_area(true);
    bool ok = store_devlist_erase();
    devlist_port_area(false);
    return ok;
}

void devlist_state(struct devlist_state *s) {
    *s = (struct devlist_state){.bound = bound, .n = list.n, .saved = saved, .refused = refused};
}

bool devlist_ready(void) {
    return __atomic_load_n(&ready, __ATOMIC_ACQUIRE);
}

bool devlist_is_bound(void) {
    return devlist_ready() && __atomic_load_n(&bound, __ATOMIC_ACQUIRE);
}

unsigned devlist_count(void) {
    if (!devlist_ready()) {
        return 0;
    }
    return __atomic_load_n(&list.n, __ATOMIC_ACQUIRE);
}

bool devlist_entry(unsigned i, uint8_t iid[8]) {
    struct devlist_slot slot;
    if (!devlist_slot(i, &slot)) {
        return false;
    }
    memcpy(iid, slot.iid, 8);
    return true;
}

bool devlist_slot(unsigned i, struct devlist_slot *out) {
    if (!devlist_ready()) {
        return false;
    }
    uint32_t g1 = __atomic_load_n(&gen, __ATOMIC_ACQUIRE);
    if (g1 & 1u) {
        return false;
    }
    unsigned n  = __atomic_load_n(&list.n, __ATOMIC_RELAXED);
    bool     ok = i < n && i < STORE_DEVLIST_MAX;
    uint8_t  f  = 0;
    for (unsigned b = 0; ok && b < 8u; b++) {
        out->iid[b] = __atomic_load_n(&list.iid[i][b], __ATOMIC_RELAXED);
    }
    if (ok) {
        f = __atomic_load_n(&list.flags[i], __ATOMIC_RELAXED);
    }
    for (unsigned b = 0; ok && b < 8u; b++) {
        out->serial[b] = __atomic_load_n(&list.serial[i][b], __ATOMIC_RELAXED);
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    out->removed = (f & STORE_DEVLIST_RANK) != 0u;
    out->gen     = (f & STORE_DEVLIST_GEN) != 0u;
    return ok && __atomic_load_n(&gen, __ATOMIC_RELAXED) == g1;
}
