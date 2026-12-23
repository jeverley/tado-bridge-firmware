/* The made-up home of the pretend chip: pretend_chip.c sends its frames, and
 * pretend_records.c writes the records that let the bridge read them. Nothing here
 * belongs to a real device or home. */
#ifndef PRETEND_HOME_H
#define PRETEND_HOME_H

#include <stdint.h>

#define PRETEND_SERIAL "IB0000000000"
#define PRETEND_PAN    0x1234u

/* Stored order; on the air it is reversed. */
static const uint8_t pretend_bridge[8] = {0x00, 0x1B, 0xC5, 0x00, 0x00, 0x00, 0x00, 0x01};
static const uint8_t pretend_key[16]   = {
    'n', 'o', 't', ' ', 'a', ' ', 'r', 'e', 'a', 'l', ' ', 'k', 'e', 'y', '!', '!'};

#endif
