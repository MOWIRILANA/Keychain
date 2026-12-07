#include "../lib/ota_updater.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

static const char *TAG = "OTA_UPDATER";

static void reboot_timer_cb(void *arg)
{
    (void)arg;
    esp_restart();
}

void ota_updater_mark_valid(void)
{
    esp_ota_mark_app_valid_cancel_rollback();
}

const char *ota_updater_running_partition(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    return running != NULL ? running->label : "unknown";
}

esp_err_t ota_updater_begin(
    size_t image_size,
    ota_updater_session_t *session,
    const char **error_msg
)
{
    if (session == NULL) {
        if (error_msg != NULL) {
            *error_msg = "Invalid OTA session";
        }
        return ESP_ERR_INVALID_ARG;
    }

    session->partition = NULL;
    session->handle = 0;
    session->active = false;

    if (image_size == 0) {
        if (error_msg != NULL) {
            *error_msg = "Empty firmware image";
        }
        return ESP_ERR_INVALID_SIZE;
    }

    const esp_partition_t *next_part =
        esp_ota_get_next_update_partition(NULL);
    if (next_part == NULL) {
        if (error_msg != NULL) {
            *error_msg = "No OTA partition available";
        }
        return ESP_ERR_NOT_FOUND;
    }

    if (image_size > next_part->size) {
        if (error_msg != NULL) {
            *error_msg = "Firmware too large for OTA slot";
        }
        return ESP_ERR_INVALID_SIZE;
    }

    esp_err_t err = esp_ota_begin(
        next_part,
        OTA_WITH_SEQUENTIAL_WRITES,
        &session->handle
    );
    if (err != ESP_OK) {
        if (error_msg != NULL) {
            *error_msg = "esp_ota_begin failed";
        }
        return err;
    }

    session->partition = next_part;
    session->active = true;
    ESP_LOGI(TAG, "Starting OTA write to %s (%u bytes)",
             next_part->label, (unsigned int)image_size);
    return ESP_OK;
}

esp_err_t ota_updater_write(
    ota_updater_session_t *session,
    const void *data,
    size_t length
)
{
    if (session == NULL || !session->active || data == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_ota_write(session->handle, data, length);
}

esp_err_t ota_updater_finish(
    ota_updater_session_t *session,
    const char **error_msg
)
{
    if (session == NULL || !session->active) {
        if (error_msg != NULL) {
            *error_msg = "OTA session not active";
        }
        return ESP_ERR_INVALID_STATE;
    }

    session->active = false;
    esp_err_t err = esp_ota_end(session->handle);
    if (err != ESP_OK) {
        if (error_msg != NULL) {
            *error_msg = "Invalid firmware image";
        }
        return err;
    }

    err = esp_ota_set_boot_partition(session->partition);
    if (err != ESP_OK) {
        if (error_msg != NULL) {
            *error_msg = "Failed to set boot partition";
        }
        return err;
    }

    ESP_LOGI(TAG, "OTA complete; next boot partition=%s",
             session->partition->label);
    return ESP_OK;
}

void ota_updater_abort(ota_updater_session_t *session)
{
    if (session != NULL && session->active) {
        esp_ota_abort(session->handle);
        session->active = false;
    }
}

void ota_updater_schedule_reboot(uint32_t delay_ms)
{
    const esp_timer_create_args_t args = {
        .callback = &reboot_timer_cb,
        .name = "ota_reboot",
    };
    esp_timer_handle_t timer = NULL;
    if (esp_timer_create(&args, &timer) == ESP_OK) {
        esp_timer_start_once(timer, (uint64_t)delay_ms * 1000ULL);
    } else {
        esp_restart();
    }
}
