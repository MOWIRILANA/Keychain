#include "../lib/app_config.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

#define NVS_NAMESPACE "keychain"
#define NVS_KEY_EYE "eye_cfg"
#define NVS_KEY_WIFI "wifi_cfg"
#define NVS_KEY_SPEAKER_VOLUME "spk_vol"
#define APP_LEGACY_DEFAULT_AP_SSID "Keychain-Setup"

static SemaphoreHandle_t config_mutex;
static eye_config_t current_eye;
static wifi_credentials_t current_wifi;
static uint16_t current_speaker_volume = APP_SPEAKER_VOLUME_DEFAULT;

static void set_default_wifi(wifi_credentials_t *wifi)
{
    memset(wifi, 0, sizeof(*wifi));
    strncpy(wifi->ap_ssid, APP_DEFAULT_AP_SSID, APP_WIFI_SSID_MAX_LEN);
    strncpy(wifi->ap_pass, APP_DEFAULT_AP_PASSWORD, APP_WIFI_PASS_MAX_LEN);
    wifi->sta_enabled = false;
}

static void sanitize_eye_config(eye_config_t *cfg)
{
    if ((int)cfg->theme < 0 || cfg->theme >= EYE_THEME_COUNT) {
        cfg->theme = EYE_THEME_NORMAL;
    }
    if (cfg->speed_pct < EYE_SPEED_PCT_MIN) {
        cfg->speed_pct = EYE_SPEED_PCT_MIN;
    } else if (cfg->speed_pct > EYE_SPEED_PCT_MAX) {
        cfg->speed_pct = EYE_SPEED_PCT_MAX;
    }
    if (cfg->eye_height < EYE_HEIGHT_MIN) {
        cfg->eye_height = EYE_HEIGHT_MIN;
    } else if (cfg->eye_height > EYE_HEIGHT_MAX) {
        cfg->eye_height = EYE_HEIGHT_MAX;
    }
}

static esp_err_t save_blob_to_nvs(
    const char *key,
    const void *data,
    size_t length
)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_blob(handle, key, data, length);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }

    nvs_close(handle);
    return err;
}

static void load_from_nvs(void)
{
    eye_config_default(&current_eye);
    set_default_wifi(&current_wifi);
    current_speaker_volume = APP_SPEAKER_VOLUME_DEFAULT;

    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return;
    }

    eye_config_t loaded_eye;
    size_t eye_len = sizeof(loaded_eye);
    if (nvs_get_blob(handle, NVS_KEY_EYE, &loaded_eye, &eye_len) == ESP_OK &&
        eye_len == sizeof(loaded_eye)) {
        sanitize_eye_config(&loaded_eye);
        current_eye = loaded_eye;
    }

    wifi_credentials_t loaded_wifi;
    size_t wifi_len = sizeof(loaded_wifi);
    if (nvs_get_blob(handle, NVS_KEY_WIFI, &loaded_wifi, &wifi_len) == ESP_OK &&
        wifi_len == sizeof(loaded_wifi)) {
        loaded_wifi.ap_ssid[APP_WIFI_SSID_MAX_LEN] = '\0';
        loaded_wifi.ap_pass[APP_WIFI_PASS_MAX_LEN] = '\0';
        loaded_wifi.sta_ssid[APP_WIFI_SSID_MAX_LEN] = '\0';
        loaded_wifi.sta_pass[APP_WIFI_PASS_MAX_LEN] = '\0';
        if (strlen(loaded_wifi.ap_pass) < 8) {
            strncpy(
                loaded_wifi.ap_pass,
                APP_DEFAULT_AP_PASSWORD,
                APP_WIFI_PASS_MAX_LEN
            );
        }
        if (loaded_wifi.ap_ssid[0] == '\0' ||
            strcmp(loaded_wifi.ap_ssid, APP_LEGACY_DEFAULT_AP_SSID) == 0) {
            strncpy(
                loaded_wifi.ap_ssid,
                APP_DEFAULT_AP_SSID,
                APP_WIFI_SSID_MAX_LEN
            );
        }
        current_wifi = loaded_wifi;
    }

    uint16_t loaded_speaker_volume;
    if (nvs_get_u16(handle, NVS_KEY_SPEAKER_VOLUME, &loaded_speaker_volume) == ESP_OK &&
        loaded_speaker_volume >= APP_SPEAKER_VOLUME_MIN &&
        loaded_speaker_volume <= APP_SPEAKER_VOLUME_MAX) {
        current_speaker_volume = loaded_speaker_volume;
    }

    nvs_close(handle);
}

esp_err_t app_config_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err != ESP_OK) {
            return err;
        }
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        return err;
    }

    if (config_mutex == NULL) {
        config_mutex = xSemaphoreCreateMutex();
        if (config_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    xSemaphoreTake(config_mutex, portMAX_DELAY);
    load_from_nvs();
    xSemaphoreGive(config_mutex);
    return ESP_OK;
}

void app_config_get_eye(eye_config_t *out)
{
    if (out == NULL) {
        return;
    }
    xSemaphoreTake(config_mutex, portMAX_DELAY);
    *out = current_eye;
    xSemaphoreGive(config_mutex);
}

esp_err_t app_config_set_eye(const eye_config_t *in)
{
    if (in == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    eye_config_t next = *in;
    sanitize_eye_config(&next);

    xSemaphoreTake(config_mutex, portMAX_DELAY);
    current_eye = next;
    esp_err_t err = save_blob_to_nvs(NVS_KEY_EYE, &current_eye, sizeof(current_eye));
    xSemaphoreGive(config_mutex);
    return err;
}

esp_err_t app_config_cycle_theme(eye_theme_t *new_theme)
{
    xSemaphoreTake(config_mutex, portMAX_DELAY);
    current_eye.theme = (eye_theme_t)((current_eye.theme + 1) % EYE_THEME_COUNT);
    if (new_theme != NULL) {
        *new_theme = current_eye.theme;
    }
    esp_err_t err = save_blob_to_nvs(NVS_KEY_EYE, &current_eye, sizeof(current_eye));
    xSemaphoreGive(config_mutex);
    return err;
}

uint16_t app_config_get_speaker_volume(void)
{
    xSemaphoreTake(config_mutex, portMAX_DELAY);
    uint16_t volume = current_speaker_volume;
    xSemaphoreGive(config_mutex);
    return volume;
}

esp_err_t app_config_set_speaker_volume_runtime(uint16_t volume_percent)
{
    if (volume_percent < APP_SPEAKER_VOLUME_MIN ||
        volume_percent > APP_SPEAKER_VOLUME_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(config_mutex, portMAX_DELAY);
    current_speaker_volume = volume_percent;
    xSemaphoreGive(config_mutex);
    return ESP_OK;
}

esp_err_t app_config_set_speaker_volume(uint16_t volume_percent)
{
    if (volume_percent < APP_SPEAKER_VOLUME_MIN ||
        volume_percent > APP_SPEAKER_VOLUME_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(config_mutex, portMAX_DELAY);
    current_speaker_volume = volume_percent;

    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_u16(handle, NVS_KEY_SPEAKER_VOLUME, volume_percent);
        if (err == ESP_OK) {
            err = nvs_commit(handle);
        }
        nvs_close(handle);
    }

    xSemaphoreGive(config_mutex);
    return err;
}

void app_config_get_wifi(wifi_credentials_t *out)
{
    if (out == NULL) {
        return;
    }
    xSemaphoreTake(config_mutex, portMAX_DELAY);
    *out = current_wifi;
    xSemaphoreGive(config_mutex);
}

esp_err_t app_config_set_sta_wifi(
    const char *ssid,
    const char *password,
    bool enabled
)
{
    if (ssid == NULL || password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(config_mutex, portMAX_DELAY);
    memset(current_wifi.sta_ssid, 0, sizeof(current_wifi.sta_ssid));
    memset(current_wifi.sta_pass, 0, sizeof(current_wifi.sta_pass));
    strncpy(current_wifi.sta_ssid, ssid, APP_WIFI_SSID_MAX_LEN);
    strncpy(current_wifi.sta_pass, password, APP_WIFI_PASS_MAX_LEN);
    current_wifi.sta_enabled = enabled && (current_wifi.sta_ssid[0] != '\0');

    esp_err_t err = save_blob_to_nvs(
        NVS_KEY_WIFI,
        &current_wifi,
        sizeof(current_wifi)
    );
    xSemaphoreGive(config_mutex);
    return err;
}
