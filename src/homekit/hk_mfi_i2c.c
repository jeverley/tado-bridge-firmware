/* The MFi coprocessor's bus (src/homekit/hk_mfi.h "Port"): I2C1 on PB6
 * (SCL) and PB7 (SDA), master, 100 kHz, polled. HOMEKIT=1 images only;
 * src/board.c keeps every other image off these pins.
 *
 * Pins: PB6 and PB7 read high with the internal pull-downs on, so the
 * board pulls them up (docs/boards/ib01/hardware.md:68); they are I2C1's SCL and SDA
 * on AF4 (ST DS10314, the alternate function table). Open drain with no
 * internal pull: the board's pull-ups set the bus. 100 kHz is the
 * standard mode, which every coprocessor version supports [I].
 *
 * Sequences: RM0383 "I2C master mode", polled, for the STM32F4's I2C v1
 * (start, address, ADDR cleared by reading SR1 then SR2; for a read of
 * one byte ACK is cleared before ADDR and STOP set right after; for two,
 * POS and ACK are set before the start, ACK cleared with ADDR, then BTF;
 * for more, the last three bytes are taken around BTF). Each flag is
 * waited for at most STEP_MS; a timeout, a lost arbitration or a bus
 * error resets the peripheral and reports HK_MFI_BUS_FAIL. An address that
 * gets no acknowledge is HK_MFI_BUS_NACK, which hk_mfi.c tries again. */
#include "hk_mfi.h"

#include "clock.h"
#include "watchdog.h"

#include "FreeRTOS.h"
#include "task.h"

#include <libopencm3/stm32/gpio.h>
#include <libopencm3/stm32/i2c.h>
#include <libopencm3/stm32/rcc.h>

#if !HOMEKIT
#error "only HOMEKIT=1 images drive the coprocessor's bus (CLAUDE.md hard rules)"
#endif

#define BUS       I2C1
#define SCL_PIN   GPIO6
#define SDA_PIN   GPIO7
#define STEP_MS   10u /* a byte takes 90 us at 100 kHz */
#define SR1_ERROR (I2C_SR1_ARLO | I2C_SR1_BERR)

static void setup(void) {
    rcc_periph_reset_pulse(RST_I2C1);
    i2c_peripheral_disable(BUS);
    i2c_set_speed(BUS, i2c_speed_sm_100k, clock_apb1_hz / 1000000u);
    i2c_peripheral_enable(BUS);
}

void hk_mfi_bus_init(void) {
    rcc_periph_clock_enable(RCC_GPIOB);
    rcc_periph_clock_enable(RCC_I2C1);
    gpio_set_af(GPIOB, GPIO_AF4, SCL_PIN | SDA_PIN);
    gpio_set_output_options(GPIOB, GPIO_OTYPE_OD, GPIO_OSPEED_2MHZ, SCL_PIN | SDA_PIN);
    gpio_mode_setup(GPIOB, GPIO_MODE_AF, GPIO_PUPD_NONE, SCL_PIN | SDA_PIN);
    setup();
}

/* The net task waits here while the chip wakes or signs, up to
 * HK_MFI_RETRY_MS a transfer: it checks in, so the watchdog (2 s at the
 * least, src/watchdog.h) never sees it as stuck. */
void hk_mfi_port_wait_ms(unsigned ms) {
    watchdog_checkin(WDG_NET);
    vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1u);
}

enum wait { W_OK, W_NACK, W_FAIL };

static enum wait wait_sr1(uint32_t mask) {
    TickType_t t0 = xTaskGetTickCount();
    for (;;) {
        uint32_t sr1 = I2C_SR1(BUS);
        if (sr1 & mask) {
            return W_OK;
        }
        if (sr1 & I2C_SR1_AF) {
            return W_NACK;
        }
        if ((sr1 & SR1_ERROR) || xTaskGetTickCount() - t0 > pdMS_TO_TICKS(STEP_MS)) {
            return W_FAIL;
        }
    }
}

/* The bus idle and no STOP pending, before a START. */
static bool idle(void) {
    TickType_t t0 = xTaskGetTickCount();
    while ((I2C_SR2(BUS) & I2C_SR2_BUSY) || (I2C_CR1(BUS) & I2C_CR1_STOP)) {
        if (xTaskGetTickCount() - t0 > pdMS_TO_TICKS(STEP_MS)) {
            return false;
        }
    }
    return true;
}

static enum hk_mfi_bus end(enum wait w) {
    I2C_SR1(BUS) &= ~(I2C_SR1_AF | SR1_ERROR);
    I2C_CR1(BUS) &= ~(I2C_CR1_POS | I2C_CR1_ACK);
    if (w == W_NACK) {
        i2c_send_stop(BUS);
        return HK_MFI_BUS_NACK;
    }
    setup(); /* a hung bus or a lost arbitration: start the peripheral afresh */
    return HK_MFI_BUS_FAIL;
}

static void clear_addr(void) {
    (void)I2C_SR1(BUS);
    (void)I2C_SR2(BUS);
}

/* START and the address; ADDR is left set. */
static enum wait begin(uint8_t addr, bool read) {
    enum wait w;
    if (!idle()) {
        return W_FAIL;
    }
    i2c_send_start(BUS);
    if ((w = wait_sr1(I2C_SR1_SB)) != W_OK) {
        return w;
    }
    I2C_DR(BUS) = (uint32_t)(addr << 1 | (read ? 1u : 0u));
    return wait_sr1(I2C_SR1_ADDR);
}

enum hk_mfi_bus hk_mfi_bus_write(uint8_t addr, const uint8_t *bytes, size_t n) {
    enum wait w = begin(addr, false);
    if (w != W_OK) {
        return end(w);
    }
    clear_addr();
    for (size_t i = 0; i < n; i++) {
        if ((w = wait_sr1(I2C_SR1_TxE)) != W_OK) {
            return end(w);
        }
        I2C_DR(BUS) = bytes[i];
    }
    if ((w = wait_sr1(I2C_SR1_BTF)) != W_OK) {
        return end(w);
    }
    i2c_send_stop(BUS);
    return HK_MFI_BUS_OK;
}

enum hk_mfi_bus hk_mfi_bus_read(uint8_t addr, uint8_t *bytes, size_t n) {
    enum wait w;
    if (n == 0) {
        return HK_MFI_BUS_OK;
    }
    if (n == 2u) {
        I2C_CR1(BUS) |= I2C_CR1_POS | I2C_CR1_ACK;
    } else if (n > 2u) {
        I2C_CR1(BUS) |= I2C_CR1_ACK;
    } else {
        I2C_CR1(BUS) &= ~I2C_CR1_ACK;
    }
    if ((w = begin(addr, true)) != W_OK) {
        return end(w);
    }
    if (n == 1u) {
        taskENTER_CRITICAL();
        clear_addr();
        i2c_send_stop(BUS);
        taskEXIT_CRITICAL();
        if ((w = wait_sr1(I2C_SR1_RxNE)) != W_OK) {
            return end(w);
        }
        bytes[0] = (uint8_t)I2C_DR(BUS);
        return HK_MFI_BUS_OK;
    }
    if (n == 2u) {
        taskENTER_CRITICAL();
        clear_addr();
        I2C_CR1(BUS) &= ~I2C_CR1_ACK;
        taskEXIT_CRITICAL();
        if ((w = wait_sr1(I2C_SR1_BTF)) != W_OK) {
            return end(w);
        }
        taskENTER_CRITICAL();
        i2c_send_stop(BUS);
        bytes[0] = (uint8_t)I2C_DR(BUS);
        taskEXIT_CRITICAL();
        bytes[1] = (uint8_t)I2C_DR(BUS);
        I2C_CR1(BUS) &= ~I2C_CR1_POS;
        return HK_MFI_BUS_OK;
    }
    clear_addr();
    size_t i = 0;
    for (; n - i > 3u; i++) {
        if ((w = wait_sr1(I2C_SR1_RxNE)) != W_OK) {
            return end(w);
        }
        bytes[i] = (uint8_t)I2C_DR(BUS);
    }
    /* The last three: byte N-2 in DR and N-1 in the shift register. */
    if ((w = wait_sr1(I2C_SR1_BTF)) != W_OK) {
        return end(w);
    }
    I2C_CR1(BUS) &= ~I2C_CR1_ACK;
    bytes[i++] = (uint8_t)I2C_DR(BUS);
    if ((w = wait_sr1(I2C_SR1_BTF)) != W_OK) {
        return end(w);
    }
    taskENTER_CRITICAL();
    i2c_send_stop(BUS);
    bytes[i++] = (uint8_t)I2C_DR(BUS);
    taskEXIT_CRITICAL();
    if ((w = wait_sr1(I2C_SR1_RxNE)) != W_OK) {
        return end(w);
    }
    bytes[i] = (uint8_t)I2C_DR(BUS);
    return HK_MFI_BUS_OK;
}
