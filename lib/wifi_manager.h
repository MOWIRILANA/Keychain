#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_wifi_types.h"
#include "app_config.h"

#define WIFI_MANAGER_AP_IP_ADDRESS "192.168.77.1"

typedef struct {
    char ap_ssid[APP_WIFI_SSID_MAX_LEN + 1];
    char ap_ip[16];
    bool sta_enabled;
    bool sta_connected;
    bool sta_connecting;
    char sta_ssid[APP_WIFI_SSID_MAX_LEN + 1];
    char sta_ip[16];
    int8_t sta_rssi;
} wifi_manager_status_t;

esp_err_t wifi_manager_init(void);
esp_err_t wifi_manager_apply_sta_config(void);
void wifi_manager_get_status(wifi_manager_status_t *out);
esp_err_t wifi_manager_scan(
    wifi_ap_record_t *records,
    uint16_t max_records,
    uint16_t *out_count
);

#endif
