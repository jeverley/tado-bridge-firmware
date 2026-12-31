/* The screen of Heltec's WiFi LoRa 32 V4 (screen.h): 128 by 64 dots, an SSD1315, which takes the
 * SSD1306's commands (docs/boards/esp32s3/sx1262.md, "Hardware"). Nothing here has run on a real
 * board. */
#include "screen.h"

#include "bridge_listener.h"
#include "config_page.h"
#include "network.h"
#include "screen_text.h"
#include "settings.h"
#include "sx1262_board.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_ssd1306.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <string.h>

#define PIN_POWER ((gpio_num_t)BOARD_SCREEN_POWER)
#define PIN_RESET ((gpio_num_t)BOARD_SCREEN_RESET)
#define PIN_SDA   ((gpio_num_t)BOARD_SCREEN_SDA)
#define PIN_SCL   ((gpio_num_t)BOARD_SCREEN_SCL)
#define ADDRESS   0x3Cu
#define SCL_HZ    400000u
#define WAIT_MS   50u /* for its power, and at most for an answer, as the bridge waits too */
#define LOOK_MS   200u

static esp_lcd_panel_handle_t panel; /* NULL: none, or it failed */
static struct screen_light    light;
static bool                   woken = true, lit;
static char                   shown[SCREEN_LINES][SCREEN_SIGNS + 1u];

static i2c_master_bus_handle_t bus;
static esp_lcd_panel_handle_t  opened; /* also while `panel` is NULL */
static int                     power;  /* the level of its pin that is taken for on */

/* With its power at this level. */
static esp_err_t wake_up(int level) {
    power       = level;
    esp_err_t e = gpio_set_level(PIN_POWER, (uint32_t)level);
    vTaskDelay(pdMS_TO_TICKS(WAIT_MS));
    e = e != ESP_OK ? e : esp_lcd_panel_reset(opened);
    /* Before the first command, so that a board without a screen costs one question. */
    e = e != ESP_OK ? e : i2c_master_probe(bus, ADDRESS, WAIT_MS);
    e = e != ESP_OK ? e : esp_lcd_panel_init(opened);
    /* Upright, as Heltec's own library has it. */
    e = e != ESP_OK ? e : esp_lcd_panel_mirror(opened, true, true);
    if (e == ESP_OK) {
        ESP_LOGI("screen", "answers, power pin %s", level != 0 ? "high" : "low");
    }
    return e;
}

static esp_err_t open_it(void) {
    const gpio_config_t out = {.pin_bit_mask = BIT64(PIN_POWER), .mode = GPIO_MODE_OUTPUT};
    const i2c_master_bus_config_t       bc = {.i2c_port                     = -1,
                                              .sda_io_num                   = PIN_SDA,
                                              .scl_io_num                   = PIN_SCL,
                                              .clk_source                   = I2C_CLK_SRC_DEFAULT,
                                              .glitch_ignore_cnt            = 7,
                                              .flags.enable_internal_pullup = true};
    const esp_lcd_panel_io_i2c_config_t ic = {.dev_addr               = ADDRESS,
                                              .scl_speed_hz           = SCL_HZ,
                                              .control_phase_bytes    = 1,
                                              .dc_bit_offset          = 6,
                                              .lcd_cmd_bits           = 8,
                                              .lcd_param_bits         = 8,
                                              .transaction_timeout_ms = WAIT_MS};
    const esp_lcd_panel_dev_config_t    pc = {.reset_gpio_num = PIN_RESET, .bits_per_pixel = 1};
    esp_lcd_panel_io_handle_t           io;
    esp_err_t                           e = gpio_set_level(PIN_POWER, 0);
    e                                     = e != ESP_OK ? e : gpio_config(&out);
    e                                     = e != ESP_OK ? e : i2c_new_master_bus(&bc, &bus);
    e = e != ESP_OK ? e : esp_lcd_new_panel_io_i2c(bus, &ic, &io);
    return e != ESP_OK ? e : esp_lcd_new_panel_ssd1306(io, &pc, &opened);
}

/* For good, and dark: it would go on showing what it had. Neither pin needs an answer from it. */
static void give_up(const char *what, esp_err_t e) {
    ESP_LOGW("screen", "%s: %s", what, esp_err_to_name(e));
    panel = NULL;
    (void)gpio_set_level(PIN_RESET, 0);
    (void)gpio_set_level(PIN_POWER, power != 0 ? 0 : 1);
}

/* Sources differ on which level is on (docs/boards/esp32s3/sx1262.md, "Heltec's V4"), so it is low
 * first, then high. */
void screen_start(void) {
    esp_err_t e = open_it();
    if (e == ESP_OK) {
        e = wake_up(0);
        e = e == ESP_OK ? e : wake_up(1);
    }
    if (e == ESP_OK) {
        panel = opened;
    } else {
        give_up("none", e);
    }
}

void screen_wake(void) {
    woken = true;
}

/* Only the lines that are new are sent, 6 ms for each. */
static esp_err_t show(char text[SCREEN_LINES][SCREEN_SIGNS + 1u], bool all) {
    static uint8_t dots[2u * SCREEN_LINE_PX];
    esp_err_t      e = ESP_OK;
    for (unsigned i = 0; e == ESP_OK && i < SCREEN_LINES; i++) {
        if (all || strcmp(text[i], shown[i]) != 0) {
            screen_line_draw(text[i], dots);
            e = esp_lcd_panel_draw_bitmap(
                panel, 0, (int)(16u * i), SCREEN_LINE_PX, (int)(16u * i + 16u), dots);
            memcpy(shown[i], text[i], sizeof shown[i]);
        }
    }
    return e;
}

void screen_poll(uint32_t now_ms) {
    static uint32_t looked_ms;
    static char     known[NETWORK_ADDRESS_MAX]; /* the last address there was */
    if (panel == NULL || (!woken && now_ms - looked_ms < LOOK_MS)) {
        return;
    }
    looked_ms = now_ms;
    char                address[NETWORK_ADDRESS_MAX];
    static char         password[SETUP_PASSWORD_MAX];
    struct screen_facts f = {.asks     = config_page_is_waiting(),
                             .is_setup = network_setup_is_on(),
                             .password = password,
                             .address  = address};
    network_address_get(address);
    /* A new address is what somebody at the board may be waiting for. */
    const bool is_new = address[0] != '\0' && strcmp(address, known) != 0;
    if (is_new) {
        memcpy(known, address, sizeof known);
    }
    if (f.is_setup && password[0] == '\0') {
        (void)settings_setup_password_get(password);
    }
    const bool on = screen_light_poll(
        &light, now_ms, woken || is_new || f.asks, f.is_setup ? SCREEN_SETUP_MS : SCREEN_LIT_MS);
    woken       = false;
    esp_err_t e = ESP_OK;
    if (on) {
        const struct bridge_listener *l = bridge_listener_get();
        char                          text[SCREEN_LINES][SCREEN_SIGNS + 1u];
        if (l != NULL && l->is_on()) {
            struct bridge_listener_status s;
            l->status_get(&s);
            f.listens      = true;
            f.is_receiving = s.is_receiving;
            f.has_key   = s.key == BRIDGE_LISTENER_KEY_FOUND || s.key == BRIDGE_LISTENER_KEY_IN_USE;
            f.has_heard = s.has_heard;
            f.messages  = s.messages;
            f.heard_s   = s.heard_s;
        }
        screen_text(&f, text);
        e = show(text, !lit);
    }
    if (e == ESP_OK && on != lit) {
        e   = esp_lcd_panel_disp_on_off(panel, on);
        lit = on;
    }
    if (e != ESP_OK && power == 0 && wake_up(1) == ESP_OK) {
        /* It had answered on what was left of its power. */
        lit   = false;
        woken = true;
    } else if (e != ESP_OK) {
        give_up("stopped", e);
    }
}
