#include "mt_tlv.h"

#include <string.h>

/* The control byte: the tag's form in the upper three bits, the element's type
 * in the lower five. */
#define TAG_FORM(c)  ((c) >> 5)
#define ELEMENT(c)   ((c) & 0x1Fu)
#define FORM_CONTEXT 1u
#define E_FALSE      0x08u
#define E_FLOAT4     0x0Au
#define E_STRING     0x0Cu
#define E_BYTES      0x10u
#define E_NULL       0x14u
#define E_STRUCT     0x15u
#define E_LIST       0x17u
#define E_END        0x18u

static const uint8_t tag_len[8] = {0, 1, 2, 4, 2, 4, 6, 8};

void mt_reader_init(struct mt_reader *r, const uint8_t *p, size_t n) {
    memset(r, 0, sizeof *r);
    r->p   = p;
    r->end = p + n;
}

static bool bad(struct mt_reader *r) {
    r->bad = true;
    r->p   = r->end;
    return false;
}

static uint64_t little(const uint8_t *p, size_t n) {
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) {
        v = v << 8 | p[i];
    }
    return v;
}

/* One element's head and value, without what is in a container. */
static bool element(struct mt_reader *r) {
    size_t left = (size_t)(r->end - r->p);
    if (left == 0u) {
        return bad(r);
    }
    uint8_t c    = *r->p;
    size_t  head = 1u + tag_len[TAG_FORM(c)];
    if (left < head) {
        return bad(r);
    }
    r->tag = TAG_FORM(c) == FORM_CONTEXT ? r->p[1] : MT_ANON;
    /* Tags with a profile are for vendors, and mean nothing here. */
    if (TAG_FORM(c) > FORM_CONTEXT) {
        r->tag = 0x100;
    }
    r->p += head;
    left -= head;
    uint8_t e = ELEMENT(c);
    r->value  = 0;
    r->data   = r->p;
    r->len    = 0;
    if (e < E_FALSE) {
        size_t n = (size_t)1 << (e & 3u);
        if (left < n) {
            return bad(r);
        }
        r->value = little(r->p, n);
        r->type  = e < 4u ? MT_INT : MT_UINT;
        if (e < 4u && n < 8u && (r->value >> (8u * n - 1u)) != 0u) {
            r->value |= ~(uint64_t)0 << (8u * n);
        }
        r->p += n;
    } else if (e < E_FLOAT4) {
        r->type  = MT_BOOL;
        r->value = e & 1u;
    } else if (e < E_STRING) {
        size_t n = e == E_FLOAT4 ? 4u : 8u;
        if (left < n) {
            return bad(r);
        }
        r->type = MT_FLOAT;
        r->p += n;
    } else if (e < E_NULL) {
        size_t n = (size_t)1 << (e & 3u);
        if (left < n) {
            return bad(r);
        }
        uint64_t len = little(r->p, n);
        r->p += n;
        if (len > left - n) {
            return bad(r);
        }
        r->type = e < E_BYTES ? MT_STRING : MT_BYTES;
        r->data = r->p;
        r->len  = (size_t)len;
        r->p += r->len;
    } else if (e == E_NULL) {
        r->type = MT_NULL;
    } else if (e <= E_LIST) {
        r->type = (enum mt_tlv_type)(MT_STRUCT + (e - E_STRUCT));
    } else if (e == E_END) {
        r->type = MT_END;
    } else {
        return bad(r);
    }
    return true;
}

bool mt_next(struct mt_reader *r) {
    if (r->bad || r->p == r->end) {
        return false;
    }
    if (!element(r)) {
        return false;
    }
    if (r->type == MT_END) {
        return bad(r); /* the container's own end is not in what is read */
    }
    if (r->type < MT_STRUCT) {
        return true;
    }
    /* Find where the container ends, and count instead of nesting calls, so
     * that a message cannot use up the stack. */
    struct mt_reader in    = *r;
    unsigned         depth = 1;
    in.data                = r->p;
    while (depth > 0u) {
        if (!element(&in)) {
            return bad(r);
        }
        if (in.type == MT_END) {
            depth--;
        } else if (in.type >= MT_STRUCT) {
            depth++;
        }
    }
    r->data = r->p;
    r->len  = (size_t)(in.p - r->p) - 1u;
    r->p    = in.p;
    return true;
}

bool mt_enter(const struct mt_reader *r, struct mt_reader *in) {
    if (r->type < MT_STRUCT) {
        return false;
    }
    mt_reader_init(in, r->data, r->len);
    return true;
}

bool mt_open(struct mt_reader *in, const uint8_t *p, size_t n, enum mt_tlv_type type) {
    struct mt_reader r;
    mt_reader_init(&r, p, n);
    return mt_next(&r) && r.type == type && r.p == r.end && mt_enter(&r, in);
}

bool mt_is_uint(const struct mt_reader *r, uint64_t max) {
    return r->type == MT_UINT && r->value <= max;
}

bool mt_is_bytes(const struct mt_reader *r, size_t min, size_t max) {
    return r->type == MT_BYTES && r->len >= min && r->len <= max;
}

void mt_writer_init(struct mt_writer *w, uint8_t *p, size_t max) {
    w->p    = p;
    w->n    = 0;
    w->max  = max;
    w->full = false;
}

static uint8_t *room(struct mt_writer *w, size_t n) {
    if (w->full || w->max - w->n < n) {
        w->full = true;
        return NULL;
    }
    uint8_t *p = w->p + w->n;
    w->n += n;
    return p;
}

void mt_put_raw(struct mt_writer *w, const void *p, size_t n) {
    uint8_t *to = room(w, n);
    if (to != NULL && n != 0u) {
        memcpy(to, p, n);
    }
}

static void head(struct mt_writer *w, int tag, unsigned element, uint64_t v, size_t n) {
    uint8_t *p = room(w, 1u + (tag >= 0 ? 1u : 0u) + n);
    if (p == NULL) {
        return;
    }
    *p++ = (uint8_t)((tag >= 0 ? FORM_CONTEXT << 5 : 0u) | element);
    if (tag >= 0) {
        *p++ = (uint8_t)tag;
    }
    for (size_t i = 0; i < n; i++) {
        *p++ = (uint8_t)(v >> (8u * i));
    }
}

void mt_put_uint(struct mt_writer *w, int tag, uint64_t v) {
    unsigned e = v > UINT32_MAX ? 3u : v > UINT16_MAX ? 2u : v > UINT8_MAX ? 1u : 0u;
    head(w, tag, 4u + e, v, (size_t)1 << e);
}

void mt_put_int(struct mt_writer *w, int tag, int32_t v) {
    unsigned e = v < INT16_MIN || v > INT16_MAX ? 2u : v < INT8_MIN || v > INT8_MAX ? 1u : 0u;
    head(w, tag, e, (uint64_t)(int64_t)v, (size_t)1 << e);
}

void mt_put_bool(struct mt_writer *w, int tag, bool v) {
    head(w, tag, v ? E_FALSE + 1u : E_FALSE, 0, 0);
}

void mt_put_null(struct mt_writer *w, int tag) {
    head(w, tag, E_NULL, 0, 0);
}

static void sized(struct mt_writer *w, int tag, unsigned element, size_t n) {
    head(w, tag, n > UINT8_MAX ? element + 1u : element, n, n > UINT8_MAX ? 2u : 1u);
}

uint8_t *mt_put_room(struct mt_writer *w, int tag, size_t n) {
    sized(w, tag, E_BYTES, n);
    return room(w, n);
}

void mt_put_bytes(struct mt_writer *w, int tag, const void *p, size_t n) {
    sized(w, tag, E_BYTES, n);
    mt_put_raw(w, p, n);
}

void mt_put_text(struct mt_writer *w, int tag, const char *s, size_t n) {
    sized(w, tag, E_STRING, n);
    mt_put_raw(w, s, n);
}

void mt_put_string(struct mt_writer *w, int tag, const char *s) {
    mt_put_text(w, tag, s, strlen(s));
}

void mt_put_start(struct mt_writer *w, int tag, enum mt_tlv_type type) {
    head(w, tag, E_STRUCT + (unsigned)(type - MT_STRUCT), 0, 0);
}

void mt_put_end(struct mt_writer *w) {
    static const uint8_t end = E_END;
    mt_put_raw(w, &end, 1);
}
