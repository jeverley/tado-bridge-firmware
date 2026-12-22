/* The key-value store's two slots on the bridge's flash: the framework's record
 * at FLASH_LOCAL_A and FLASH_LOCAL_B (src/flash_layout.h), through src/store.h.
 * Another board replaces this file with its own storage. */
#include "local_kvs.h"

#include "flash_layout.h"
#include "store.h"

_Static_assert(LOCAL_KVS_XFER == STORE_XFER_MAX, "a chunk is one flash transfer");
_Static_assert(FLASH_LOCAL_B - FLASH_LOCAL_A >= LOCAL_KVS_HDR + LOCAL_KVS_ARENA + 4u,
               "a record fits its slot");

static const uint32_t slot_addr[2] = {FLASH_LOCAL_A, FLASH_LOCAL_B};

bool local_kvs_port_read(unsigned slot, uint32_t off, uint8_t *dst, size_t n) {
    return slot < 2u && store_port_read(slot_addr[slot] + off, dst, n);
}

bool local_kvs_port_program(unsigned slot, uint32_t off, const uint8_t *src, size_t n) {
    return slot < 2u && store_port_program(slot_addr[slot] + off, src, n);
}

bool local_kvs_port_erase(unsigned slot) {
    return slot < 2u && store_port_erase(slot_addr[slot]);
}
