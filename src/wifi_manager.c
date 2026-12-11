#include "../lib/wifi_manager.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "lwip/inet.h"

#define WIFI_MAX_RETRY 5

static const char *TAG = "WIFI_MGR";

static SemaphoreHandle_t wifi_mutex;
static esp_netif_t *ap_netif;
static esp_netif_t *sta_netif;

static bool sta_connected;
static bool sta_connecting;
static bool scan_in_progress;
static uint8_t retry_count;
static char sta_ip_str[16];

static esp_err_t configure_ap_ip(void)
{
    esp_err_t err = esp_netif_dhcps_stop(ap_netif);
    if (err != ESP_OK) {
        return err;
    }

    esp_netif_ip_info_t ip_info = {0};
    IP4_ADDR(&ip_info.ip, 192, 168, 77, 1);
    IP4_ADDR(&ip_info.gw, 192, 168, 77, 1);
    IP4_ADDR(&ip_info.netmask, 255, 255, 255, 0);

    err = esp_netif_set_ip_info(ap_netif, &ip_info);
    if (err != ESP_OK) {
        return err;
    }

    return esp_netif_dhcps_start(ap_netif);
}

static void format_ip(esp_ip4_addr_t ip, char *buf, size_t len)
{
    snprintf(buf, len, IPSTR, IP2STR(&ip));
}

static void wifi_event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data
)
{
    (void)arg;

    if (event_base == WIFI_EVENT) {
        switch (event_id) {
        case WIFI_EVENT_STA_START: {
            wifi_credentials_t creds;
            app_config_get_wifi(&creds);
            if (creds.sta_enabled && creds.sta_ssid[0] != '\0') {
                xSemaphoreTake(wifi_mutex, portMAX_DELAY);
                sta_connecting = true;
                retry_count = 0;
                xSemaphoreGive(wifi_mutex);
                esp_wifi_connect();
            }
            break;
        }
        case WIFI_EVENT_STA_DISCONNECTED: {
            xSemaphoreTake(wifi_mutex, portMAX_DELAY);
            sta_connected = false;
            sta_ip_str[0] = '\0';
            bool should_retry = !scan_in_progress && (retry_count < WIFI_MAX_RETRY);
            if (should_retry) {
                retry_count++;
                sta_connecting = true;
            } else {
                sta_connecting = false;
            }
            xSemaphoreGive(wifi_mutex);

            wifi_credentials_t creds;
            app_config_get_wifi(&creds);
            if (should_retry && creds.sta_enabled && creds.sta_ssid[0] != '\0') {
                ESP_LOGI(TAG, "Retrying STA connection (%u/%u)",
                         retry_count, WIFI_MAX_RETRY);
                esp_wifi_connect();
            }
            break;
        }
        case WIFI_EVENT_AP_STACONNECTED:
            ESP_LOGI(TAG, "Client connected to SoftAP");
            break;
        case WIFI_EVENT_AP_STADISCONNECTED:
            ESP_LOGI(TAG, "Client disconnected from SoftAP");
            break;
        default:
            break;
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        xSemaphoreTake(wifi_mutex, portMAX_DELAY);
        sta_connected = true;
        sta_connecting = false;
        retry_count = 0;
        format_ip(event->ip_info.ip, sta_ip_str, sizeof(sta_ip_str));
        xSemaphoreGive(wifi_mutex);
        ESP_LOGI(TAG, "STA connected, IP=%s", sta_ip_str);
    }
}

static esp_err_t configure_ap_and_sta(const wifi_credentials_t *creds)
{
    wifi_config_t ap_config = {0};
    strncpy((char *)ap_config.ap.ssid, creds->ap_ssid, sizeof(ap_config.ap.ssid));
    ap_config.ap.ssid_len = (uint8_t)strlen(creds->ap_ssid);
    ap_config.ap.channel = 1;
    ap_config.ap.max_connection = 4;
    const char *ap_password = strlen(creds->ap_pass) >= 8
        ? creds->ap_pass
        : APP_DEFAULT_AP_PASSWORD;
    strncpy(
        (char *)ap_config.ap.password,
        ap_password,
        sizeof(ap_config.ap.password)
    );
    ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;

    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &ap_config);
    if (err != ESP_OK) {
        return err;
    }

    wifi_config_t sta_config = {0};
    if (creds->sta_enabled && creds->sta_ssid[0] != '\0') {
        strncpy(
            (char *)sta_config.sta.ssid,
            creds->sta_ssid,
            sizeof(sta_config.sta.ssid)
        );
        strncpy(
            (char *)sta_config.sta.password,
            creds->sta_pass,
            sizeof(sta_config.sta.password)
        );
        sta_config.sta.threshold.authmode =
            creds->sta_pass[0] != '\0' ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    }
    return esp_wifi_set_config(WIFI_IF_STA, &sta_config);
}

esp_err_t wifi_manager_init(void)
{
    if (wifi_mutex == NULL) {
        wifi_mutex = xSemaphoreCreateMutex();
        if (wifi_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    ap_netif = esp_netif_create_default_wifi_ap();
    sta_netif = esp_netif_create_default_wifi_sta();
    if (ap_netif == NULL || sta_netif == NULL) {
        return ESP_FAIL;
    }

    err = configure_ap_ip();
    if (err != ESP_OK) {
        return err;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        return err;
    }

    err = esp_event_handler_instance_register(
        WIFI_EVENT,
        ESP_EVENT_ANY_ID,
        &wifi_event_handler,
        NULL,
        NULL
    );
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_instance_register(
        IP_EVENT,
        IP_EVENT_STA_GOT_IP,
        &wifi_event_handler,
        NULL,
        NULL
    );
    if (err != ESP_OK) {
        return err;
    }

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        return err;
    }

    wifi_credentials_t creds;
    app_config_get_wifi(&creds);
    err = configure_ap_and_sta(&creds);
    if (err != ESP_OK) {
        return err;
    }

    err = esp_wifi_start();
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(
        TAG,
        "SoftAP ready: SSID=%s, security=WPA2-PSK, IP=%s",
        creds.ap_ssid,
        WIFI_MANAGER_AP_IP_ADDRESS
    );
    return ESP_OK;
}

esp_err_t wifi_manager_apply_sta_config(void)
{
    wifi_credentials_t creds;
    app_config_get_wifi(&creds);

    xSemaphoreTake(wifi_mutex, portMAX_DELAY);
    sta_connected = false;
    sta_ip_str[0] = '\0';
    retry_count = 0;
    sta_connecting = creds.sta_enabled && (creds.sta_ssid[0] != '\0');
    xSemaphoreGive(wifi_mutex);

    esp_wifi_disconnect();

    wifi_config_t sta_config = {0};
    if (creds.sta_enabled && creds.sta_ssid[0] != '\0') {
        strncpy(
            (char *)sta_config.sta.ssid,
            creds.sta_ssid,
            sizeof(sta_config.sta.ssid)
        );
        strncpy(
            (char *)sta_config.sta.password,
            creds.sta_pass,
            sizeof(sta_config.sta.password)
        );
        sta_config.sta.threshold.authmode =
            creds.sta_pass[0] != '\0' ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    }

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta_config);
    if (err != ESP_OK) {
        return err;
    }

    if (creds.sta_enabled && creds.sta_ssid[0] != '\0') {
        return esp_wifi_connect();
    }
    return ESP_OK;
}

void wifi_manager_get_status(wifi_manager_status_t *out)
{
    if (out == NULL) {
        return;
    }

    memset(out, 0, sizeof(*out));
    wifi_credentials_t creds;
    app_config_get_wifi(&creds);

    strncpy(out->ap_ssid, creds.ap_ssid, APP_WIFI_SSID_MAX_LEN);
    strncpy(out->sta_ssid, creds.sta_ssid, APP_WIFI_SSID_MAX_LEN);
    out->sta_enabled = creds.sta_enabled;

    esp_netif_ip_info_t ap_info;
    if (ap_netif != NULL && esp_netif_get_ip_info(ap_netif, &ap_info) == ESP_OK) {
        format_ip(ap_info.ip, out->ap_ip, sizeof(out->ap_ip));
    } else {
        strncpy(
            out->ap_ip,
            WIFI_MANAGER_AP_IP_ADDRESS,
            sizeof(out->ap_ip) - 1
        );
    }

    xSemaphoreTake(wifi_mutex, portMAX_DELAY);
    out->sta_connected = sta_connected;
    out->sta_connecting = sta_connecting;
    strncpy(out->sta_ip, sta_ip_str, sizeof(out->sta_ip) - 1);
    xSemaphoreGive(wifi_mutex);

    if (out->sta_connected) {
        wifi_ap_record_t ap_rec;
        if (esp_wifi_sta_get_ap_info(&ap_rec) == ESP_OK) {
            out->sta_rssi = ap_rec.rssi;
        }
    }
}

esp_err_t wifi_manager_scan(
    wifi_ap_record_t *records,
    uint16_t max_records,
    uint16_t *out_count
)
{
    if (records == NULL || out_count == NULL || max_records == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(wifi_mutex, portMAX_DELAY);
    scan_in_progress = true;
    xSemaphoreGive(wifi_mutex);

    esp_err_t err = esp_wifi_scan_start(NULL, true);

    xSemaphoreTake(wifi_mutex, portMAX_DELAY);
    scan_in_progress = false;
    xSemaphoreGive(wifi_mutex);

    if (err != ESP_OK) {
        return err;
    }

    uint16_t ap_num = 0;
    err = esp_wifi_scan_get_ap_num(&ap_num);
    if (err != ESP_OK) {
        return err;
    }

    if (ap_num > max_records) {
        ap_num = max_records;
    }
    if (ap_num > 0) {
        err = esp_wifi_scan_get_ap_records(&ap_num, records);
        if (err != ESP_OK) {
            return err;
        }
    }

    *out_count = ap_num;
    return ESP_OK;
}
