/* What the shared radio code (src/) calls of its board, beside the bus and the
 * pins: the clock, the log, random numbers, the watchdog and a light. */
#include "support.h"
#include "board.h"
#include "log.h"
#include "log_fmt.h"
#include "rng.h"
#include "timebase.h"
#include "watchdog.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"

#include <stdlib.h>

/* --- Clock --------------------------------------------------------------------------- */
uint32_t IRAM_ATTR timebase_us(void) {
    return (uint32_t)esp_timer_get_time();
}
void IRAM_ATTR delay_us(uint32_t us) {
    const uint32_t start = timebase_us();
    /* +1: the clock may tick right after start was read. */
    while ((uint32_t)(timebase_us() - start) < us + 1u) {
    }
}

/* --- Log ----------------------------------------------------------------------------- */
/* The serial port takes about 0.1 ms a character, and the radio task has a frame
 * every few milliseconds: it only leaves its lines here, and a task on the other
 * core writes them out. */
#define LOG_BYTES 8192u

static RingbufHandle_t lines;
static uint32_t        lost; /* lines that found no room */

static void write_lines(void *arg) {
    (void)arg;
    uint32_t told = 0;
    for (;;) {
        size_t n;
        char  *line = xRingbufferReceive(lines, &n, portMAX_DELAY);
        if (line != NULL) {
            ESP_LOGI("radio", "%.*s", (int)n, line);
            vRingbufferReturnItem(lines, line);
        }
        const uint32_t now = __atomic_load_n(&lost, __ATOMIC_RELAXED);
        if (now != told) {
            ESP_LOGW("radio", "%lu lines lost, no room", (unsigned long)(now - told));
            told = now;
        }
    }
}

void support_start(void) {
    lines = xRingbufferCreate(LOG_BYTES, RINGBUF_TYPE_NOSPLIT);
    configASSERT(lines != NULL);
    BaseType_t ok = xTaskCreatePinnedToCore(
        write_lines, "radio_log", 3072, NULL, tskIDLE_PRIORITY + 1, NULL, 0);
    configASSERT(ok == pdPASS);
}

void log_printf(const char *fmt, ...) {
    char    line[192];
    va_list ap;
    va_start(ap, fmt);
    size_t n = log_format(line, sizeof line, fmt, ap);
    va_end(ap);
    while (n > 0 && (line[n - 1u] == '\n' || line[n - 1u] == '\r')) {
        n--;
    }
    if (n > 0 && xRingbufferSend(lines, line, n, 0) != pdTRUE) {
        __atomic_fetch_add(&lost, 1u, __ATOMIC_RELAXED);
    }
}

void fw_panic(const char *what, const char *file, int line) {
    esp_rom_printf("radio: %s (%s:%d)\n", what, file, line);
    abort(); /* restarts the board */
}

/* --- Random numbers: main.c keeps their noise source on ------------------------------ */
int rng_random(void *ctx, unsigned char *out, size_t len) {
    (void)ctx;
    esp_fill_random(out, len);
    return 0;
}
void rng_bytes(void *out, size_t len) {
    esp_fill_random(out, len);
}
bool rng_try_bytes(void *out, size_t len) {
    esp_fill_random(out, len);
    return true;
}

/* --- Watchdog and light ----------------------------------------------------------------- */
void watchdog_checkin(enum wdg_task who) {
    (void)who; /* the calling task's own, and only the radio task calls it */
    ESP_ERROR_CHECK(esp_task_wdt_reset());
}
void board_led(enum led led, bool on) {
    (void)led, (void)on; /* none on this board yet */
}
