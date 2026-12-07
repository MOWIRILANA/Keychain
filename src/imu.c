#include "../lib/imu.h"

#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#define MPU6050_ADDRESS 0x68
#define MPU6050_ADDRESS_ALT 0x69
#define MPU6050_WHO_AM_I 0x68
#define MPU6050_REG_ACCEL_XOUT_H 0x3B
#define MPU6050_REG_GYRO_CONFIG 0x1B
#define MPU6050_REG_ACCEL_CONFIG 0x1C
#define MPU6050_REG_PWR_MGMT_1 0x6B
#define MPU6050_REG_WHO_AM_I 0x75

static i2c_master_dev_handle_t imu_device;

static esp_err_t read_register(
    i2c_master_dev_handle_t device,
    uint8_t register_address,
    uint8_t *value
)
{
    return i2c_master_transmit_receive(
        device,
        &register_address,
        sizeof(register_address),
        value,
        sizeof(*value),
        100
    );
}

static esp_err_t write_register(
    i2c_master_dev_handle_t device,
    uint8_t register_address,
    uint8_t value
)
{
    const uint8_t data[] = {register_address, value};

    return i2c_master_transmit(
        device,
        data,
        sizeof(data),
        100
    );
}

static void remove_device(i2c_master_dev_handle_t device)
{
    esp_err_t result = i2c_master_bus_rm_device(device);
    if (result != ESP_OK) {
        ESP_LOGE("MPU6050", "Failed to remove I2C device: %s",
                 esp_err_to_name(result));
    }
}

esp_err_t imu_init(i2c_master_bus_handle_t bus)
{
    if (bus == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (imu_device != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const uint8_t addresses[] = {
        MPU6050_ADDRESS,
        MPU6050_ADDRESS_ALT,
    };
    esp_err_t last_result = ESP_ERR_NOT_FOUND;

    for (size_t i = 0; i < sizeof(addresses) / sizeof(addresses[0]); i++) {
        const i2c_device_config_t device_config = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = addresses[i],
            .scl_speed_hz = 100000,
        };

        i2c_master_dev_handle_t device = NULL;
        esp_err_t result = i2c_master_bus_add_device(
            bus,
            &device_config,
            &device
        );
        if (result != ESP_OK) {
            last_result = result;
            continue;
        }

        uint8_t device_id = 0;
        result = read_register(device, MPU6050_REG_WHO_AM_I, &device_id);
        if (result == ESP_OK && device_id != MPU6050_WHO_AM_I) {
            ESP_LOGW(
                "MPU6050",
                "Unexpected WHO_AM_I 0x%02X at I2C address 0x%02X",
                device_id,
                addresses[i]
            );
            result = ESP_ERR_NOT_FOUND;
        }
        if (result == ESP_OK) {
            result = write_register(device, MPU6050_REG_PWR_MGMT_1, 0x00);
        }
        if (result == ESP_OK) {
            result = write_register(device, MPU6050_REG_ACCEL_CONFIG, 0x00);
        }
        if (result == ESP_OK) {
            result = write_register(device, MPU6050_REG_GYRO_CONFIG, 0x00);
        }

        if (result == ESP_OK) {
            imu_device = device;
            ESP_LOGI("MPU6050", "Detected at I2C address 0x%02X", addresses[i]);
            vTaskDelay(pdMS_TO_TICKS(100));
            return ESP_OK;
        }

        remove_device(device);
        last_result = result;
    }

    return last_result;
}

static int16_t combine_bytes(uint8_t high_byte, uint8_t low_byte)
{
    return (int16_t)(((uint16_t)high_byte << 8) | low_byte);
}

esp_err_t imu_read(imu_data_t *data)
{
    if (data == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (imu_device == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const uint8_t register_address = MPU6050_REG_ACCEL_XOUT_H;
    uint8_t registers[14];
    esp_err_t result = i2c_master_transmit_receive(
        imu_device,
        &register_address,
        sizeof(register_address),
        registers,
        sizeof(registers),
        100
    );
    if (result != ESP_OK) {
        return result;
    }

    data->accel_x_raw = combine_bytes(registers[0], registers[1]);
    data->accel_y_raw = combine_bytes(registers[2], registers[3]);
    data->accel_z_raw = combine_bytes(registers[4], registers[5]);
    data->temperature_raw = combine_bytes(registers[6], registers[7]);
    data->gyro_x_raw = combine_bytes(registers[8], registers[9]);
    data->gyro_y_raw = combine_bytes(registers[10], registers[11]);
    data->gyro_z_raw = combine_bytes(registers[12], registers[13]);

    data->accel_x_g = (float)data->accel_x_raw / 16384.0f;
    data->accel_y_g = (float)data->accel_y_raw / 16384.0f;
    data->accel_z_g = (float)data->accel_z_raw / 16384.0f;
    data->temperature_c =
        (float)data->temperature_raw / 340.0f + 36.53f;
    data->gyro_x_dps = (float)data->gyro_x_raw / 131.0f;
    data->gyro_y_dps = (float)data->gyro_y_raw / 131.0f;
    data->gyro_z_dps = (float)data->gyro_z_raw / 131.0f;

    return ESP_OK;
}
