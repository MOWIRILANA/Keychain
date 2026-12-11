#include "../lib/web_server.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "../lib/app_config.h"
#include "../lib/eye.h"
#include "../lib/ota_updater.h"
#include "../lib/wifi_manager.h"
#include "web_ui.h"

#define JSON_BODY_MAX_LEN 512
#define OTA_CHUNK_SIZE 2048
#define MAX_SCAN_RESULTS 15

static const char *TAG = "WEB_SRV";

static httpd_handle_t server_handle;
static web_telemetry_cb_t get_telemetry;
static web_speaker_test_cb_t request_speaker_test;
static web_speaker_stop_cb_t request_speaker_test_stop;

static void json_append_escaped(
    char *dst,
    size_t dst_size,
    size_t *pos,
    const char *src
)
{
    if (dst == NULL || pos == NULL || *pos >= dst_size) {
        return;
    }

    for (size_t i = 0; src != NULL && src[i] != '\0'; i++) {
        char c = src[i];
        const char *esc = NULL;
        if (c == '"') {
            esc = "\\\"";
        } else if (c == '\\') {
            esc = "\\\\";
        } else if ((unsigned char)c < 0x20U) {
            continue;
        }

        if (esc != NULL) {
            if (*pos + 2 >= dst_size) {
                break;
            }
            dst[(*pos)++] = esc[0];
            dst[(*pos)++] = esc[1];
        } else {
            if (*pos + 1 >= dst_size) {
                break;
            }
            dst[(*pos)++] = c;
        }
    }
    dst[*pos] = '\0';
}

static const char *json_find_value(const char *json, const char *key)
{
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);

    const char *cursor = json;
    while ((cursor = strstr(cursor, pattern)) != NULL) {
        cursor += strlen(pattern);
        while (*cursor != '\0' && isspace((unsigned char)*cursor)) {
            cursor++;
        }
        if (*cursor == ':') {
            cursor++;
            while (*cursor != '\0' && isspace((unsigned char)*cursor)) {
                cursor++;
            }
            return cursor;
        }
    }
    return NULL;
}

static bool json_get_int(const char *json, const char *key, int *out)
{
    const char *val = json_find_value(json, key);
    if (val == NULL || (*val != '-' && !isdigit((unsigned char)*val))) {
        return false;
    }
    *out = (int)strtol(val, NULL, 10);
    return true;
}

static bool json_get_bool(const char *json, const char *key, bool *out)
{
    const char *val = json_find_value(json, key);
    if (val == NULL) {
        return false;
    }
    if (strncmp(val, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (strncmp(val, "false", 5) == 0) {
        *out = false;
        return true;
    }
    return false;
}

static bool json_get_string(
    const char *json,
    const char *key,
    char *out,
    size_t out_size
)
{
    const char *val = json_find_value(json, key);
    if (val == NULL || *val != '"' || out_size == 0) {
        return false;
    }
    val++;

    size_t idx = 0;
    while (*val != '\0' && *val != '"') {
        if (*val == '\\' && val[1] != '\0') {
            val++;
        }
        if (idx + 1 < out_size) {
            out[idx++] = *val;
        }
        val++;
    }
    out[idx] = '\0';
    return *val == '"';
}

static esp_err_t read_json_body(httpd_req_t *req, char *buf, size_t buf_size)
{
    if (req->content_len <= 0 || (size_t)req->content_len >= buf_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    int remaining = req->content_len;
    int offset = 0;
    while (remaining > 0) {
        int received = httpd_req_recv(req, buf + offset, remaining);
        if (received <= 0) {
            if (received == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            return ESP_FAIL;
        }
        offset += received;
        remaining -= received;
    }
    buf[offset] = '\0';
    return ESP_OK;
}

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t root_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, web_ui_html, (ssize_t)(sizeof(web_ui_html) - 1));
}

static esp_err_t status_get_handler(httpd_req_t *req)
{
    eye_config_t eye;
    app_config_get_eye(&eye);

    wifi_manager_status_t wifi;
    wifi_manager_get_status(&wifi);

    web_telemetry_t hw = {0};
    if (get_telemetry != NULL) {
        get_telemetry(&hw);
    }

    const char *part_label = ota_updater_running_partition();

    char ap_ssid_esc[APP_WIFI_SSID_MAX_LEN * 2 + 1] = {0};
    char sta_ssid_esc[APP_WIFI_SSID_MAX_LEN * 2 + 1] = {0};
    size_t pos_ap = 0;
    size_t pos_sta = 0;
    json_append_escaped(ap_ssid_esc, sizeof(ap_ssid_esc), &pos_ap, wifi.ap_ssid);
    json_append_escaped(sta_ssid_esc, sizeof(sta_ssid_esc), &pos_sta, wifi.sta_ssid);

    char resp[1024];
    snprintf(
        resp,
        sizeof(resp),
        "{\"eye\":{\"theme\":%d,\"theme_name\":\"%s\",\"speed_pct\":%u,"
        "\"eye_height\":%u,\"auto_blink\":%s,\"invert\":%s},"
        "\"speaker\":{\"volume\":%u},"
        "\"battery\":{\"valid\":%s,\"voltage_mv\":%lu},"
        "\"wifi\":{\"ap_ssid\":\"%s\",\"ap_ip\":\"%s\",\"sta_enabled\":%s,"
        "\"sta_connected\":%s,\"sta_connecting\":%s,\"sta_ssid\":\"%s\","
        "\"sta_ip\":\"%s\",\"rssi\":%d},"
        "\"hw\":{\"touched\":%s,\"imu_ready\":%s,\"ax\":%.2f,\"ay\":%.2f,"
        "\"az\":%.2f,\"gx\":%.1f,\"gy\":%.1f,\"gz\":%.1f,\"temp\":%.1f},"
        "\"sys\":{\"partition\":\"%s\",\"free_heap\":%lu,\"uptime_sec\":%llu}}",
        (int)eye.theme,
        eye_theme_name(eye.theme),
        (unsigned int)eye.speed_pct,
        (unsigned int)eye.eye_height,
        eye.auto_blink ? "true" : "false",
        eye.invert ? "true" : "false",
        (unsigned int)app_config_get_speaker_volume(),
        hw.battery_voltage_valid ? "true" : "false",
        (unsigned long)hw.battery_voltage_mv,
        ap_ssid_esc,
        wifi.ap_ip,
        wifi.sta_enabled ? "true" : "false",
        wifi.sta_connected ? "true" : "false",
        wifi.sta_connecting ? "true" : "false",
        sta_ssid_esc,
        wifi.sta_ip,
        (int)wifi.sta_rssi,
        hw.touched ? "true" : "false",
        hw.imu_ready ? "true" : "false",
        (double)hw.imu.accel_x_g,
        (double)hw.imu.accel_y_g,
        (double)hw.imu.accel_z_g,
        (double)hw.imu.gyro_x_dps,
        (double)hw.imu.gyro_y_dps,
        (double)hw.imu.gyro_z_dps,
        (double)hw.imu.temperature_c,
        part_label,
        (unsigned long)esp_get_free_heap_size(),
        (unsigned long long)(esp_timer_get_time() / 1000000LL)
    );

    return send_json(req, HTTPD_200, resp);
}

static esp_err_t speaker_test_post_handler(httpd_req_t *req)
{
    if (request_speaker_test == NULL) {
        return send_json(
            req,
            "503 Service Unavailable",
            "{\"ok\":false,\"error\":\"Speaker test unavailable\"}"
        );
    }

    uint16_t volume_percent = app_config_get_speaker_volume();
    if (req->content_len > 0) {
        char body[JSON_BODY_MAX_LEN];
        int requested_volume = 0;
        if (read_json_body(req, body, sizeof(body)) != ESP_OK ||
            !json_get_int(body, "volume", &requested_volume) ||
            requested_volume < APP_SPEAKER_VOLUME_MIN ||
            requested_volume > APP_SPEAKER_VOLUME_MAX) {
            return send_json(
                req,
                HTTPD_400,
                "{\"ok\":false,\"error\":\"Volume must be between 50 and 300\"}"
            );
        }

        esp_err_t save_err =
            app_config_set_speaker_volume((uint16_t)requested_volume);
        if (save_err != ESP_OK) {
            ESP_LOGE(
                TAG,
                "Failed to save speaker volume: %s",
                esp_err_to_name(save_err)
            );
            return send_json(
                req,
                HTTPD_500,
                "{\"ok\":false,\"error\":\"Failed to save speaker volume\"}"
            );
        }
        volume_percent = (uint16_t)requested_volume;
    }

    esp_err_t err = request_speaker_test();
    if (err == ESP_ERR_INVALID_STATE) {
        return send_json(
            req,
            "409 Conflict",
            "{\"ok\":false,\"error\":\"Speaker is busy; try again shortly\"}"
        );
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to queue speaker test: %s", esp_err_to_name(err));
        return send_json(
            req,
            HTTPD_500,
            "{\"ok\":false,\"error\":\"Failed to queue speaker test\"}"
        );
    }

    char resp[64];
    snprintf(
        resp,
        sizeof(resp),
        "{\"ok\":true,\"queued\":true,\"volume\":%u}",
        (unsigned int)volume_percent
    );
    return send_json(req, HTTPD_200, resp);
}

static esp_err_t speaker_volume_post_handler(httpd_req_t *req)
{
    char body[JSON_BODY_MAX_LEN];
    int volume_percent = 0;
    if (read_json_body(req, body, sizeof(body)) != ESP_OK ||
        !json_get_int(body, "volume", &volume_percent) ||
        volume_percent < APP_SPEAKER_VOLUME_MIN ||
        volume_percent > APP_SPEAKER_VOLUME_MAX) {
        return send_json(
            req,
            HTTPD_400,
            "{\"ok\":false,\"error\":\"Volume must be between 50 and 300\"}"
        );
    }

    esp_err_t err = app_config_set_speaker_volume((uint16_t)volume_percent);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save speaker volume: %s", esp_err_to_name(err));
        return send_json(
            req,
            HTTPD_500,
            "{\"ok\":false,\"error\":\"Failed to save speaker volume\"}"
        );
    }

    ESP_LOGI(TAG, "Speaker volume saved: %d%%", volume_percent);
    return send_json(req, HTTPD_200, "{\"ok\":true}");
}

static esp_err_t speaker_volume_live_post_handler(httpd_req_t *req)
{
    char body[JSON_BODY_MAX_LEN];
    int volume_percent = 0;
    if (read_json_body(req, body, sizeof(body)) != ESP_OK ||
        !json_get_int(body, "volume", &volume_percent) ||
        volume_percent < APP_SPEAKER_VOLUME_MIN ||
        volume_percent > APP_SPEAKER_VOLUME_MAX) {
        return send_json(
            req,
            HTTPD_400,
            "{\"ok\":false,\"error\":\"Volume must be between 50 and 300\"}"
        );
    }

    esp_err_t err = app_config_set_speaker_volume_runtime((uint16_t)volume_percent);
    if (err != ESP_OK) {
        return send_json(
            req,
            HTTPD_400,
            "{\"ok\":false,\"error\":\"Invalid speaker volume\"}"
        );
    }

    return send_json(req, HTTPD_200, "{\"ok\":true}");
}

static esp_err_t speaker_test_stop_post_handler(httpd_req_t *req)
{
    if (request_speaker_test_stop == NULL) {
        return send_json(
            req,
            "503 Service Unavailable",
            "{\"ok\":false,\"error\":\"Speaker stop unavailable\"}"
        );
    }

    esp_err_t err = request_speaker_test_stop();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to queue speaker stop: %s", esp_err_to_name(err));
        return send_json(
            req,
            HTTPD_500,
            "{\"ok\":false,\"error\":\"Failed to stop speaker test\"}"
        );
    }

    return send_json(req, HTTPD_200, "{\"ok\":true}");
}

static esp_err_t theme_post_handler(httpd_req_t *req)
{
    char body[JSON_BODY_MAX_LEN];
    if (read_json_body(req, body, sizeof(body)) != ESP_OK) {
        return send_json(
            req,
            HTTPD_400,
            "{\"ok\":false,\"error\":\"Invalid body\"}"
        );
    }

    eye_config_t cfg;
    app_config_get_eye(&cfg);

    int int_val = 0;
    if (json_get_int(body, "theme", &int_val)) {
        cfg.theme = (eye_theme_t)int_val;
    } else {
        char name_buf[24];
        eye_theme_t parsed_theme;
        if (json_get_string(body, "theme_name", name_buf, sizeof(name_buf)) &&
            eye_theme_from_name(name_buf, &parsed_theme)) {
            cfg.theme = parsed_theme;
        }
    }

    if (json_get_int(body, "speed_pct", &int_val)) {
        if (int_val < EYE_SPEED_PCT_MIN) {
            int_val = EYE_SPEED_PCT_MIN;
        } else if (int_val > EYE_SPEED_PCT_MAX) {
            int_val = EYE_SPEED_PCT_MAX;
        }
        cfg.speed_pct = (uint8_t)int_val;
    }

    if (json_get_int(body, "eye_height", &int_val)) {
        if (int_val < EYE_HEIGHT_MIN) {
            int_val = EYE_HEIGHT_MIN;
        } else if (int_val > EYE_HEIGHT_MAX) {
            int_val = EYE_HEIGHT_MAX;
        }
        cfg.eye_height = (uint8_t)int_val;
    }

    bool bool_val = false;
    if (json_get_bool(body, "auto_blink", &bool_val)) {
        cfg.auto_blink = bool_val;
    }
    if (json_get_bool(body, "invert", &bool_val)) {
        cfg.invert = bool_val;
    }

    esp_err_t err = app_config_set_eye(&cfg);
    if (err != ESP_OK) {
        return send_json(
            req,
            HTTPD_500,
            "{\"ok\":false,\"error\":\"Failed to save theme\"}"
        );
    }

    return send_json(req, HTTPD_200, "{\"ok\":true}");
}

static esp_err_t wifi_scan_get_handler(httpd_req_t *req)
{
    wifi_ap_record_t records[MAX_SCAN_RESULTS];
    uint16_t count = 0;
    esp_err_t err = wifi_manager_scan(records, MAX_SCAN_RESULTS, &count);
    if (err != ESP_OK) {
        return send_json(
            req,
            HTTPD_500,
            "{\"ok\":false,\"error\":\"WiFi scan failed\"}"
        );
    }

    char resp[2048];
    size_t pos = 0;
    pos += (size_t)snprintf(resp + pos, sizeof(resp) - pos, "{\"networks\":[");

    for (uint16_t i = 0; i < count && pos + 128 < sizeof(resp); i++) {
        if (i > 0) {
            resp[pos++] = ',';
        }
        pos += (size_t)snprintf(resp + pos, sizeof(resp) - pos, "{\"ssid\":\"");
        json_append_escaped(
            resp,
            sizeof(resp),
            &pos,
            (const char *)records[i].ssid
        );
        pos += (size_t)snprintf(
            resp + pos,
            sizeof(resp) - pos,
            "\",\"rssi\":%d,\"auth\":%d}",
            (int)records[i].rssi,
            (int)records[i].authmode
        );
    }

    snprintf(resp + pos, sizeof(resp) - pos, "]}");
    return send_json(req, HTTPD_200, resp);
}

static esp_err_t wifi_config_post_handler(httpd_req_t *req)
{
    char body[JSON_BODY_MAX_LEN];
    if (read_json_body(req, body, sizeof(body)) != ESP_OK) {
        return send_json(
            req,
            HTTPD_400,
            "{\"ok\":false,\"error\":\"Invalid body\"}"
        );
    }

    char ssid[APP_WIFI_SSID_MAX_LEN + 1] = {0};
    char pass[APP_WIFI_PASS_MAX_LEN + 1] = {0};
    bool enabled = true;

    if (!json_get_string(body, "ssid", ssid, sizeof(ssid))) {
        return send_json(
            req,
            HTTPD_400,
            "{\"ok\":false,\"error\":\"Missing ssid\"}"
        );
    }
    json_get_string(body, "password", pass, sizeof(pass));
    json_get_bool(body, "enabled", &enabled);

    esp_err_t err = app_config_set_sta_wifi(ssid, pass, enabled);
    if (err != ESP_OK) {
        return send_json(
            req,
            HTTPD_500,
            "{\"ok\":false,\"error\":\"Failed to save WiFi config\"}"
        );
    }

    err = wifi_manager_apply_sta_config();
    if (err != ESP_OK) {
        return send_json(
            req,
            HTTPD_500,
            "{\"ok\":false,\"error\":\"Failed to apply WiFi config\"}"
        );
    }

    return send_json(req, HTTPD_200, "{\"ok\":true}");
}

static esp_err_t send_ota_error(
    httpd_req_t *req,
    const char *status,
    const char *message
)
{
    char resp[160];
    size_t pos = 0;
    pos += (size_t)snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"");
    json_append_escaped(resp, sizeof(resp), &pos, message);
    snprintf(resp + pos, sizeof(resp) - pos, "\"}");
    return send_json(req, status, resp);
}

static esp_err_t ota_post_handler(httpd_req_t *req)
{
    if (req->content_len <= 0) {
        return send_ota_error(req, HTTPD_400, "Empty firmware image");
    }

    ota_updater_session_t session;
    const char *ota_err = "OTA start failed";
    esp_err_t err = ota_updater_begin(
        (size_t)req->content_len,
        &session,
        &ota_err
    );
    if (err != ESP_OK) {
        const char *status =
            err == ESP_ERR_INVALID_SIZE ? HTTPD_400 : HTTPD_500;
        return send_ota_error(req, status, ota_err);
    }

    char *chunk = malloc(OTA_CHUNK_SIZE);
    if (chunk == NULL) {
        ota_updater_abort(&session);
        return send_ota_error(req, HTTPD_500, "Out of memory");
    }

    int remaining = req->content_len;
    while (remaining > 0) {
        int to_read = MIN(remaining, OTA_CHUNK_SIZE);
        int received = httpd_req_recv(req, chunk, to_read);
        if (received < 0) {
            if (received == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            ota_updater_abort(&session);
            free(chunk);
            return send_ota_error(req, HTTPD_500, "Receive error during OTA");
        }
        if (received == 0) {
            break;
        }

        err = ota_updater_write(&session, chunk, (size_t)received);
        if (err != ESP_OK) {
            ota_updater_abort(&session);
            free(chunk);
            return send_ota_error(req, HTTPD_500, "OTA write failed");
        }
        remaining -= received;
    }

    free(chunk);

    if (remaining != 0) {
        ota_updater_abort(&session);
        return send_ota_error(req, HTTPD_400, "Incomplete upload");
    }

    err = ota_updater_finish(&session, &ota_err);
    if (err != ESP_OK) {
        const char *status =
            err == ESP_ERR_INVALID_STATE ? HTTPD_500 : HTTPD_400;
        return send_ota_error(req, status, ota_err);
    }

    ESP_LOGI(TAG, "OTA update complete via HTTP; scheduling reboot");
    esp_err_t resp_err = send_json(req, HTTPD_200, "{\"ok\":true}");
    ota_updater_schedule_reboot(800);
    return resp_err;
}

esp_err_t web_server_start(
    web_telemetry_cb_t telemetry_cb,
    web_speaker_test_cb_t speaker_test_cb,
    web_speaker_stop_cb_t speaker_stop_cb
)
{
    if (server_handle != NULL) {
        return ESP_OK;
    }

    get_telemetry = telemetry_cb;
    request_speaker_test = speaker_test_cb;
    request_speaker_test_stop = speaker_stop_cb;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 8192;
    config.max_uri_handlers = 10;
    config.recv_wait_timeout = 10;
    config.send_wait_timeout = 10;

    esp_err_t err = httpd_start(&server_handle, &config);
    if (err != ESP_OK) {
        return err;
    }

    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = root_get_handler},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_get_handler},
        {.uri = "/api/speaker/test", .method = HTTP_POST, .handler = speaker_test_post_handler},
        {.uri = "/api/speaker/volume", .method = HTTP_POST, .handler = speaker_volume_post_handler},
        {.uri = "/api/speaker/volume/live", .method = HTTP_POST, .handler = speaker_volume_live_post_handler},
        {.uri = "/api/speaker/stop", .method = HTTP_POST, .handler = speaker_test_stop_post_handler},
        {.uri = "/api/theme", .method = HTTP_POST, .handler = theme_post_handler},
        {.uri = "/api/wifi/scan", .method = HTTP_GET, .handler = wifi_scan_get_handler},
        {.uri = "/api/wifi/config", .method = HTTP_POST, .handler = wifi_config_post_handler},
        {.uri = "/api/ota", .method = HTTP_POST, .handler = ota_post_handler},
    };

    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        err = httpd_register_uri_handler(server_handle, &uris[i]);
        if (err != ESP_OK) {
            httpd_stop(server_handle);
            server_handle = NULL;
            return err;
        }
    }

    ESP_LOGI(TAG, "HTTP server started on port %u", config.server_port);
    return ESP_OK;
}
