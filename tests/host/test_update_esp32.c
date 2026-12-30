/* Updates on the ESP32-S3 (boards/esp32s3/main/update.c) with ESP-IDF's part made up: what the
 * emulator cannot show, such as a flash that fails. test_emulator.sh has the real one. */
#include "../../boards/esp32s3/main/update.c"

#include "test.h"

#define PLACE (20u * 1024u)
static const esp_partition_t ota_0 = {PLACE, "ota_0"}, ota_1 = {PLACE, "ota_1"};
static uint8_t  flash[PLACE];
static size_t   flash_n;
static unsigned open_n, selects, kept, restarts;
static bool     begin_fails, write_fails, end_fails, select_fails, keep_fails, online;
static esp_ota_img_states_t state = ESP_OTA_IMG_VALID;

const esp_partition_t *esp_ota_get_running_partition(void) {
    return &ota_0;
}
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *from) {
    (void)from;
    return &ota_1;
}
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *st) {
    (void)p;
    *st = state;
    return ESP_OK;
}
esp_err_t esp_ota_begin(const esp_partition_t *p, size_t size, esp_ota_handle_t *h) {
    CHECK(p == &ota_1 && size == OTA_WITH_SEQUENTIAL_WRITES && open_n == 0);
    if (begin_fails) {
        return ESP_FAIL;
    }
    open_n++;
    flash_n = 0;
    *h      = 7;
    return ESP_OK;
}
esp_err_t esp_ota_write(esp_ota_handle_t h, const void *data, size_t n) {
    CHECK(h == 7 && open_n == 1u && flash_n + n <= sizeof flash);
    if (write_fails) {
        return ESP_FAIL;
    }
    memcpy(flash + flash_n, data, n);
    flash_n += n;
    return ESP_OK;
}
esp_err_t esp_ota_end(esp_ota_handle_t h) {
    CHECK(h == 7 && open_n == 1u);
    open_n--;
    return end_fails ? ESP_ERR_OTA_VALIDATE_FAILED : ESP_OK;
}
esp_err_t esp_ota_abort(esp_ota_handle_t h) {
    CHECK(h == 7 && open_n == 1u);
    open_n--;
    return ESP_OK;
}
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p) {
    CHECK(p == &ota_1);
    selects += !select_fails;
    return select_fails ? ESP_FAIL : ESP_OK;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void) {
    kept += !keep_fails;
    return keep_fails ? ESP_FAIL : ESP_OK;
}
void network_address_get(char text[NETWORK_ADDRESS_MAX]) {
    strcpy(text, online ? "10.0.0.1" : "");
}
bool network_setup_is_on(void) {
    return false;
}
static bool saved = true;
void settings_restart(uint32_t now, uint32_t since) {
    restarts += saved || now - since >= 10000u;
}

static uint8_t image[PLACE + 2048u];
static char    said[96];
static int     put(uint32_t i, size_t n, bool more) {
    enum bridge_update_result rc;
    CHECK(board_update_block(i, more, image + i * 1024u, n, true));
    CHECK(board_update_is_busy() && !board_update_block(i, more, image, n, true));
    CHECK(board_update_result_take(&rc, said, sizeof said) && !board_update_is_busy());
    return (int)rc;
}
static int whole(size_t n) {
    int      rc   = BRIDGE_UPDATE_CONTINUE;
    uint32_t last = (uint32_t)((n - 1u) / 1024u);
    for (uint32_t i = 0; i <= last && rc == BRIDGE_UPDATE_CONTINUE; i++) {
        rc = put(i, i < last ? 1024u : n - i * 1024u, i < last);
    }
    return rc;
}

static void test_image(void) {
    enum bridge_update_result rc;
    CHECK(!board_update_result_take(&rc, said, sizeof said));
    CHECK(board_update_block(0, true, image, 1024, false));
    CHECK(board_update_result_take(&rc, NULL, 0) && rc == BRIDGE_UPDATE_REFUSED);
    CHECK_EQ(put(1, 1024, true), BRIDGE_UPDATE_INCOMPLETE);
    CHECK_EQ(put(0, 1024, false), BRIDGE_UPDATE_BAD);
    CHECK_EQ(put(0, 500, true), BRIDGE_UPDATE_BAD);
    static const size_t WRONG[] = {0, 32, 288, 296, 319};
    for (unsigned i = 0; i < sizeof WRONG / sizeof WRONG[0]; i++) {
        image[WRONG[i]] ^= 1u;
        CHECK_EQ(put(0, 1024, true), BRIDGE_UPDATE_BAD);
        image[WRONG[i]] ^= 1u;
    }
    CHECK(open_n == 0);
    /* Each failure drops the image, and the next one goes. */
    begin_fails = true;
    CHECK_EQ(whole(5000), BRIDGE_UPDATE_FAILED);
    begin_fails = false;
    write_fails = true;
    CHECK_EQ(whole(5000), BRIDGE_UPDATE_FAILED);
    write_fails = false;
    CHECK(open_n == 0);
    CHECK_EQ(put(0, 1024, true), BRIDGE_UPDATE_CONTINUE);
    CHECK_EQ(put(1, 1000, true), BRIDGE_UPDATE_BAD);
    CHECK_EQ(put(1, 1024, true), BRIDGE_UPDATE_INCOMPLETE);
    CHECK_EQ(whole(PLACE + 1024u), BRIDGE_UPDATE_TOO_LARGE);
    CHECK(open_n == 0);
    end_fails = true;
    CHECK_EQ(whole(5000), BRIDGE_UPDATE_BAD);
    end_fails    = false;
    select_fails = true;
    CHECK_EQ(whole(5000), BRIDGE_UPDATE_FAILED);
    select_fails = false;
    CHECK(selects == 0 && open_n == 0);
    /* The sender goes, and one starts over. */
    CHECK_EQ(put(0, 1024, true), BRIDGE_UPDATE_CONTINUE);
    board_update_cancel();
    CHECK(open_n == 0);
    CHECK_EQ(put(1, 1024, true), BRIDGE_UPDATE_INCOMPLETE);
    /* While on trial there is no place for another. */
    on_trial = true;
    CHECK_EQ(put(0, 1024, true), BRIDGE_UPDATE_REFUSED);
    on_trial = false;
    /* A block sent again counts once, also the last one. */
    for (uint32_t i = 0; i < 4u; i++) {
        CHECK_EQ(put(i, 1024, true), BRIDGE_UPDATE_CONTINUE);
        CHECK_EQ(put(i, 1024, true), BRIDGE_UPDATE_CONTINUE);
    }
    CHECK_EQ(put(4, 904, false), BRIDGE_UPDATE_DONE);
    CHECK_EQ(put(4, 904, false), BRIDGE_UPDATE_DONE);
    CHECK_EQ(put(0, 1024, true), BRIDGE_UPDATE_REFUSED);
    CHECK(selects == 1u && flash_n == 5000u && memcmp(flash, image, 5000) == 0);
    update_poll(9000);
    update_poll(11900);
    CHECK_EQ(restarts, 0);
    saved = false;
    update_poll(12000);
    CHECK_EQ(restarts, 0); /* a change is still to be saved */
    saved = true;
    update_poll(12010);
    CHECK_EQ(restarts, 1);
    up.done = false;
}

static void test_trial(void) {
    state = ESP_OTA_IMG_PENDING_VERIFY;
    update_start();
    CHECK(!board_image_is_confirmed());
    update_poll(5000);
    online = true;
    update_poll(10000);
    update_poll(60000);
    online = false; /* it counts from the start again */
    update_poll(61000);
    online = true;
    update_poll(62000);
    update_poll(121000);
    CHECK(kept == 0 && !board_image_is_confirmed());
    keep_fails = true;
    update_poll(122000);
    keep_fails = false;
    update_poll(123000);
    CHECK_EQ(kept, 0);
    update_poll(132000);
    CHECK(kept == 1u && board_image_is_confirmed());
    update_poll(700000);
    CHECK_EQ(restarts, 1);
    /* Never online. */
    online = false;
    update_start();
    update_poll(599999);
    CHECK_EQ(restarts, 1);
    update_poll(600000);
    CHECK_EQ(restarts, 2);
}

int main(void) {
    for (size_t i = 0; i < sizeof image; i++) {
        image[i] = (uint8_t)(i * 31u + i / 251u);
    }
    const uint32_t magic = ESP_APP_DESC_MAGIC_WORD;
    image[0]             = ESP_IMAGE_HEADER_MAGIC;
    memcpy(image + 32, &magic, 4);
    memcpy(image + 288, &update_board_desc, sizeof update_board_desc);
    test_image();
    test_trial();
    return TEST_REPORT("test_update_esp32");
}
