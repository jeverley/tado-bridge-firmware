/* Records in the external flash, two sectors each (bridge/storage/flash_pair.h). */
#include "storage/flash_pair.h"

#include "bridge_crc32.h"

#include <string.h>

static void put(uint8_t *p, uint32_t v, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        p[i] = (uint8_t)(v >> (8u * i));
    }
}

static uint32_t get(const uint8_t *p, unsigned n) {
    uint32_t v = 0;
    for (unsigned i = 0; i < n; i++) {
        v |= (uint32_t)p[i] << (8u * i);
    }
    return v;
}

static size_t least(size_t a, size_t b) {
    return a < b ? a : b;
}

static uint32_t place(unsigned sector, size_t at) {
    return sector * BOARD_FLASH_UNIT + (uint32_t)at;
}

/* A sector's record, if it is whole; its payload to out unless that is NULL. */
static bool load(const struct flash_pairs *f,
                 unsigned                  sector,
                 uint32_t                 *seq,
                 uint8_t                  *out,
                 size_t                    max,
                 size_t                   *n) {
    uint8_t b[BOARD_FLASH_XFER];
    if (!board_flash_read(f->area, place(sector, 0), b, FLASH_PAIR_HDR) || get(b, 4) != f->magic
        || get(b + 4, 2) != f->version || get(b + 6, 2) > f->max
        || (out != NULL && get(b + 6, 2) > max)) {
        return false;
    }
    *n           = get(b + 6, 2);
    *seq         = get(b + 8, 4);
    uint32_t crc = bridge_crc32(b, FLASH_PAIR_HDR);
    size_t   k;
    for (size_t at = 0; at < *n; at += k) {
        k = least(*n - at, sizeof b);
        if (!board_flash_read(f->area, place(sector, FLASH_PAIR_HDR + at), b, k)) {
            return false;
        }
        crc = bridge_crc32_more(crc, b, k);
        if (out != NULL) {
            memcpy(out + at, b, k);
        }
    }
    return board_flash_read(f->area, place(sector, FLASH_PAIR_HDR + *n), b, 4) && get(b, 4) == crc;
}

void flash_pair_boot(const struct flash_pairs *f, unsigned i) {
    struct flash_pair *p = &f->pair[i];
    *p                   = (struct flash_pair){0};
    for (unsigned k = 0; k < 2u; k++) {
        uint32_t seq;
        size_t   n;
        if (load(f, 2u * i + k, &seq, NULL, 0, &n) && (!p->found || seq > p->seq)) {
            *p = (struct flash_pair){.found = true, .newest = (uint8_t)k, .seq = seq};
        }
    }
}

bool flash_pair_read(const struct flash_pairs *f, unsigned i, void *out, size_t max, size_t *n) {
    const struct flash_pair *p = &f->pair[i];
    uint32_t                 seq;
    return p->found && load(f, 2u * i + p->newest, &seq, out, max, n);
}

/* The record as it is to be in the flash: header, the caller's parts and the CRC. */
struct image {
    uint8_t            hdr[FLASH_PAIR_HDR], crc[4];
    struct bridge_part part[BRIDGE_RECORD_PARTS_MAX + 2u];
    size_t             len;
};

static void seal(struct image *m, uint32_t seq) {
    put(m->hdr + 8, seq, 4);
    uint32_t crc = bridge_crc32(m->hdr, sizeof m->hdr);
    for (unsigned i = 1; i <= BRIDGE_RECORD_PARTS_MAX; i++) {
        crc = bridge_crc32_more(crc, m->part[i].p, m->part[i].n);
    }
    put(m->crc, crc, 4);
}

/* Its next bytes from at, up to a transfer. */
static size_t piece(const struct image *m, size_t at, uint8_t b[BOARD_FLASH_XFER]) {
    size_t n = 0;
    for (unsigned i = 0; i < sizeof m->part / sizeof m->part[0]; i++) {
        const struct bridge_part *p = &m->part[i];
        if (at >= p->n) {
            at -= p->n;
            continue;
        }
        const size_t k = least(p->n - at, BOARD_FLASH_XFER - n);
        memcpy(b + n, (const uint8_t *)p->p + at, k);
        n += k;
        at = 0;
    }
    return n;
}

static bool same(const struct flash_pairs *f, unsigned sector, const struct image *m) {
    uint8_t want[BOARD_FLASH_XFER], is[BOARD_FLASH_XFER];
    for (size_t at = 0; at < m->len; at += BOARD_FLASH_XFER) {
        const size_t k = piece(m, at, want);
        if (!board_flash_read(f->area, place(sector, at), is, k) || memcmp(is, want, k) != 0) {
            return false;
        }
    }
    return true;
}

bool flash_pair_write(const struct flash_pairs *f,
                      unsigned                  i,
                      const struct bridge_part *parts,
                      unsigned                  count,
                      bool                     *erased) {
    struct flash_pair *p      = &f->pair[i];
    const unsigned     sector = 2u * i + (p->found ? 1u - p->newest : 0u);
    struct image       m      = {0};
    size_t             n      = 0;
    if (count > BRIDGE_RECORD_PARTS_MAX) {
        return false;
    }
    m.part[0] = (struct bridge_part){m.hdr, sizeof m.hdr};
    for (unsigned k = 0; k < count; k++) {
        if (parts[k].n > f->max - n) {
            return false;
        }
        m.part[1u + k] = parts[k];
        n += parts[k].n;
    }
    m.part[1u + BRIDGE_RECORD_PARTS_MAX] = (struct bridge_part){m.crc, sizeof m.crc};
    m.len                                = n + FLASH_PAIR_EXTRA;
    put(m.hdr, f->magic, 4);
    put(m.hdr + 4, f->version, 2);
    put(m.hdr + 6, (uint32_t)n, 2);
    if (p->found) {
        seal(&m, p->seq);
        if (same(f, 2u * i + p->newest, &m)) {
            return true;
        }
    }
    const uint32_t seq = p->found ? p->seq + 1u : 1u;
    seal(&m, seq);
    board_flash_open(f->area);
    *erased = true;
    bool ok = board_flash_erase(f->area, sector);
    for (size_t at = 0; at < m.len && ok; at += BOARD_FLASH_XFER) {
        uint8_t      b[BOARD_FLASH_XFER];
        const size_t k = piece(&m, at, b);
        ok             = board_flash_program(f->area, place(sector, at), b, k);
    }
    board_flash_close(f->area);
    if (!ok || !same(f, sector, &m)) {
        return false;
    }
    *p = (struct flash_pair){.found = true, .newest = (uint8_t)(sector & 1u), .seq = seq};
    return true;
}

static bool blank(const struct flash_pairs *f, unsigned sector) {
    uint8_t b[BOARD_FLASH_XFER];
    for (uint32_t at = 0; at < BOARD_FLASH_UNIT; at += sizeof b) {
        if (!board_flash_read(f->area, place(sector, at), b, sizeof b)) {
            return false;
        }
        for (size_t i = 0; i < sizeof b; i++) {
            if (b[i] != 0xFFu) {
                return false;
            }
        }
    }
    return true;
}

static bool wipe(const struct flash_pairs *f, unsigned sector, bool *erased) {
    if (blank(f, sector)) {
        return true;
    }
    board_flash_open(f->area);
    *erased       = true;
    const bool ok = board_flash_erase(f->area, sector);
    board_flash_close(f->area);
    return ok && blank(f, sector);
}

bool flash_pair_erase(const struct flash_pairs *f, unsigned i, bool *erased) {
    struct flash_pair *p      = &f->pair[i];
    const unsigned     newest = 2u * i + p->newest;
    if (!wipe(f, newest ^ 1u, erased)) {
        return false;
    }
    const bool ok = wipe(f, newest, erased);
    flash_pair_boot(f, i); /* a sector that failed may still hold it */
    return ok;
}

bool flash_pair_erase_all(const struct flash_pairs *f) {
    bool ok = true, erased;
    for (unsigned i = 0; i < f->count; i++) {
        const unsigned newest = 2u * i + f->pair[i].newest;
        ok                    = wipe(f, newest ^ 1u, &erased) && ok;
        ok                    = wipe(f, newest, &erased) && ok;
    }
    return ok;
}
