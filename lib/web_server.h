#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <stdbool.h>

#include "esp_err.h"
#include "imu.h"

typedef struct {
    bool imu_ready;
    imu_data_t imu;
    bool touched;
} web_telemetry_t;

typedef void (*web_telemetry_cb_t)(web_telemetry_t *out);

esp_err_t web_server_start(web_telemetry_cb_t telemetry_cb);

#endif
