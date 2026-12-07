#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"

#include "../lib/app_config.h"
#include "../lib/eye.h"
#include "../lib/imu.h"
#include "../lib/ota_updater.h"
#include "../lib/web_server.h"
#include "../lib/wifi_manager.h"

// ============================================================
// CONFIGURATION
// ESP32-C3 Super Mini
// OLED SSD1306 128x64 I2C
// ============================================================

#define OLED_WIDTH       EYE_DISPLAY_WIDTH
#define OLED_HEIGHT      EYE_DISPLAY_HEIGHT
#define OLED_ADDR        0x3C

#define I2C_SDA_GPIO     GPIO_NUM_4
#define I2C_SCL_GPIO     GPIO_NUM_5
#define I2C_FREQ_HZ      100000

#define LED_GPIO         GPIO_NUM_8
#define TOUCH_GPIO       GPIO_NUM_3
#define TOUCH_DEBOUNCE_SAMPLES 3
#define TOUCH_HOLD_DURATION_MS 800

static const char *TAG = "ESP32_EYE";

// ============================================================
// GLOBAL VARIABLES
// ============================================================

static i2c_master_bus_handle_t i2c_bus;
static i2c_master_dev_handle_t oled_dev;
static uint8_t framebuffer[EYE_FRAMEBUFFER_SIZE];

static SemaphoreHandle_t telemetry_mutex;
static bool imu_ready;
static imu_data_t latest_imu;
static bool touch_active;
static bool info_screen_active;
static TickType_t dizzy_until;

#define IMU_SAMPLE_INTERVAL_MS 50
#define IMU_LOG_INTERVAL_MS 1000
#define IMU_RETRY_INTERVAL_MS 2000
#define DIZZY_REACTION_DURATION_MS 3000
#define IMU_ACCEL_DELTA_THRESHOLD_SQ 0.18f
#define IMU_GYRO_THRESHOLD_SQ 40000.0f
#define IMU_MOTION_SAMPLES_REQUIRED 3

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
// SEND FRAMEBUFFER TO OLED
// ============================================================

static void oled_update(void)
{
    ESP_ERROR_CHECK(oled_write_command(0x21));
    ESP_ERROR_CHECK(oled_write_command(0x00));
    ESP_ERROR_CHECK(oled_write_command(0x7F));
    ESP_ERROR_CHECK(oled_write_command(0x22));
    ESP_ERROR_CHECK(oled_write_command(0x00));
    ESP_ERROR_CHECK(oled_write_command(0x07));
    ESP_ERROR_CHECK(oled_write_data(framebuffer, sizeof(framebuffer)));
}

// ============================================================
// EYE ANIMATION TASK
// ============================================================

static bool eye_config_equal(const eye_config_t *a, const eye_config_t *b)
{
    return a->theme == b->theme &&
           a->speed_pct == b->speed_pct &&
           a->eye_height == b->eye_height &&
           a->auto_blink == b->auto_blink &&
           a->invert == b->invert;
}

static bool dizzy_reaction_active(void);
static bool is_info_screen_active(void);

static void wait_frame_or_config_change(
    uint32_t delay_ms,
    const eye_config_t *last_cfg
)
{
    const uint32_t step_ms = 50;
    uint32_t elapsed = 0;

    while (elapsed < delay_ms) {
        uint32_t slice = delay_ms - elapsed;
        if (slice > step_ms) {
            slice = step_ms;
        }
        vTaskDelay(pdMS_TO_TICKS(slice));
        elapsed += slice;

        eye_config_t current;
        app_config_get_eye(&current);
        if (!eye_config_equal(&current, last_cfg) ||
            dizzy_reaction_active() || is_info_screen_active()) {
            break;
        }
    }
}

static bool is_info_screen_active(void)
{
    xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
    bool active = info_screen_active;
    xSemaphoreGive(telemetry_mutex);
    return active;
}

static bool dizzy_reaction_active(void)
{
    xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
    bool active = (int32_t)(dizzy_until - xTaskGetTickCount()) > 0;
    xSemaphoreGive(telemetry_mutex);
    return active;
}

static void draw_time_and_temperature(const eye_config_t *config)
{
    char time_text[6] = "--:--";
    char temperature_text[20] = "TEMP --.-C";
    time_t now = time(NULL);

    if (now >= (time_t)1704067200) {
        struct tm local_time;
        if (localtime_r(&now, &local_time) != NULL) {
            strftime(time_text, sizeof(time_text), "%H:%M", &local_time);
        }
    }

    xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
    bool temperature_available = imu_ready;
    float temperature_c = latest_imu.temperature_c;
    xSemaphoreGive(telemetry_mutex);
    if (temperature_available) {
        snprintf(
            temperature_text,
            sizeof(temperature_text),
            "TEMP %.1fC",
            (double)temperature_c
        );
    }

    ESP_ERROR_CHECK(eye_draw_info_frame(
        framebuffer,
        sizeof(framebuffer),
        time_text,
        temperature_text,
        config->invert
    ));
}

static void eye_animation_task(void *arg)
{
    (void)arg;

    eye_animation_t animation;
    ESP_ERROR_CHECK(eye_animation_init(&animation));
    size_t dizzy_frame = 0;

    while (1) {
        eye_config_t cfg;
        app_config_get_eye(&cfg);

        if (is_info_screen_active()) {
            draw_time_and_temperature(&cfg);
            oled_update();
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        if (dizzy_reaction_active()) {
            ESP_ERROR_CHECK(eye_draw_dizzy_frame(
                framebuffer,
                sizeof(framebuffer),
                &cfg,
                dizzy_frame++
            ));
            oled_update();
            vTaskDelay(pdMS_TO_TICKS(120));
            continue;
        }

        uint32_t delay_ms = 0;
        ESP_ERROR_CHECK(eye_animation_next_with_config(
            &animation,
            &cfg,
            framebuffer,
            sizeof(framebuffer),
            &delay_ms
        ));
        oled_update();
        wait_frame_or_config_change(delay_ms, &cfg);
    }
}

// ============================================================
// LED BLINK TASK
// ============================================================

static void led_blink_task(void *arg)
{
    (void)arg;

    bool led_on = false;

    ESP_ERROR_CHECK(gpio_reset_pin(LED_GPIO));
    ESP_ERROR_CHECK(gpio_set_direction(LED_GPIO, GPIO_MODE_OUTPUT));

    while (1) {
        led_on = !led_on;
        ESP_ERROR_CHECK(gpio_set_level(LED_GPIO, led_on));
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

static void imu_read_task(void *arg)
{
    (void)arg;

    imu_data_t previous_data = {0};
    bool have_previous_data = false;
    unsigned int motion_samples = 0;
    TickType_t last_log = xTaskGetTickCount();

    while (1) {
        xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
        bool ready = imu_ready;
        xSemaphoreGive(telemetry_mutex);

        if (!ready) {
            esp_err_t init_result = imu_init(i2c_bus);
            if (init_result == ESP_OK) {
                xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
                imu_ready = true;
                xSemaphoreGive(telemetry_mutex);
                have_previous_data = false;
                ESP_LOGI(TAG, "MPU6050 initialized after retry");
            } else {
                ESP_LOGW(
                    TAG,
                    "MPU6050 init retry failed: %s",
                    esp_err_to_name(init_result)
                );
                vTaskDelay(pdMS_TO_TICKS(IMU_RETRY_INTERVAL_MS));
                continue;
            }
        }

        imu_data_t data;
        esp_err_t result = imu_read(&data);
        if (result == ESP_OK) {
            bool moving = false;
            if (have_previous_data) {
                float accel_dx = data.accel_x_g - previous_data.accel_x_g;
                float accel_dy = data.accel_y_g - previous_data.accel_y_g;
                float accel_dz = data.accel_z_g - previous_data.accel_z_g;
                float gyro_x = data.gyro_x_dps;
                float gyro_y = data.gyro_y_dps;
                float gyro_z = data.gyro_z_dps;
                float accel_delta_sq =
                    accel_dx * accel_dx +
                    accel_dy * accel_dy +
                    accel_dz * accel_dz;
                float gyro_speed_sq =
                    gyro_x * gyro_x +
                    gyro_y * gyro_y +
                    gyro_z * gyro_z;
                moving =
                    accel_delta_sq >= IMU_ACCEL_DELTA_THRESHOLD_SQ ||
                    gyro_speed_sq >= IMU_GYRO_THRESHOLD_SQ;
            }
            previous_data = data;
            have_previous_data = true;

            if (moving) {
                motion_samples++;
                if (motion_samples >= IMU_MOTION_SAMPLES_REQUIRED) {
                    xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
                    dizzy_until = xTaskGetTickCount() +
                        pdMS_TO_TICKS(DIZZY_REACTION_DURATION_MS);
                    xSemaphoreGive(telemetry_mutex);
                    motion_samples = 0;
                    ESP_LOGI(TAG, "Strong movement detected; dizzy reaction");
                }
            } else {
                motion_samples = 0;
            }

            xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
            latest_imu = data;
            xSemaphoreGive(telemetry_mutex);

            TickType_t now = xTaskGetTickCount();
            if (now - last_log >= pdMS_TO_TICKS(IMU_LOG_INTERVAL_MS)) {
                ESP_LOGI(
                    "MPU6050",
                    "Accel[g] X=%.2f Y=%.2f Z=%.2f | "
                    "Gyro[dps] X=%.2f Y=%.2f Z=%.2f | Temp=%.2f C",
                    (double)data.accel_x_g,
                    (double)data.accel_y_g,
                    (double)data.accel_z_g,
                    (double)data.gyro_x_dps,
                    (double)data.gyro_y_dps,
                    (double)data.gyro_z_dps,
                    (double)data.temperature_c
                );
                last_log = now;
            }
        } else {
            TickType_t now = xTaskGetTickCount();
            if (now - last_log >= pdMS_TO_TICKS(IMU_LOG_INTERVAL_MS)) {
                ESP_LOGE(
                    "MPU6050",
                    "Failed to read sensor: %s",
                    esp_err_to_name(result)
                );
                last_log = now;
            }
            have_previous_data = false;
            motion_samples = 0;
        }

        vTaskDelay(pdMS_TO_TICKS(IMU_SAMPLE_INTERVAL_MS));
    }
}

static void touch_sensor_init(void)
{
    const gpio_config_t touch_config = {
        .pin_bit_mask = 1ULL << TOUCH_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_ERROR_CHECK(gpio_config(&touch_config));
}

static void touch_sensor_task(void *arg)
{
    (void)arg;

    int stable_state = gpio_get_level(TOUCH_GPIO);
    int candidate_state = stable_state;
    unsigned int consecutive_samples = 0;
    TickType_t press_started = xTaskGetTickCount();
    bool long_press_triggered = false;

    xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
    touch_active = (stable_state != 0);
    xSemaphoreGive(telemetry_mutex);

    ESP_LOGI(
        TAG,
        "Touch sensor ready on GPIO%d; state=%s",
        TOUCH_GPIO,
        stable_state ? "touched" : "released"
    );

    while (1) {
        int current_state = gpio_get_level(TOUCH_GPIO);

        if (current_state != candidate_state) {
            candidate_state = current_state;
            consecutive_samples = 1;
        } else if (consecutive_samples < TOUCH_DEBOUNCE_SAMPLES) {
            consecutive_samples++;
        }

        if (consecutive_samples >= TOUCH_DEBOUNCE_SAMPLES &&
            candidate_state != stable_state) {
            stable_state = candidate_state;

            xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
            touch_active = (stable_state != 0);
            info_screen_active = false;
            xSemaphoreGive(telemetry_mutex);

            ESP_LOGI(
                TAG,
                "Touch %s",
                stable_state ? "detected" : "released"
            );

            if (stable_state != 0) {
                press_started = xTaskGetTickCount();
                long_press_triggered = false;
            } else if (long_press_triggered) {
                ESP_LOGI(TAG, "Released time and temperature screen");
                long_press_triggered = false;
            } else {
                eye_theme_t next_theme;
                if (app_config_cycle_theme(&next_theme) == ESP_OK) {
                    ESP_LOGI(
                        TAG,
                        "Cycled eye theme to %s",
                        eye_theme_name(next_theme)
                    );
                }
            }
        }

        if (stable_state != 0 && !long_press_triggered &&
            xTaskGetTickCount() - press_started >=
                pdMS_TO_TICKS(TOUCH_HOLD_DURATION_MS)) {
            long_press_triggered = true;
            xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
            info_screen_active = true;
            xSemaphoreGive(telemetry_mutex);
            ESP_LOGI(TAG, "Touch held; showing time and temperature");
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void collect_telemetry(web_telemetry_t *out)
{
    if (out == NULL) {
        return;
    }
    xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
    out->imu_ready = imu_ready;
    out->imu = latest_imu;
    out->touched = touch_active;
    xSemaphoreGive(telemetry_mutex);
}

static void time_service_init(void)
{
    if (setenv("TZ", "ICT-7", 1) != 0) {
        ESP_LOGE(TAG, "Failed to set the UTC+7 timezone");
    }
    tzset();

    const esp_sntp_config_t config =
        ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_err_t result = esp_netif_sntp_init(&config);
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "SNTP initialization failed: %s", esp_err_to_name(result));
        return;
    }
    ESP_LOGI(TAG, "SNTP configured; clock will update when internet is available");
}

// ============================================================
// MAIN APPLICATION
// ============================================================

void app_main(void)
{
    ESP_LOGI(TAG, "ESP32-C3 Super Mini started");

    telemetry_mutex = xSemaphoreCreateMutex();
    if (telemetry_mutex == NULL) {
        abort();
    }

    ESP_ERROR_CHECK(app_config_init());

    touch_sensor_init();
    oled_init();

    eye_config_t initial_eye;
    app_config_get_eye(&initial_eye);
    ESP_ERROR_CHECK(eye_draw_themed_frame(
        framebuffer,
        sizeof(framebuffer),
        &initial_eye,
        0,
        0,
        false
    ));
    oled_update();

    esp_err_t imu_result = imu_init(i2c_bus);
    if (imu_result == ESP_OK) {
        xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
        imu_ready = true;
        xSemaphoreGive(telemetry_mutex);
        ESP_LOGI(TAG, "MPU6050 initialized");
    } else {
        ESP_LOGE(
            TAG,
            "MPU6050 initialization failed: %s",
            esp_err_to_name(imu_result)
        );
    }

    ESP_ERROR_CHECK(wifi_manager_init());
    time_service_init();
    ESP_ERROR_CHECK(web_server_start(collect_telemetry));
    ota_updater_mark_valid();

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
        ESP_LOGE(TAG, "Failed to create LED task");
        abort();
    }

    task_ret = xTaskCreate(
        touch_sensor_task,
        "touch_sensor",
        2560,
        NULL,
        1,
        NULL
    );
    if (task_ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create touch sensor task");
        abort();
    }

    task_ret = xTaskCreate(
        imu_read_task,
        "imu_read",
        3072,
        NULL,
        1,
        NULL
    );
    if (task_ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create MPU6050 task");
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
        ESP_LOGE(TAG, "Failed to create eye animation task");
        abort();
    }
}
