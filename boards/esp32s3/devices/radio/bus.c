/* The radio's SPI bus on the ESP32-S3: that of src/spi1.h, with the radio alone on it.
 *
 * The SPI hardware is used directly and polled: ESP-IDF's driver takes locks,
 * and an answer to a device is sent from the interrupt. This file is in internal RAM
 * (linker.lf). Nothing here has run on a real board. */
#include "log.h"
#include "radio_pins.h"
#include "spi1.h"

#include "driver/gpio.h"
#include "esp_private/gpio.h"
#include "esp_private/periph_ctrl.h"
#include "esp_rom_gpio.h"
#include "hal/gpio_ll.h"
#include "hal/spi_ll.h"
#include "soc/spi_periph.h"
#include "soc/spi_pins.h"

#include <string.h>

#if CONFIG_BRIDGE_DEVICES_SX1262
/* As the board is wired, through the pin matrix. */
#include "sx1262_board.h"
#define PIN_CS     BOARD_CS
#define PIN_MOSI   BOARD_MOSI
#define PIN_SCK    BOARD_SCK
#define PIN_MISO   BOARD_MISO
#define SCK_MAX_HZ 8000000 /* the chip takes 16 MHz (datasheet table 8-1) */
static void pins_connect(void) {
    const gpio_config_t out = {.pin_bit_mask = BIT64(PIN_SCK) | BIT64(PIN_MOSI),
                               .mode         = GPIO_MODE_OUTPUT};
    const gpio_config_t in  = {.pin_bit_mask = BIT64(PIN_MISO), .mode = GPIO_MODE_INPUT};
    ESP_ERROR_CHECK(gpio_config(&out));
    ESP_ERROR_CHECK(gpio_config(&in));
    esp_rom_gpio_connect_out_signal(PIN_SCK, FSPICLK_OUT_IDX, false, false);
    esp_rom_gpio_connect_out_signal(PIN_MOSI, FSPID_OUT_IDX, false, false);
    esp_rom_gpio_connect_in_signal(PIN_MISO, FSPIQ_IN_IDX, false);
}
#else
/* SPI2's own pins, which need no detour through the pin matrix. */
#define PIN_CS     SPI2_IOMUX_PIN_NUM_CS   /* GPIO10 */
#define PIN_MOSI   SPI2_IOMUX_PIN_NUM_MOSI /* GPIO11 */
#define PIN_SCK    SPI2_IOMUX_PIN_NUM_CLK  /* GPIO12 */
#define PIN_MISO   SPI2_IOMUX_PIN_NUM_MISO /* GPIO13 */
_Static_assert(PIN_CS == 10 && PIN_MOSI == 11 && PIN_SCK == 12 && PIN_MISO == 13,
               "the wiring of docs/boards/esp32s3/esp32-radio.md");
#define SCK_MAX_HZ 6500000                 /* burst access, as on the IB01 (src/spi1.c) */
static void pins_connect(void) {
    ESP_ERROR_CHECK(gpio_iomux_output(PIN_SCK, SPI2_FUNC_NUM));
    ESP_ERROR_CHECK(gpio_iomux_output(PIN_MOSI, SPI2_FUNC_NUM));
    ESP_ERROR_CHECK(gpio_iomux_input(PIN_MISO, SPI2_FUNC_NUM, FSPIQ_IN_IDX));
}
#endif

#define SOURCE_HZ 80000000
#define BUFFER    64u     /* the SPI hardware's own */
#define SPIN_MAX  100000u /* 64 bytes take about 0.1 ms; this is several ms */

portMUX_TYPE radio_mux = portMUX_INITIALIZER_UNLOCKED;

static spi_dev_t *const bus = &GPSPI2;
static int              sck_hz;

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

    pins_connect();
    /* With no CC1101 there MISO reads "not ready". */
    ESP_ERROR_CHECK(gpio_set_pull_mode(PIN_MISO, GPIO_PULLUP_ONLY));

    /* The weakest edges: strong ones disturb the receiver (docs/boards/esp32s3/esp32-radio.md,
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
    if (((PIN_CS < 32 ? GPIO.out : GPIO.out1.val) & BIT(PIN_CS % 32)) == 0) {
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
