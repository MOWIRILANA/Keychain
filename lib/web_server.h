#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "imu.h"

typedef struct {
    bool imu_ready;
    imu_data_t imu;
    bool touched;
    bool battery_voltage_valid;
    uint32_t battery_voltage_mv;
} web_telemetry_t;

typedef void (*web_telemetry_cb_t)(web_telemetry_t *out);
typedef esp_err_t (*web_speaker_test_cb_t)(void);
typedef esp_err_t (*web_speaker_stop_cb_t)(void);

esp_err_t web_server_start(
    web_telemetry_cb_t telemetry_cb,
    web_speaker_test_cb_t speaker_test_cb,
    web_speaker_stop_cb_t speaker_stop_cb
);

#endif
