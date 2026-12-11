#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"

#include "../lib/app_config.h"
#include "../lib/eye.h"
#include "../lib/imu.h"
#include "../lib/ota_updater.h"
#include "../lib/web_server.h"
#include "../lib/wifi_manager.h"
#include "speaker.h"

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
#define BATTERY_ADC_CHANNEL ADC_CHANNEL_1
#define BATTERY_ADC_SAMPLE_COUNT 16
#define BATTERY_ADC_RAW_MAX 4095
#define BATTERY_ADC_NOMINAL_FULL_SCALE_MV 2500
#define BATTERY_DIVIDER_MULTIPLIER 2
#define BATTERY_VOLTAGE_MIN_MV 2000
#define BATTERY_VOLTAGE_MAX_MV 4500
#define BATTERY_LOG_INTERVAL_MS 30000
#define BATTERY_LOW_WARNING_MV 3500
#define BATTERY_CRITICAL_MV 3300
#define BATTERY_WARNING_RESET_HYSTERESIS_MV 150
#define BATTERY_ALERT_REPEAT_MS 300000

static const char *TAG = "ESP32_EYE";

// ============================================================
// GLOBAL VARIABLES
// ============================================================

static i2c_master_bus_handle_t i2c_bus;
static i2c_master_dev_handle_t oled_dev;
static uint8_t framebuffer[EYE_FRAMEBUFFER_SIZE];

typedef enum {
    SPEAKER_COMMAND_START_TEST,
    SPEAKER_COMMAND_STOP_TEST,
    SPEAKER_COMMAND_BATTERY_ALERT,
} speaker_command_type_t;

typedef struct {
    speaker_command_type_t type;
} speaker_command_t;

static SemaphoreHandle_t telemetry_mutex;
static QueueHandle_t speaker_request_queue;
static adc_oneshot_unit_handle_t battery_adc_unit;
static adc_cali_handle_t battery_adc_cali;
static bool battery_adc_ready;
static bool battery_adc_calibrated;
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
static esp_err_t battery_adc_read_mv(uint32_t *battery_voltage_mv);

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

static void draw_info_screen(const eye_config_t *config)
{
    char time_text[9] = "--:--:--";
    char battery_text[16] = "BAT --.--V";
    char uptime_text[24];
    char temperature_text[20] = "TEMP --.-C";
    time_t now = time(NULL);

    if (now >= (time_t)1704067200) {
        struct tm local_time;
        if (localtime_r(&now, &local_time) != NULL) {
            strftime(time_text, sizeof(time_text), "%H:%M:%S", &local_time);
        }
    }

    uint32_t battery_voltage_mv = 0;
    if (battery_adc_read_mv(&battery_voltage_mv) == ESP_OK) {
        snprintf(
            battery_text,
            sizeof(battery_text),
            "BAT %.2fV",
            (double)battery_voltage_mv / 1000.0
        );
    }

    uint64_t uptime_seconds =
        (uint64_t)esp_timer_get_time() / 1000000ULL;
    uint64_t uptime_days = uptime_seconds / 86400ULL;
    unsigned long hours = (unsigned long)((uptime_seconds / 3600ULL) % 24ULL);
    unsigned long minutes = (unsigned long)((uptime_seconds / 60ULL) % 60ULL);
    unsigned long seconds = (unsigned long)(uptime_seconds % 60ULL);
    if (uptime_days > 0) {
        snprintf(
            uptime_text,
            sizeof(uptime_text),
            "UP %luD %02lu:%02lu",
            (unsigned long)uptime_days,
            hours,
            minutes
        );
    } else {
        snprintf(
            uptime_text,
            sizeof(uptime_text),
            "UP %02lu:%02lu:%02lu",
            hours,
            minutes,
            seconds
        );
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
        battery_text,
        uptime_text,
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
            draw_info_screen(&cfg);
            oled_update();
            vTaskDelay(pdMS_TO_TICKS(250));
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
                ESP_LOGI(TAG, "Released clock, battery, and uptime screen");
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
            ESP_LOGI(TAG, "Touch held; showing clock, battery, and uptime");
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static esp_err_t battery_adc_init(void)
{
    const adc_oneshot_unit_init_cfg_t unit_config = {
        .unit_id = ADC_UNIT_1,
    };
    esp_err_t result = adc_oneshot_new_unit(&unit_config, &battery_adc_unit);
    if (result != ESP_OK) {
        return result;
    }

    const adc_oneshot_chan_cfg_t channel_config = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    result = adc_oneshot_config_channel(
        battery_adc_unit,
        BATTERY_ADC_CHANNEL,
        &channel_config
    );
    if (result != ESP_OK) {
        (void)adc_oneshot_del_unit(battery_adc_unit);
        battery_adc_unit = NULL;
        return result;
    }

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    const adc_cali_curve_fitting_config_t cali_config = {
        .unit_id = ADC_UNIT_1,
        .chan = BATTERY_ADC_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    result = adc_cali_create_scheme_curve_fitting(
        &cali_config,
        &battery_adc_cali
    );
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    const adc_cali_line_fitting_config_t cali_config = {
        .unit_id = ADC_UNIT_1,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    result = adc_cali_create_scheme_line_fitting(
        &cali_config,
        &battery_adc_cali
    );
#else
    result = ESP_ERR_NOT_SUPPORTED;
#endif

    battery_adc_calibrated = result == ESP_OK;
    battery_adc_ready = true;
    ESP_LOGI(TAG, "Battery voltage ADC initialized on GPIO1 / ADC1_CH1");
    if (!battery_adc_calibrated) {
        ESP_LOGW(
            TAG,
            "ADC calibration unavailable; using nominal scale: %s",
            esp_err_to_name(result)
        );
    }
    return ESP_OK;
}

static esp_err_t battery_adc_read_mv(uint32_t *battery_voltage_mv)
{
    if (battery_voltage_mv == NULL || !battery_adc_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    int raw_total = 0;
    for (size_t i = 0; i < BATTERY_ADC_SAMPLE_COUNT; i++) {
        int raw = 0;
        esp_err_t result = adc_oneshot_read(
            battery_adc_unit,
            BATTERY_ADC_CHANNEL,
            &raw
        );
        if (result != ESP_OK) {
            return result;
        }
        raw_total += raw;
    }

    int averaged_raw =
        (raw_total + (int)(BATTERY_ADC_SAMPLE_COUNT / 2)) /
        (int)BATTERY_ADC_SAMPLE_COUNT;
    int adc_voltage_mv = 0;
    esp_err_t result;
    if (battery_adc_calibrated) {
        result = adc_cali_raw_to_voltage(
            battery_adc_cali,
            averaged_raw,
            &adc_voltage_mv
        );
        if (result != ESP_OK) {
            return result;
        }
    } else {
        adc_voltage_mv =
            (averaged_raw * BATTERY_ADC_NOMINAL_FULL_SCALE_MV +
             BATTERY_ADC_RAW_MAX / 2) /
            BATTERY_ADC_RAW_MAX;
    }

    uint32_t measured_battery_mv =
        (uint32_t)adc_voltage_mv * BATTERY_DIVIDER_MULTIPLIER;
    if (measured_battery_mv < BATTERY_VOLTAGE_MIN_MV ||
        measured_battery_mv > BATTERY_VOLTAGE_MAX_MV) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    *battery_voltage_mv = measured_battery_mv;
    return ESP_OK;
}

static esp_err_t request_battery_alert(void)
{
    const speaker_command_t request = {
        .type = SPEAKER_COMMAND_BATTERY_ALERT,
    };
    if (speaker_request_queue == NULL ||
        xQueueSend(speaker_request_queue, &request, 0) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

static void battery_monitor_task(void *arg)
{
    (void)arg;

    bool low_warning_logged = false;
    bool critical_warning_logged = false;
    bool alert_queued = false;
    TickType_t last_alert_tick = 0;
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        uint32_t battery_voltage_mv = 0;
        esp_err_t result = battery_adc_read_mv(&battery_voltage_mv);
        uint64_t uptime_seconds =
            (uint64_t)esp_timer_get_time() / 1000000ULL;

        if (result == ESP_OK) {
            ESP_LOGI(
                TAG,
                "BATTERY_LOG,uptime_s=%llu,voltage_mv=%lu",
                (unsigned long long)uptime_seconds,
                (unsigned long)battery_voltage_mv
            );

            if (battery_voltage_mv <= BATTERY_CRITICAL_MV) {
                if (!critical_warning_logged) {
                    ESP_LOGE(
                        TAG,
                        "BATTERY_CRITICAL,uptime_s=%llu,voltage_mv=%lu,threshold_mv=%u",
                        (unsigned long long)uptime_seconds,
                        (unsigned long)battery_voltage_mv,
                        BATTERY_CRITICAL_MV
                    );
                    critical_warning_logged = true;
                }
                low_warning_logged = true;
                TickType_t now = xTaskGetTickCount();
                if (!alert_queued ||
                    now - last_alert_tick >=
                        pdMS_TO_TICKS(BATTERY_ALERT_REPEAT_MS)) {
                    esp_err_t alert_result = request_battery_alert();
                    if (alert_result == ESP_OK) {
                        alert_queued = true;
                        last_alert_tick = now;
                        ESP_LOGW(
                            TAG,
                            "BATTERY_ALERT_QUEUED,uptime_s=%llu,voltage_mv=%lu",
                            (unsigned long long)uptime_seconds,
                            (unsigned long)battery_voltage_mv
                        );
                    } else {
                        ESP_LOGE(
                            TAG,
                            "Failed to queue battery alert: %s",
                            esp_err_to_name(alert_result)
                        );
                    }
                }
            } else if (battery_voltage_mv <= BATTERY_LOW_WARNING_MV) {
                if (!low_warning_logged) {
                    ESP_LOGW(
                        TAG,
                        "BATTERY_LOW,uptime_s=%llu,voltage_mv=%lu,threshold_mv=%u",
                        (unsigned long long)uptime_seconds,
                        (unsigned long)battery_voltage_mv,
                        BATTERY_LOW_WARNING_MV
                    );
                    low_warning_logged = true;
                }
            } else if (battery_voltage_mv >=
                       BATTERY_LOW_WARNING_MV +
                           BATTERY_WARNING_RESET_HYSTERESIS_MV) {
                low_warning_logged = false;
                critical_warning_logged = false;
                alert_queued = false;
            }
        } else {
            ESP_LOGW(
                TAG,
                "BATTERY_LOG,uptime_s=%llu,read_error=%s",
                (unsigned long long)uptime_seconds,
                esp_err_to_name(result)
            );
        }

        vTaskDelayUntil(
            &last_wake,
            pdMS_TO_TICKS(BATTERY_LOG_INTERVAL_MS)
        );
    }
}

static void collect_telemetry(web_telemetry_t *out)
{
    if (out == NULL) {
        return;
    }

    uint32_t battery_voltage_mv = 0;
    esp_err_t battery_result = battery_adc_read_mv(&battery_voltage_mv);
    if (battery_result != ESP_OK &&
        battery_result != ESP_ERR_INVALID_RESPONSE &&
        battery_result != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "Battery ADC read failed: %s", esp_err_to_name(battery_result));
    }

    xSemaphoreTake(telemetry_mutex, portMAX_DELAY);
    out->imu_ready = imu_ready;
    out->imu = latest_imu;
    out->touched = touch_active;
    out->battery_voltage_valid = battery_result == ESP_OK;
    out->battery_voltage_mv = battery_voltage_mv;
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

static esp_err_t request_speaker_test(void)
{
    const speaker_command_t request = {
        .type = SPEAKER_COMMAND_START_TEST,
    };
    if (speaker_request_queue == NULL ||
        xQueueSend(speaker_request_queue, &request, 0) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

static esp_err_t request_speaker_test_stop(void)
{
    const speaker_command_t request = {
        .type = SPEAKER_COMMAND_STOP_TEST,
    };
    if (speaker_request_queue == NULL ||
        xQueueSend(speaker_request_queue, &request, 0) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

static esp_err_t speaker_play_battery_alert(void)
{
    uint16_t speaker_volume = app_config_get_speaker_volume();
    if (speaker_volume > 90) {
        speaker_volume = 90;
    }

    speaker_test_tone_t tone = {0};
    esp_err_t result = speaker_test_tone_start(&tone);
    if (result != ESP_OK) {
        return result;
    }

    ESP_LOGW(
        TAG,
        "Battery critical alert beep started at %u%%",
        (unsigned int)speaker_volume
    );
    for (size_t beep = 0; beep < 3 && result == ESP_OK; beep++) {
        for (size_t frame = 0; frame < 19 && result == ESP_OK; frame++) {
            result = speaker_test_tone_write(&tone, speaker_volume);
        }
        for (size_t frame = 0; frame < 19 && result == ESP_OK; frame++) {
            result = speaker_test_tone_write(&tone, 0);
        }
    }

    esp_err_t stop_result = speaker_test_tone_stop(&tone);
    return result == ESP_OK ? stop_result : result;
}

static void speaker_task(void *arg)
{
    (void)arg;

    uint16_t speaker_volume = app_config_get_speaker_volume();
    esp_err_t result = speaker_play_welcome(speaker_volume);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Welcome audio playback failed: %s", esp_err_to_name(result));
    }

    speaker_test_tone_t tone = {0};
    bool test_active = false;
    TickType_t test_started = 0;
    speaker_command_t request;
    while (1) {
        if (!test_active) {
            if (xQueueReceive(
                    speaker_request_queue,
                    &request,
                    portMAX_DELAY
                ) == pdTRUE) {
                if (request.type == SPEAKER_COMMAND_START_TEST) {
                    speaker_volume = app_config_get_speaker_volume();
                    result = speaker_test_tone_start(&tone);
                    if (result != ESP_OK) {
                        ESP_LOGE(
                            TAG,
                            "Speaker test tone start failed: %s",
                            esp_err_to_name(result)
                        );
                    } else {
                        test_active = true;
                        test_started = xTaskGetTickCount();
                        ESP_LOGI(
                            TAG,
                            "Speaker test beep started at %u%% volume",
                            (unsigned int)speaker_volume
                        );
                    }
                } else if (request.type == SPEAKER_COMMAND_BATTERY_ALERT) {
                    result = speaker_play_battery_alert();
                    if (result != ESP_OK) {
                        ESP_LOGE(
                            TAG,
                            "Battery critical alert failed: %s",
                            esp_err_to_name(result)
                        );
                    }
                }
            }
            continue;
        }

        speaker_volume = app_config_get_speaker_volume();
        result = speaker_test_tone_write(&tone, speaker_volume);
        if (result != ESP_OK) {
            ESP_LOGE(TAG, "Speaker test tone write failed: %s", esp_err_to_name(result));
            (void)speaker_test_tone_stop(&tone);
            test_active = false;
            continue;
        }

        if (xTaskGetTickCount() - test_started >= pdMS_TO_TICKS(30000)) {
            result = speaker_test_tone_stop(&tone);
            test_active = false;
            ESP_LOGI(TAG, "Speaker test beep stopped after 30 seconds");
            if (result != ESP_OK) {
                ESP_LOGE(TAG, "Speaker test tone stop failed: %s", esp_err_to_name(result));
            }
            continue;
        }

        if (xQueueReceive(speaker_request_queue, &request, 0) == pdTRUE) {
            if (request.type == SPEAKER_COMMAND_STOP_TEST) {
                result = speaker_test_tone_stop(&tone);
                test_active = false;
                ESP_LOGI(TAG, "Speaker test beep stopped");
                if (result != ESP_OK) {
                    ESP_LOGE(TAG, "Speaker test tone stop failed: %s", esp_err_to_name(result));
                }
            } else if (request.type == SPEAKER_COMMAND_BATTERY_ALERT) {
                result = speaker_test_tone_stop(&tone);
                test_active = false;
                if (result != ESP_OK) {
                    ESP_LOGE(
                        TAG,
                        "Speaker test tone stop failed before battery alert: %s",
                        esp_err_to_name(result)
                    );
                }
                result = speaker_play_battery_alert();
                if (result != ESP_OK) {
                    ESP_LOGE(
                        TAG,
                        "Battery critical alert failed: %s",
                        esp_err_to_name(result)
                    );
                }
            }
        }
    }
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
    esp_err_t battery_adc_result = battery_adc_init();
    if (battery_adc_result != ESP_OK) {
        ESP_LOGE(
            TAG,
            "Battery voltage sensing unavailable: %s",
            esp_err_to_name(battery_adc_result)
        );
    }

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
    speaker_request_queue = xQueueCreate(4, sizeof(speaker_command_t));
    if (speaker_request_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create speaker request queue");
        abort();
    }
    ESP_ERROR_CHECK(web_server_start(
        collect_telemetry,
        request_speaker_test,
        request_speaker_test_stop
    ));
    ota_updater_mark_valid();

    BaseType_t task_ret;

    if (battery_adc_ready) {
        task_ret = xTaskCreate(
            battery_monitor_task,
            "battery_monitor",
            2048,
            NULL,
            1,
            NULL
        );
        if (task_ret != pdPASS) {
            ESP_LOGE(TAG, "Failed to create battery monitor task");
            abort();
        }
    }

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

    task_ret = xTaskCreate(
        speaker_task,
        "speaker",
        4096,
        NULL,
        1,
        NULL
    );
    if (task_ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create speaker task");
        abort();
    }
}
