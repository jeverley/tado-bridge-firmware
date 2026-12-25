#ifndef MT_TLV_H
#define MT_TLV_H

/* Matter's tag, length and value encoding. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum mt_tlv_type {
    MT_END,
    MT_INT,
    MT_UINT,
    MT_BOOL,
    MT_FLOAT,
    MT_STRING,
    MT_BYTES,
    MT_NULL,
    MT_STRUCT,
    MT_ARRAY,
    MT_LIST
};

#define MT_ANON (-1) /* no tag */

/* Reads the elements of one container, one after the other. An element that
 * runs past the end, or is of no known kind, ends the reading with bad set. */
struct mt_reader {
    const uint8_t   *p, *end;
    bool             bad;
    enum mt_tlv_type type;
    int              tag;   /* context tag, or MT_ANON */
    uint64_t         value; /* MT_INT (sign extended), MT_UINT, MT_BOOL */
    const uint8_t   *data;  /* MT_STRING, MT_BYTES, and a container's content */
    size_t           len;
};

void mt_reader_init(struct mt_reader *r, const uint8_t *p, size_t n);
bool mt_next(struct mt_reader *r);
/* The content of the container just read. */
bool mt_enter(const struct mt_reader *r, struct mt_reader *in);
/* A whole message: one container of that type and nothing after it. */
bool mt_open(struct mt_reader *in, const uint8_t *p, size_t n, enum mt_tlv_type type);
bool mt_is_uint(const struct mt_reader *r, uint64_t max);
bool mt_is_bytes(const struct mt_reader *r, size_t min, size_t max);

/* Writes into a buffer. One that is full takes nothing more and sets full. */
struct mt_writer {
    uint8_t *p;
    size_t   n, max;
    bool     full;
};

void mt_writer_init(struct mt_writer *w, uint8_t *p, size_t max);
void mt_put_raw(struct mt_writer *w, const void *p, size_t n);
void mt_put_uint(struct mt_writer *w, int tag, uint64_t v);
void mt_put_int(struct mt_writer *w, int tag, int32_t v);
void mt_put_bool(struct mt_writer *w, int tag, bool v);
void mt_put_null(struct mt_writer *w, int tag);
void mt_put_bytes(struct mt_writer *w, int tag, const void *p, size_t n);
void mt_put_string(struct mt_writer *w, int tag, const char *s);
void mt_put_text(struct mt_writer *w, int tag, const char *s, size_t n);
/* Room for n bytes, to be filled in by the caller; NULL if full. */
uint8_t *mt_put_room(struct mt_writer *w, int tag, size_t n);
void     mt_put_start(struct mt_writer *w, int tag, enum mt_tlv_type type);
void     mt_put_end(struct mt_writer *w);

#endif
