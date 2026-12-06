#ifndef OTA_UPDATER_H
#define OTA_UPDATER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_ota_ops.h"

typedef struct {
    const esp_partition_t *partition;
    esp_ota_handle_t handle;
    bool active;
} ota_updater_session_t;

void ota_updater_mark_valid(void);
const char *ota_updater_running_partition(void);

esp_err_t ota_updater_begin(
    size_t image_size,
    ota_updater_session_t *session,
    const char **error_msg
);
esp_err_t ota_updater_write(
    ota_updater_session_t *session,
    const void *data,
    size_t length
);
esp_err_t ota_updater_finish(
    ota_updater_session_t *session,
    const char **error_msg
);
void ota_updater_abort(ota_updater_session_t *session);
void ota_updater_schedule_reboot(uint32_t delay_ms);

#endif
