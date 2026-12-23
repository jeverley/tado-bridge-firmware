/* The radio's records on this board (src/store.h): the partition "radio", with
 * the IB01's flash addresses mapped onto it, so that the shared code and its
 * records stay as they are. */
#include "devlist.h"
#include "flash_layout.h"
#include "radio_internal.h"
#include "store.h"

#include "esp_log.h"
#include "esp_partition.h"

/* The identity, the network and the counter are next to each other on the IB01;
 * the device list follows further on. */
#define FIRST_SIZE (FLASH_RECORDS_END - FLASH_ID_A)
#define LIST_SIZE  (FLASH_DEVLIST_END - FLASH_DEVLIST_BEGIN)
_Static_assert(FIRST_SIZE == 6u * FLASH_SECTOR && LIST_SIZE == 2u * FLASH_SECTOR,
               "the 8 units of partitions.csv");

static const esp_partition_t *partition;

/* False outside the records. */
static bool offset_of(uint32_t addr, size_t n, uint32_t *off) {
    if (partition == NULL) {
        return false;
    }
    if (addr >= FLASH_ID_A && addr < FLASH_RECORDS_END && n <= FLASH_RECORDS_END - addr) {
        *off = addr - FLASH_ID_A;
        return true;
    }
    if (addr >= FLASH_DEVLIST_BEGIN && addr < FLASH_DEVLIST_END && n <= FLASH_DEVLIST_END - addr) {
        *off = FIRST_SIZE + addr - FLASH_DEVLIST_BEGIN;
        return true;
    }
    return false;
}

/* As on the IB01, the firmware never writes its own identity. */
static bool may_write(uint32_t addr) {
    return addr >= FLASH_RECORDS_BEGIN;
}

bool store_port_read(uint32_t addr, uint8_t *dst, size_t n) {
    uint32_t off;
    return offset_of(addr, n, &off) && esp_partition_read(partition, off, dst, n) == ESP_OK;
}
bool store_port_program(uint32_t addr, const uint8_t *src, size_t n) {
    uint32_t off;
    return may_write(addr) && offset_of(addr, n, &off)
           && esp_partition_write(partition, off, src, n) == ESP_OK;
}
bool store_port_erase(uint32_t addr) {
    uint32_t off;
    return may_write(addr) && offset_of(addr, FLASH_SECTOR, &off)
           && esp_partition_erase_range(partition, off, FLASH_SECTOR) == ESP_OK;
}
void devlist_port_area(bool devlist) {
    (void)devlist; /* offset_of() keeps every record in its place */
}

/* --- The flash work of the board (src/radio_internal.h) -------------------------------- */
bool flash_boot(void) {
    const esp_partition_t *p =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x41, "radio");
    if (p == NULL || p->size != FIRST_SIZE + LIST_SIZE || p->erase_size != FLASH_SECTOR
        || p->encrypted) {
        ESP_LOGE("radio", "no usable partition \"radio\": no network (partitions.csv)");
        return false;
    }
    partition = p;
    return true;
}
void flash_check(void) {} /* the chip belongs to ESP-IDF */

/* Nothing on this board asks for it yet. It has to clear the framework's records
 * too, which belong to the bridge's task. */
void factory_reset(void) {
    ESP_LOGW("radio", "factory reset: not on this board yet, nothing erased");
}

/* The framework's part of the flash is the bridge's task's (main/main.c). */
void flash_records_boot(bool flash_ok) {
    (void)flash_ok;
}
bool flash_records_due(uint32_t now_ms) {
    (void)now_ms;
    return false;
}
void flash_records_run(uint32_t now_ms) {
    (void)now_ms;
}
void flash_minute_log(const struct counters *snap, unsigned step) {
    (void)snap, (void)step;
}
