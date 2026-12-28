/* The listener's task and its frames on the way to the bridge's task, for any radio (listener.h).
 */
#include "listener.h"

#include "radio_pins.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <stdatomic.h>
#include <string.h>

#define STACK_BYTES 6144u
#define PRIORITY    (configMAX_PRIORITIES - 3) /* as the radio's own */
#ifdef CONFIG_SPIRAM
#define QUEUE_BYTES (64u * 1024u) /* some seconds, while a page or the flash is busy */
#else
#define QUEUE_BYTES (16u * 1024u) /* about 100 frames: Wi-Fi needs the rest of the memory */
#endif

static RingbufHandle_t queue;
static atomic_uint     lost;
static atomic_bool     receiving;

uint32_t listen_radio_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void listen_radio_start(void) {
    queue = xRingbufferCreate(QUEUE_BYTES, RINGBUF_TYPE_NOSPLIT);
    configASSERT(queue != NULL);
    BaseType_t ok = xTaskCreatePinnedToCore(
        listen_radio_run, "listener", STACK_BYTES, NULL, PRIORITY, NULL, RADIO_CORE);
    configASSERT(ok == pdPASS);
}

void listen_radio_put(const uint8_t *frame, size_t len, bool crc_ok) {
    struct listen_frame f = {.at_ms = listen_radio_ms(), .crc_ok = crc_ok};
    f.len                 = (uint8_t)(len < sizeof f.b ? len : sizeof f.b);
    memcpy(f.b, frame, f.len);
    if (xRingbufferSend(queue, &f, offsetof(struct listen_frame, b) + f.len, 0) != pdTRUE) {
        listen_radio_lost_add();
    }
}
void listen_radio_lost_add(void) {
    atomic_fetch_add(&lost, 1u);
}
void listen_radio_receiving_set(bool on) {
    atomic_store(&receiving, on);
}

bool listen_radio_is_receiving(void) {
    return atomic_load(&receiving);
}
uint32_t listen_radio_lost_get(void) {
    return atomic_load(&lost);
}

bool listen_radio_take(struct listen_frame *out) {
    size_t n;
    void  *p = xRingbufferReceive(queue, &n, 0);
    if (p == NULL) {
        return false;
    }
    memcpy(out, p, n);
    vRingbufferReturnItem(queue, p);
    return true;
}
