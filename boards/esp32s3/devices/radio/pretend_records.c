/* On the computer, for test_emulator.sh: the radio's partition with the identity
 * and the network of the pretend home, written by the shared src/store.c.
 *   pretend_records <file> */
#include "flash_layout.h"
#include "pretend_home.h"
#include "store.h"

#include <stdio.h>
#include <string.h>

/* As storage.c lays it out. */
static uint8_t image[8u * FLASH_SECTOR];

static uint8_t *at(uint32_t addr, size_t n) {
    return addr >= FLASH_ID_A && n <= FLASH_RECORDS_END - FLASH_ID_A
                   && addr <= FLASH_RECORDS_END - n
               ? image + (addr - FLASH_ID_A)
               : NULL;
}
bool store_port_read(uint32_t addr, uint8_t *dst, size_t n) {
    const uint8_t *p = at(addr, n);
    if (p != NULL) {
        memcpy(dst, p, n);
    }
    return p != NULL;
}
bool store_port_program(uint32_t addr, const uint8_t *src, size_t n) {
    uint8_t *p = at(addr, n);
    for (size_t i = 0; p != NULL && i < n; i++) {
        p[i] &= src[i];
    }
    return p != NULL;
}
bool store_port_erase(uint32_t addr) {
    uint8_t *p = at(addr, FLASH_SECTOR);
    if (p != NULL) {
        memset(p, 0xFF, FLASH_SECTOR);
    }
    return p != NULL;
}

int main(int argc, char **argv) {
    memset(image, 0xFF, sizeof image);
    struct store_id id = {.serial = PRETEND_SERIAL};
    /* Not the channel that a new network gets: the record is what decides. */
    struct store_net net = {.pan_id = PRETEND_PAN, .channel = 16};
    _Static_assert(RADIO_NET_CHANNEL != 16, "");
    memcpy(id.eui64, pretend_bridge, sizeof id.eui64);
    memcpy(net.key, pretend_key, sizeof net.key);
    uint32_t seq;
    if (argc != 2 || !store_id_write(&id, &seq) || !store_net_write(&net, &seq)) {
        fprintf(stderr, "pretend_records: no records written\n");
        return 1;
    }
    FILE *f  = fopen(argv[1], "wb");
    bool  ok = f != NULL && fwrite(image, 1, sizeof image, f) == sizeof image;
    return f != NULL && fclose(f) == 0 && ok ? 0 : 1;
}
