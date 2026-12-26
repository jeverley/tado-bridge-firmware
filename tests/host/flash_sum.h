/* A sum of the pretend flash without one area, for the tests that check that nothing
 * outside it changes. Eight bytes at a step, as a test takes it thousands of times over
 * 2 MB. Each step maps different sums, and different bytes, to different sums, so a
 * change of one word always shows. */
#ifndef FLASH_SUM_H
#define FLASH_SUM_H

#include "flash_layout.h"

#include <stdint.h>
#include <string.h>

_Static_assert(FLASH_SIZE % 8u == 0u && FLASH_SECTOR % 8u == 0u, "whole words");

static uint64_t flash_sum_without(const uint8_t *mem, uint32_t begin, uint32_t end) {
    uint64_t h = 14695981039346656037u;
    for (uint32_t a = 0; a < FLASH_SIZE; a += 8u) {
        if (a < begin || a >= end) {
            uint64_t w;
            memcpy(&w, mem + a, sizeof w);
            h = (h ^ w) * 1099511628211u;
        }
    }
    return h;
}

#endif
