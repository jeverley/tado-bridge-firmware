/* What the framework's model of the home needs of the board, but for the storage
 * (storage.c) and the devices (devices/). */
#include "board_interface.h"

#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "mbedtls/sha256.h"

/* Two cores: the lock also has to keep the other one out. */
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

void board_lock(void) {
    taskENTER_CRITICAL(&lock);
}
void board_unlock(void) {
    taskEXIT_CRITICAL(&lock);
}

void board_random_get(uint8_t *out, size_t n) {
    esp_fill_random(out, n); /* main.c keeps its noise source on */
}

void board_sha256_get(const uint8_t *p, size_t n, uint8_t out[32]) {
    (void)mbedtls_sha256(p, n, out, 0);
}
