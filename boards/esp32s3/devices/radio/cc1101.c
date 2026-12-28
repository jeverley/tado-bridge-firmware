/* The CC1101's wires on the ESP32-S3 (docs/esp32-radio.md, "Parts and wiring"):
 * the bus of src/spi1.h, with the radio alone on it, and the two signal pins
 * with their interrupt (radio_pins.h).
 *
 * The SPI hardware is used directly and polled: ESP-IDF's driver takes locks,
 * and an answer to a device is sent from the interrupt. This file, and what the
 * interrupt calls, is in internal RAM (linker.lf). Nothing here has run on a
 * real board. */
#include "radio_pins.h"

#include "log.h"
#include "spi1.h"

#include "driver/gpio.h"
#include "esp_intr_alloc.h"
#include "esp_private/gpio.h"
#include "esp_private/periph_ctrl.h"
#include "hal/gpio_ll.h"
#include "hal/spi_ll.h"
#include "soc/spi_periph.h"
#include "soc/spi_pins.h"

#include <string.h>

/* SPI2's own pins, which need no detour through the chip's pin matrix. */
#define PIN_CS   SPI2_IOMUX_PIN_NUM_CS   /* GPIO10 */
#define PIN_MOSI SPI2_IOMUX_PIN_NUM_MOSI /* GPIO11 */
#define PIN_SCK  SPI2_IOMUX_PIN_NUM_CLK  /* GPIO12 */
#define PIN_MISO SPI2_IOMUX_PIN_NUM_MISO /* GPIO13 */
#define PIN_GDO0 GPIO_NUM_4
#define PIN_GDO2 GPIO_NUM_5
_Static_assert(PIN_CS == 10 && PIN_MOSI == 11 && PIN_SCK == 12 && PIN_MISO == 13,
               "the wiring of docs/esp32-radio.md");

#define SOURCE_HZ  80000000
#define SCK_MAX_HZ 6500000 /* burst access, as on the IB01 (src/spi1.c) */
#define BUFFER     64u     /* the SPI hardware's own, and the chip's */
#define SPIN_MAX   100000u /* 64 bytes take about 0.1 ms; this is several ms */

portMUX_TYPE radio_mux = portMUX_INITIALIZER_UNLOCKED;

static spi_dev_t *const bus = &GPSPI2;
static int              sck_hz;

/* --- The bus -------------------------------------------------------------------- */
void spi1_init(void) {
    /* Not selected before anything else moves. */
    ESP_ERROR_CHECK(gpio_set_level(PIN_CS, 1));
    const gpio_config_t cs = {.pin_bit_mask = BIT64(PIN_CS), .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&cs));

    PERIPH_RCC_ATOMIC() {
        spi_ll_enable_bus_clock(SPI2_HOST, true);
        spi_ll_reset_register(SPI2_HOST);
        spi_ll_enable_clock(SPI2_HOST, true);
    }
    spi_ll_master_init(bus);
    spi_ll_set_clk_source(bus, SPI_CLK_SRC_APB);
    sck_hz = spi_ll_master_set_clock(bus, SOURCE_HZ, SCK_MAX_HZ, 128);
    configASSERT(sck_hz <= SCK_MAX_HZ);
    spi_ll_master_set_mode(bus, 0);
    spi_ll_set_half_duplex(bus, false);
    spi_ll_set_tx_lsbfirst(bus, false);
    spi_ll_set_rx_lsbfirst(bus, false);
    spi_ll_set_mosi_delay(bus, 0, 0);
    spi_ll_set_miso_delay(bus, 0, 0);
    spi_ll_set_command_bitlen(bus, 0);
    spi_ll_set_addr_bitlen(bus, 0);
    spi_ll_set_dummy(bus, 0);
    spi_ll_enable_mosi(bus, 1);
    spi_ll_enable_miso(bus, 1);
    spi_ll_master_select_cs(bus, -1); /* the pin is ours */
    spi_ll_apply_config(bus);

    /* The pull-up: with no chip there MISO reads "not ready". */
    ESP_ERROR_CHECK(gpio_iomux_output(PIN_SCK, SPI2_FUNC_NUM));
    ESP_ERROR_CHECK(gpio_iomux_output(PIN_MOSI, SPI2_FUNC_NUM));
    ESP_ERROR_CHECK(gpio_iomux_input(PIN_MISO, SPI2_FUNC_NUM, FSPIQ_IN_IDX));
    ESP_ERROR_CHECK(gpio_set_pull_mode(PIN_MISO, GPIO_PULLUP_ONLY));

    /* The weakest edges: strong ones disturb the receiver (docs/esp32-radio.md,
     * "Quiet wires"). After the pins have their functions. */
    ESP_ERROR_CHECK(gpio_set_drive_capability(PIN_CS, GPIO_DRIVE_CAP_0));
    ESP_ERROR_CHECK(gpio_set_drive_capability(PIN_SCK, GPIO_DRIVE_CAP_0));
    ESP_ERROR_CHECK(gpio_set_drive_capability(PIN_MOSI, GPIO_DRIVE_CAP_0));
}

uint32_t spi1_sck_hz(void) {
    return (uint32_t)sck_hz;
}

/* One user of the bus: the radio task, and its interrupt between two of the
 * task's accesses. */
void spi1_lock(void) {}
void spi1_unlock(void) {}

void spi1_select(enum spi1_dev dev) {
    (void)dev;
    radio_critical_enter();
    gpio_ll_set_level(&GPIO, PIN_CS, 0);
}

/* Each transfer is over when spi1_xfer() or spi1_read() returns. */
void spi1_deselect(enum spi1_dev dev) {
    (void)dev;
    gpio_ll_set_level(&GPIO, PIN_CS, 1);
    radio_critical_exit();
}

bool spi1_select_from_isr(enum spi1_dev dev) {
    (void)dev;
    if ((GPIO.out & BIT(PIN_CS)) == 0) {
        return false; /* cannot happen while the task selects inside a critical section */
    }
    gpio_ll_set_level(&GPIO, PIN_CS, 0);
    return true;
}

void spi1_deselect_from_isr(enum spi1_dev dev) {
    (void)dev;
    gpio_ll_set_level(&GPIO, PIN_CS, 1);
}

/* n bytes, at most BUFFER, out of and into the hardware's buffer. */
static void transfer(size_t n) {
    spi_ll_set_mosi_bitlen(bus, n * 8u);
    spi_ll_cpu_tx_fifo_reset(bus);
    spi_ll_apply_config(bus);
    spi_ll_user_start(bus);
    for (uint32_t spin = SPIN_MAX; spi_ll_get_running_cmd(bus) != 0; spin--) {
        if (spin == 0) {
            fw_panic("SPI2 does not finish", __FILE__, __LINE__);
        }
    }
}

uint8_t spi1_xfer(uint8_t out) {
    bus->data_buf[0] = out;
    transfer(1);
    return (uint8_t)bus->data_buf[0];
}

void spi1_read(uint8_t *dst, size_t n) {
    while (n != 0) {
        const size_t part = n < BUFFER ? n : BUFFER;
        for (size_t w = 0; w < (part + 3u) / 4u; w++) {
            bus->data_buf[w] = 0;
        }
        transfer(part);
        spi_ll_read_buffer(bus, dst, part * 8u);
        dst += part;
        n -= part;
    }
}

bool spi1_miso_high(void) {
    return gpio_ll_get_level(&GPIO, PIN_MISO) != 0;
}

/* --- The signal pins --------------------------------------------------------------- */
bool radio_gdo0_is_high(void) {
    return gpio_ll_get_level(&GPIO, PIN_GDO0) != 0;
}
void radio_gdo0_irq_clear(void) {
    gpio_ll_clear_intr_status(&GPIO, BIT(PIN_GDO0));
}
void radio_gdo2_irq_clear(void) {
    gpio_ll_clear_intr_status(&GPIO, BIT(PIN_GDO2));
}
void radio_gdo_irqs_forget(void) {
    gpio_ll_clear_intr_status(&GPIO, BIT(PIN_GDO0) | BIT(PIN_GDO2));
}
void radio_gdo_irqs_on(void) {
    gpio_ll_intr_enable_on_core(&GPIO, RADIO_CORE, PIN_GDO0);
    gpio_ll_intr_enable_on_core(&GPIO, RADIO_CORE, PIN_GDO2);
}
void radio_gdo_irqs_off(void) {
    gpio_ll_intr_disable(&GPIO, PIN_GDO0);
    gpio_ll_intr_disable(&GPIO, PIN_GDO2);
}

/* GDO0 first, as on the IB01, whose processor takes the lower number first. */
static void on_edge(void *arg) {
    (void)arg;
    uint32_t pins;
    gpio_ll_get_intr_status(&GPIO, RADIO_CORE, &pins);
    if (pins & BIT(PIN_GDO0)) {
        RADIO_GDO0_ISR();
    }
    if (pins & BIT(PIN_GDO2)) {
        RADIO_GDO2_ISR();
    }
}

/* Without PSRAM the interrupt waits while the flash is written, as what it calls can be there. A
 * frame can be lost then, and no answer is late, as such an image cannot send (start.c). */
#if CONFIG_SPIRAM_XIP_FROM_PSRAM
#define DURING_FLASH ESP_INTR_FLAG_IRAM
#else
#define DURING_FLASH 0
#endif

/* Called by the radio task, so that the interrupt is on its core. Level 3, the
 * highest that may wake a task. */
void radio_gdo_irqs_setup(void) {
    configASSERT(xPortGetCoreID() == RADIO_CORE);
    const gpio_config_t in = {.pin_bit_mask = BIT64(PIN_GDO0) | BIT64(PIN_GDO2),
                              .mode         = GPIO_MODE_INPUT,
                              .pull_down_en = GPIO_PULLDOWN_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&in));
    ESP_ERROR_CHECK(gpio_set_intr_type(PIN_GDO0, GPIO_INTR_ANYEDGE));
    ESP_ERROR_CHECK(gpio_set_intr_type(PIN_GDO2, GPIO_INTR_POSEDGE));
    gpio_isr_handle_t h;
    ESP_ERROR_CHECK(gpio_isr_register(on_edge, NULL, ESP_INTR_FLAG_LEVEL3 | DURING_FLASH, &h));
    configASSERT(esp_intr_get_cpu(h) == RADIO_CORE);
}
