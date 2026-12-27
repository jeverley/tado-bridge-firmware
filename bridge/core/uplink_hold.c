/* The messages of a new device, held until the server knows of it. See
 * uplink_hold.h. */
#include "core/uplink_hold.h"

#include <string.h>

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* The length of the held uplink at off. */
static size_t len_at(const struct uplink_hold *h, size_t off) {
    return (size_t)(h->buf[off] | h->buf[off + 1u] << 8);
}

/* The places in an entry (UPLINK_HOLD_ENTRY). */
enum { AT_TIME = 2, AT_IPV6 = 6, AT_PORT = 22 };

unsigned uplink_hold_count(const struct uplink_hold *h) {
    unsigned n = 0;
    for (size_t off = 0; off < h->used; off += UPLINK_HOLD_ENTRY + len_at(h, off)) {
        n++;
    }
    return n;
}

/* The hold has an uplink of the device at ipv6. */
static bool has(const struct uplink_hold *h, const uint8_t *ipv6) {
    size_t off = 0;
    while (off < h->used) {
        size_t len = len_at(h, off);
        if (memcmp(h->buf + off + AT_IPV6, ipv6, 16) == 0) {
            return true;
        }
        off += UPLINK_HOLD_ENTRY + len;
    }
    return false;
}

/* Held uplinks whose time has come, in order. A device's uplinks are in
 * the order they arrived and the older ones reach UPLINK_HOLD_MS first, so
 * none of them overtakes an older one of the same device. False if a
 * deliver() failed. */
static bool release(struct uplink_hold *h, const struct uplink_hold_io *io, uint32_t now_ms) {
    size_t off = 0;
    while (off < h->used) {
        size_t         len = len_at(h, off);
        size_t         sz  = UPLINK_HOLD_ENTRY + len;
        const uint8_t *e   = h->buf + off;
        uint32_t       age = now_ms - rd32(e + AT_TIME);
        bool           cap = age >= UPLINK_HOLD_MS;
        if (!cap && io->held(io->ctx, e + AT_IPV6)) {
            off += sz;
            continue;
        }
        struct uplink_hold_rel rel = {.held_ms = age, .capped = cap};
        struct board_uplink    u   = {
            .udp_port = (uint16_t)(e[AT_PORT] | e[AT_PORT + 1] << 8),
            .coap     = e + UPLINK_HOLD_ENTRY,
            .len      = len,
        };
        memcpy(u.ipv6, e + AT_IPV6, sizeof u.ipv6);
        if (!io->deliver(io->ctx, &u, &rel)) {
            return false;
        }
        h->released++;
        h->capped += cap ? 1u : 0u;
        memmove(h->buf + off, h->buf + off + sz, h->used - off - sz);
        h->used -= sz;
        memset(h->buf + h->used, 0, sz);
    }
    if (h->buf != NULL && h->used == 0u) {
        io->give_back(io->ctx, h->buf);
        h->buf = NULL;
    }
    return true;
}

void uplink_hold_run(struct uplink_hold *h, const struct uplink_hold_io *io, uint32_t now_ms) {
    if (!release(h, io, now_ms)) {
        return;
    }
    struct board_uplink u;
    while (io->peek(io->ctx, &u)) {
        bool                   hold   = has(h, u.ipv6) || io->held(io->ctx, u.ipv6);
        bool                   waited = h->head_waits;
        struct uplink_hold_rel rel    = {.held_ms = waited ? now_ms - h->head_t0 : 0u};
        if (hold) {
            rel.capped = rel.held_ms >= UPLINK_HOLD_MS;
            if (!rel.capped) {
                if (h->buf == NULL) {
                    h->buf = io->borrow(io->ctx, UPLINK_HOLD_BYTES);
                }
                if (h->buf == NULL || h->used + UPLINK_HOLD_ENTRY + u.len > UPLINK_HOLD_BYTES) {
                    /* No room: it waits here, and the queue behind it. */
                    if (!waited) {
                        h->head_waits = true;
                        h->head_t0    = now_ms;
                    }
                    return;
                }
                /* Aside, with the time it first waited. */
                uint32_t t0 = waited ? h->head_t0 : now_ms;
                uint8_t *e  = h->buf + h->used;
                e[0]        = (uint8_t)u.len;
                e[1]        = (uint8_t)(u.len >> 8);
                e[2]        = (uint8_t)t0;
                e[3]        = (uint8_t)(t0 >> 8);
                e[4]        = (uint8_t)(t0 >> 16);
                e[5]        = (uint8_t)(t0 >> 24);
                memcpy(e + AT_IPV6, u.ipv6, sizeof u.ipv6);
                e[AT_PORT]     = (uint8_t)u.udp_port;
                e[AT_PORT + 1] = (uint8_t)(u.udp_port >> 8);
                memcpy(e + UPLINK_HOLD_ENTRY, u.coap, u.len);
                h->used += UPLINK_HOLD_ENTRY + u.len;
                h->held++;
                h->head_waits = false;
                io->pop(io->ctx);
                if (io->on_hold) {
                    io->on_hold(io->ctx, &u);
                }
                continue;
            }
            /* Waited UPLINK_HOLD_MS at the head: it goes. Its device has
             * nothing left in the hold: what it had went there before this
             * one began to wait, so it reached UPLINK_HOLD_MS first and
             * release() handed it on above. */
        }
        /* Not held (any more): it goes, also after it waited at the head
         * (its device's report went meanwhile, or the session ended). */
        if (!io->deliver(io->ctx, &u, hold || waited ? &rel : NULL)) {
            return; /* kept at the head; head_waits and head_t0 stay */
        }
        if (hold || waited) {
            h->released++;
            h->capped += rel.capped ? 1u : 0u;
        }
        h->head_waits = false;
        io->pop(io->ctx);
    }
}
