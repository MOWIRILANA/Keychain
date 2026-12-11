#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "eye.h"

#define APP_WIFI_SSID_MAX_LEN 32
#define APP_WIFI_PASS_MAX_LEN 64
#define APP_DEFAULT_AP_SSID "Wii-TagV1"
#define APP_DEFAULT_AP_PASSWORD "12345678"
#define APP_SPEAKER_VOLUME_MIN 50
#define APP_SPEAKER_VOLUME_MAX 300
#define APP_SPEAKER_VOLUME_DEFAULT 150

typedef struct {
    char ap_ssid[APP_WIFI_SSID_MAX_LEN + 1];
    char ap_pass[APP_WIFI_PASS_MAX_LEN + 1];
    char sta_ssid[APP_WIFI_SSID_MAX_LEN + 1];
    char sta_pass[APP_WIFI_PASS_MAX_LEN + 1];
    bool sta_enabled;
} wifi_credentials_t;

esp_err_t app_config_init(void);

void app_config_get_eye(eye_config_t *out);
esp_err_t app_config_set_eye(const eye_config_t *in);
esp_err_t app_config_cycle_theme(eye_theme_t *new_theme);

uint16_t app_config_get_speaker_volume(void);
esp_err_t app_config_set_speaker_volume_runtime(uint16_t volume_percent);
esp_err_t app_config_set_speaker_volume(uint16_t volume_percent);

void app_config_get_wifi(wifi_credentials_t *out);
esp_err_t app_config_set_sta_wifi(
    const char *ssid,
    const char *password,
    bool enabled
);

#endif
