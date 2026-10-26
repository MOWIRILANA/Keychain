#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"

#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

// ============================================================
// CONFIGURATION
// ESP32-C3 Super Mini
// OLED SSD1306 128x64 I2C
// ============================================================

#define OLED_WIDTH       128
#define OLED_HEIGHT      64
#define OLED_ADDR        0x3C

#define I2C_SDA_GPIO     GPIO_NUM_4
#define I2C_SCL_GPIO     GPIO_NUM_5
#define I2C_FREQ_HZ      100000

#define LED_GPIO         GPIO_NUM_8

#define MAX_AP_RECORDS   20

static const char *TAG = "ESP32_EYE";

// ============================================================
// GLOBAL VARIABLES
// ============================================================

static i2c_master_bus_handle_t i2c_bus;
static i2c_master_dev_handle_t oled_dev;

static uint8_t framebuffer[OLED_WIDTH * OLED_HEIGHT / 8];

// ============================================================
// OLED LOW-LEVEL I2C
// ============================================================

static esp_err_t oled_write_command(uint8_t cmd)
{
    uint8_t data[2] = {0x00, cmd};

    return i2c_master_transmit(
        oled_dev,
        data,
        sizeof(data),
        100
    );
}

static esp_err_t oled_write_data(
    const uint8_t *data,
    size_t length
)
{
    uint8_t packet[17];

    packet[0] = 0x40;

    while (length > 0) {
        size_t chunk = length > 16 ? 16 : length;

        memcpy(&packet[1], data, chunk);

        esp_err_t ret = i2c_master_transmit(
            oled_dev,
            packet,
            chunk + 1,
            100
        );

        if (ret != ESP_OK) {
            return ret;
        }

        data += chunk;
        length -= chunk;
    }

    return ESP_OK;
}

// ============================================================
// OLED INITIALIZATION
// ============================================================

static void oled_init(void)
{
    i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = I2C_SDA_GPIO,
        .scl_io_num = I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };

    ESP_ERROR_CHECK(
        i2c_new_master_bus(&bus_config, &i2c_bus)
    );

    i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OLED_ADDR,
        .scl_speed_hz = I2C_FREQ_HZ,
    };

    ESP_ERROR_CHECK(
        i2c_master_bus_add_device(
            i2c_bus,
            &device_config,
            &oled_dev
        )
    );

    vTaskDelay(pdMS_TO_TICKS(100));

    // SSD1306 initialization sequence
    const uint8_t init_sequence[] = {
        0xAE,       // Display OFF
        0xD5, 0x80, // Display clock
        0xA8, 0x3F, // Multiplex ratio: 64
        0xD3, 0x00, // Display offset
        0x40,       // Start line
        0x8D, 0x14, // Charge pump ON
        0x20, 0x00, // Horizontal addressing mode
        0xA1,       // Segment remap
        0xC8,       // COM scan direction
        0xDA, 0x12, // COM pins configuration
        0x81, 0x7F, // Contrast
        0xD9, 0xF1, // Pre-charge period
        0xDB, 0x40, // VCOMH deselect level
        0xA4,       // Display follows RAM
        0xA6,       // Normal display
        0x2E,       // Disable scrolling
        0xAF        // Display ON
    };

    for (size_t i = 0;
         i < sizeof(init_sequence);
         i++) {
        ESP_ERROR_CHECK(
            oled_write_command(init_sequence[i])
        );
    }

    memset(framebuffer, 0, sizeof(framebuffer));
}

// ============================================================
// FRAMEBUFFER GRAPHICS
// ============================================================

static void draw_pixel(int x, int y, bool color)
{
    if (x < 0 || x >= OLED_WIDTH ||
        y < 0 || y >= OLED_HEIGHT) {
        return;
    }

    size_t index = x + (y / 8) * OLED_WIDTH;
    uint8_t mask = 1U << (y % 8);

    if (color) {
        framebuffer[index] |= mask;
    } else {
        framebuffer[index] &= (uint8_t)~mask;
    }
}

static void clear_screen(void)
{
    memset(framebuffer, 0, sizeof(framebuffer));
}

static void draw_filled_ellipse(
    int cx,
    int cy,
    int rx,
    int ry,
    bool color
)
{
    if (rx <= 0 || ry <= 0) {
        return;
    }

    for (int y = -ry; y <= ry; y++) {
        for (int x = -rx; x <= rx; x++) {
            float dx = (float)x / rx;
            float dy = (float)y / ry;

            if ((dx * dx + dy * dy) <= 1.0f) {
                draw_pixel(cx + x, cy + y, color);
            }
        }
    }
}

static void draw_filled_circle(
    int cx,
    int cy,
    int radius,
    bool color
)
{
    draw_filled_ellipse(
        cx,
        cy,
        radius,
        radius,
        color
    );
}

// ============================================================
// EYE ANIMATION
// ============================================================

static void draw_eye(
    int cx,
    int cy,
    int eye_width,
    int eye_height,
    int pupil_offset_x,
    int pupil_offset_y,
    bool blink
)
{
    // Eye is horizontally centered at cx.
    if (blink) {
        // Closed eyelid
        draw_filled_ellipse(
            cx,
            cy,
            eye_width,
            2,
            true
        );

        draw_filled_ellipse(
            cx,
            cy,
            eye_width - 3,
            1,
            false
        );

        return;
    }

    // White eyeball
    draw_filled_ellipse(
        cx,
        cy,
        eye_width,
        eye_height,
        true
    );

    // Black pupil
    draw_filled_circle(
        cx + pupil_offset_x,
        cy + pupil_offset_y,
        7,
        false
    );

    // White reflection
    draw_filled_circle(
        cx + pupil_offset_x - 2,
        cy + pupil_offset_y - 3,
        2,
        true
    );
}

static void draw_eyes(
    int eye_height,
    int pupil_offset_x,
    int pupil_offset_y,
    bool blink
)
{
    clear_screen();

    // Left eye
    draw_eye(
        36,             // Center X
        32,             // Center Y
        25,             // Half width
        eye_height,     // Half height
        pupil_offset_x,
        pupil_offset_y,
        blink
    );

    // Right eye
    draw_eye(
        92,
        32,
        25,
        eye_height,
        pupil_offset_x,
        pupil_offset_y,
        blink
    );
}

// ============================================================
// SEND FRAMEBUFFER TO OLED
// ============================================================

static void oled_update(void)
{
    ESP_ERROR_CHECK(
        oled_write_command(0x21) // Column address
    );

    ESP_ERROR_CHECK(
        oled_write_command(0x00)
    );

    ESP_ERROR_CHECK(
        oled_write_command(0x7F)
    );

    ESP_ERROR_CHECK(
        oled_write_command(0x22) // Page address
    );

    ESP_ERROR_CHECK(
        oled_write_command(0x00)
    );

    ESP_ERROR_CHECK(
        oled_write_command(0x07)
    );

    ESP_ERROR_CHECK(
        oled_write_data(
            framebuffer,
            sizeof(framebuffer)
        )
    );
}

// ============================================================
// EYE ANIMATION TASK
// ============================================================

static void eye_animation_task(void *arg)
{
    (void)arg;

    int pupil_x = 0;
    int pupil_y = 0;

    while (1) {
        // Look straight ahead
        pupil_x = 0;
        pupil_y = 0;

        draw_eyes(18, pupil_x, pupil_y, false);
        oled_update();

        vTaskDelay(pdMS_TO_TICKS(1800));

        // Look left
        pupil_x = -5;

        draw_eyes(18, pupil_x, pupil_y, false);
        oled_update();

        vTaskDelay(pdMS_TO_TICKS(700));

        // Look right
        pupil_x = 5;

        draw_eyes(18, pupil_x, pupil_y, false);
        oled_update();

        vTaskDelay(pdMS_TO_TICKS(700));

        // Look upward
        pupil_x = 0;
        pupil_y = -4;

        draw_eyes(18, pupil_x, pupil_y, false);
        oled_update();

        vTaskDelay(pdMS_TO_TICKS(700));

        // Look downward
        pupil_y = 4;

        draw_eyes(18, pupil_x, pupil_y, false);
        oled_update();

        vTaskDelay(pdMS_TO_TICKS(700));

        // Blink animation
        draw_eyes(18, 0, 0, true);
        oled_update();

        vTaskDelay(pdMS_TO_TICKS(150));

        // Open eyes
        draw_eyes(18, 0, 0, false);
        oled_update();

        vTaskDelay(pdMS_TO_TICKS(2500));
    }
}

// ============================================================
// LED BLINK TASK
// ============================================================

static void led_blink_task(void *arg)
{
    (void)arg;

    bool led_on = false;

    ESP_ERROR_CHECK(
        gpio_reset_pin(LED_GPIO)
    );

    ESP_ERROR_CHECK(
        gpio_set_direction(
            LED_GPIO,
            GPIO_MODE_OUTPUT
        )
    );

    while (1) {
        led_on = !led_on;

        ESP_ERROR_CHECK(
            gpio_set_level(
                LED_GPIO,
                led_on
            )
        );

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

// ============================================================
// WIFI SCANNER INITIALIZATION
// ============================================================

static void wifi_init_scanner(void)
{
    esp_err_t ret = nvs_flash_init();

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {

        ESP_ERROR_CHECK(
            nvs_flash_erase()
        );

        ret = nvs_flash_init();
    }

    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(
        esp_netif_init()
    );

    ESP_ERROR_CHECK(
        esp_event_loop_create_default()
    );

    esp_netif_t *wifi_station =
        esp_netif_create_default_wifi_sta();

    if (wifi_station == NULL) {
        ESP_LOGE(
            TAG,
            "Failed to create WiFi STA interface"
        );

        abort();
    }

    wifi_init_config_t wifi_cfg =
        WIFI_INIT_CONFIG_DEFAULT();

    ESP_ERROR_CHECK(
        esp_wifi_init(&wifi_cfg)
    );

    ESP_ERROR_CHECK(
        esp_wifi_set_storage(WIFI_STORAGE_RAM)
    );

    ESP_ERROR_CHECK(
        esp_wifi_set_mode(WIFI_MODE_STA)
    );

    ESP_ERROR_CHECK(
        esp_wifi_start()
    );

    ESP_LOGI(TAG, "WiFi scanner initialized");
}

// ============================================================
// WIFI SCAN
// ============================================================

static void scan_wifi_networks(void)
{
    uint16_t network_count = 0;

    wifi_ap_record_t ap_records[MAX_AP_RECORDS];

    memset(
        ap_records,
        0,
        sizeof(ap_records)
    );

    ESP_LOGI(TAG, "Scanning WiFi networks...");

    // Blocking scan: waits until scanning completes.
    esp_err_t ret = esp_wifi_scan_start(
        NULL,
        true
    );

    if (ret != ESP_OK) {
        ESP_LOGE(
            TAG,
            "WiFi scan failed: %s",
            esp_err_to_name(ret)
        );

        return;
    }

    ret = esp_wifi_scan_get_ap_num(
        &network_count
    );

    if (ret != ESP_OK) {
        ESP_LOGE(
            TAG,
            "Failed to get AP count: %s",
            esp_err_to_name(ret)
        );

        return;
    }

    if (network_count > MAX_AP_RECORDS) {
        network_count = MAX_AP_RECORDS;
    }

    if (network_count > 0) {
        ret = esp_wifi_scan_get_ap_records(
            &network_count,
            ap_records
        );

        if (ret != ESP_OK) {
            ESP_LOGE(
                TAG,
                "Failed to get AP records: %s",
                esp_err_to_name(ret)
            );

            return;
        }
    }

    ESP_LOGI(
        TAG,
        "Found %u networks",
        (unsigned int)network_count
    );

    for (uint16_t i = 0;
         i < network_count;
         i++) {

        ESP_LOGI(
            TAG,
            "[%u] SSID=%s | RSSI=%d dBm | "
            "Channel=%u | Auth=%d",
            (unsigned int)i,
            (char *)ap_records[i].ssid,
            ap_records[i].rssi,
            (unsigned int)ap_records[i].primary,
            (int)ap_records[i].authmode
        );
    }
}

// ============================================================
// MAIN APPLICATION
// ============================================================

void app_main(void)
{
    ESP_LOGI(
        TAG,
        "ESP32-C3 Super Mini started"
    );

    // Initialize OLED first.
    oled_init();

    // Display initial eyes.
    draw_eyes(18, 0, 0, false);
    oled_update();

    // Initialize WiFi once.
    wifi_init_scanner();

    // Independent FreeRTOS tasks.
    BaseType_t task_ret;

    task_ret = xTaskCreate(
        led_blink_task,
        "led_blink",
        2048,
        NULL,
        1,
        NULL
    );

    if (task_ret != pdPASS) {
        ESP_LOGE(
            TAG,
            "Failed to create LED task"
        );

        abort();
    }

    task_ret = xTaskCreate(
        eye_animation_task,
        "eye_animation",
        4096,
        NULL,
        2,
        NULL
    );

    if (task_ret != pdPASS) {
        ESP_LOGE(
            TAG,
            "Failed to create eye animation task"
        );

        abort();
    }

    // Main task continuously scans WiFi.
    while (1) {
        scan_wifi_networks();

        vTaskDelay(
            pdMS_TO_TICKS(5000)
        );
    }
}