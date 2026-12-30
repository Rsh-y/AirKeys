#include "wifi_settings_api.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "macro_engine.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "usb_hid.h"
#include "vault.h"

#ifndef CONFIG_AIRKEYS_BOOT_BUTTON_GPIO
#define CONFIG_AIRKEYS_BOOT_BUTTON_GPIO 0
#endif

enum { WIFI_SSID_MAX = 32, WIFI_PASSWORD_MIN = 8, WIFI_PASSWORD_MAX = 63, WIFI_BODY_MAX = 128 };
static const char *DEFAULT_SSID = "AirKeys";
static const char *RECOVERY_PASSWORD = "airkeys123";
static const char *TAG = "airkeys_wifi_settings";
static bool recovery_started;

static bool same_origin(httpd_req_t *req)
{
    char host[96], origin[112], expected[112];
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK ||
        httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK) return false;
    int length = snprintf(expected, sizeof(expected), "http://%s", host);
    return length > 0 && (size_t)length < sizeof(expected) && strcmp(origin, expected) == 0;
}

static esp_err_t send_json(httpd_req_t *req, const char *body)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

static bool boot_button_held(void)
{
    gpio_config_t button = {
        .pin_bit_mask = 1ULL << CONFIG_AIRKEYS_BOOT_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&button) == ESP_OK && gpio_get_level(CONFIG_AIRKEYS_BOOT_BUTTON_GPIO) == 0;
}

static esp_err_t password_status(httpd_req_t *req)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("airkeys", NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return send_json(req, "{\"passwordChanged\":false}");
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Unavailable");
    uint8_t changed = 0;
    err = nvs_get_u8(nvs, "pw_changed", &changed);
    nvs_close(nvs);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Unavailable");
    return send_json(req, err == ESP_ERR_NVS_NOT_FOUND || changed == 0
        ? "{\"passwordChanged\":false}" : "{\"passwordChanged\":true}");
}

static void restart_ap_with_saved_password(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));

    wifi_config_t config = {0};
    char ssid[WIFI_SSID_MAX + 1] = {0};
    char password[WIFI_PASSWORD_MAX + 1] = {0};
    nvs_handle_t nvs;
    esp_err_t err = esp_wifi_get_config(WIFI_IF_AP, &config);
    if (err == ESP_OK) err = nvs_open("airkeys", NVS_READONLY, &nvs);
    if (err == ESP_OK) {
        size_t slen = sizeof(ssid);
        if (nvs_get_str(nvs, "ssid", ssid, &slen) != ESP_OK || !ssid[0]) {
            memcpy(ssid, DEFAULT_SSID, strlen(DEFAULT_SSID) + 1);
        }
        size_t length = sizeof(password);
        err = nvs_get_str(nvs, "wifi_password", password, &length);
        nvs_close(nvs);
    }
    if (err == ESP_OK) {
        memset(config.ap.ssid, 0, sizeof(config.ap.ssid));
        memcpy(config.ap.ssid, ssid, strlen(ssid));
        config.ap.ssid_len = (uint8_t)strlen(ssid);
        memset(config.ap.password, 0, sizeof(config.ap.password));
        memcpy(config.ap.password, password, strlen(password));
        err = esp_wifi_stop();
        if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &config);
        if (err == ESP_OK) err = esp_wifi_start();
    }
    if (err == ESP_OK) ESP_LOGI(TAG, "Wi-Fi password updated; AP restarted");
    else ESP_LOGE(TAG, "AP restart failed after password update (%s)", esp_err_to_name(err));
    mbedtls_platform_zeroize(password, sizeof(password));
    mbedtls_platform_zeroize(&config, sizeof(config));
    vTaskDelete(NULL);
}

static esp_err_t erase_namespace(const char *name)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(name, NVS_READWRITE, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    err = nvs_erase_all(nvs);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

static esp_err_t perform_factory_reset_nvs(void)
{
    (void)airkeys_macro_cancel();
    airkeys_usb_hid_release_all();
    airkeys_vault_wipe_nvs();

    esp_err_t err = erase_namespace("macro");
    if (err == ESP_OK) err = erase_namespace("pairing");
    if (err == ESP_OK) err = erase_namespace("airkeys");
    if (err == ESP_OK) {
        nvs_handle_t nvs;
        err = nvs_open("airkeys", NVS_READWRITE, &nvs);
        if (err == ESP_OK) {
            err = nvs_set_str(nvs, "ssid", DEFAULT_SSID);
            if (err == ESP_OK) err = nvs_set_str(nvs, "wifi_password", RECOVERY_PASSWORD);
            if (err == ESP_OK) err = nvs_set_u8(nvs, "pw_changed", 0);
            if (err == ESP_OK) err = nvs_commit(nvs);
            nvs_close(nvs);
        }
    }
    return err;
}

static bool recover_wifi_password(void)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("airkeys", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return false;
    err = nvs_set_str(nvs, "ssid", DEFAULT_SSID);
    if (err == ESP_OK) err = nvs_set_str(nvs, "wifi_password", RECOVERY_PASSWORD);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "pw_changed", 0);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    if (err != ESP_OK) return false;
    if (xTaskCreate(restart_ap_with_saved_password, "airkeys_ap_restart", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Password reset saved but could not schedule AP restart");
        return false;
    }
    ESP_LOGW(TAG, "Five BOOT presses detected; Wi-Fi SSID and password reset to defaults");
    return true;
}

static void boot_recovery_task(void *arg)
{
    (void)arg;
    gpio_config_t button = {
        .pin_bit_mask = 1ULL << CONFIG_AIRKEYS_BOOT_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&button) != ESP_OK) {
        ESP_LOGE(TAG, "Could not initialize BOOT button recovery");
        vTaskDelete(NULL);
        return;
    }

    const TickType_t debounce = pdMS_TO_TICKS(35);
    const TickType_t window = pdMS_TO_TICKS(5000);
    const int64_t factory_hold_us = 20000000LL;
    bool sampled_pressed = false, stable_pressed = false;
    TickType_t sample_changed = xTaskGetTickCount();
    TickType_t first_press = 0;
    int64_t press_start_us = 0;
    unsigned presses = 0;
    for (;;) {
        TickType_t now = xTaskGetTickCount();
        bool raw_pressed = gpio_get_level(CONFIG_AIRKEYS_BOOT_BUTTON_GPIO) == 0;
        if (raw_pressed != sampled_pressed) {
            sampled_pressed = raw_pressed;
            sample_changed = now;
        } else if (raw_pressed != stable_pressed && now - sample_changed >= debounce) {
            stable_pressed = raw_pressed;
            if (stable_pressed) {
                press_start_us = esp_timer_get_time();
                if (presses == 0 || now - first_press > window) {
                    first_press = now;
                    presses = 1;
                } else {
                    ++presses;
                }
                if (presses == 5) {
                    (void)recover_wifi_password();
                    presses = 0;
                }
            } else {
                press_start_us = 0;
            }
        }
        if (stable_pressed && press_start_us > 0 &&
            (esp_timer_get_time() - press_start_us) >= factory_hold_us) {
            ESP_LOGW(TAG, "20-second BOOT hold detected; performing full factory reset");
            if (perform_factory_reset_nvs() == ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(200));
                esp_restart();
            }
            press_start_us = 0;
        }
        if (presses && now - first_press > window) presses = 0;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

esp_err_t airkeys_wifi_recovery_start(void)
{
    if (recovery_started) return ESP_OK;
    if (xTaskCreate(boot_recovery_task, "airkeys_boot_recovery", 3072, NULL, 3, NULL) != pdPASS)
        return ESP_ERR_NO_MEM;
    recovery_started = true;
    return ESP_OK;
}

static bool valid_ascii_str(const char *s, size_t min_len, size_t max_len)
{
    size_t len = strlen(s);
    if (len < min_len || len > max_len) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c > 0x7e) return false;
    }
    return true;
}

static esp_err_t read_wifi_credentials_body(httpd_req_t *req, char ssid[WIFI_SSID_MAX + 1], char password[WIFI_PASSWORD_MAX + 1], bool *has_ssid)
{
    *has_ssid = false;
    if (req->content_len < WIFI_PASSWORD_MIN || req->content_len > WIFI_BODY_MAX)
        return ESP_ERR_INVALID_SIZE;
    char body[WIFI_BODY_MAX + 1];
    size_t received = 0;
    while (received < req->content_len) {
        int count = httpd_req_recv(req, body + received, req->content_len - received);
        if (count <= 0) {
            mbedtls_platform_zeroize(body, sizeof(body));
            return ESP_FAIL;
        }
        received += (size_t)count;
    }
    body[received] = '\0';

    if (strncmp(body, "ssid=", 5) == 0 || strstr(body, "\npassword=") != NULL || strncmp(body, "password=", 9) == 0) {
        const char *p = body;
        while (*p) {
            const char *eol = strchr(p, '\n');
            size_t line_len = eol ? (size_t)(eol - p) : strlen(p);
            if (line_len > 5 && strncmp(p, "ssid=", 5) == 0) {
                size_t vlen = line_len - 5;
                if (vlen > WIFI_SSID_MAX) { mbedtls_platform_zeroize(body, sizeof(body)); return ESP_ERR_INVALID_ARG; }
                memcpy(ssid, p + 5, vlen);
                ssid[vlen] = '\0';
                *has_ssid = true;
            } else if (line_len > 9 && strncmp(p, "password=", 9) == 0) {
                size_t vlen = line_len - 9;
                if (vlen > WIFI_PASSWORD_MAX) { mbedtls_platform_zeroize(body, sizeof(body)); return ESP_ERR_INVALID_ARG; }
                memcpy(password, p + 9, vlen);
                password[vlen] = '\0';
            }
            if (!eol) break;
            p = eol + 1;
        }
    } else {
        if (received > WIFI_PASSWORD_MAX) { mbedtls_platform_zeroize(body, sizeof(body)); return ESP_ERR_INVALID_SIZE; }
        memcpy(password, body, received + 1);
    }
    mbedtls_platform_zeroize(body, sizeof(body));

    if (!valid_ascii_str(password, WIFI_PASSWORD_MIN, WIFI_PASSWORD_MAX)) return ESP_ERR_INVALID_ARG;
    if (*has_ssid && !valid_ascii_str(ssid, 1, WIFI_SSID_MAX)) return ESP_ERR_INVALID_ARG;
    return ESP_OK;
}

static esp_err_t restore_credentials(const char *previous_ssid, const char *previous_password, bool had_changed_flag, uint8_t previous_flag)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("airkeys", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_str(nvs, "ssid", previous_ssid);
    if (err == ESP_OK) err = nvs_set_str(nvs, "wifi_password", previous_password);
    if (err == ESP_OK) {
        if (had_changed_flag) err = nvs_set_u8(nvs, "pw_changed", previous_flag);
        else {
            esp_err_t erase_err = nvs_erase_key(nvs, "pw_changed");
            if (erase_err != ESP_OK && erase_err != ESP_ERR_NVS_NOT_FOUND) err = erase_err;
        }
    }
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

static esp_err_t change_password(httpd_req_t *req)
{
    char marker[24];
    if (!same_origin(req) ||
        httpd_req_get_hdr_value_str(req, "X-AirKeys-Request", marker, sizeof(marker)) != ESP_OK ||
        strcmp(marker, "wifi-pass-v1") != 0) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    }
    if (!boot_button_held())
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Hold BOOT while applying the new password");

    char ssid[WIFI_SSID_MAX + 1] = {0};
    char password[WIFI_PASSWORD_MAX + 1] = {0};
    bool has_ssid = false;
    esp_err_t err = read_wifi_credentials_body(req, ssid, password, &has_ssid);
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(password, sizeof(password));
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "SSID (1-32) and password (8-63) must be printable ASCII");
    }

    char previous_ssid[WIFI_SSID_MAX + 1] = {0};
    char previous_password[WIFI_PASSWORD_MAX + 1] = {0};
    uint8_t previous_flag = 0;
    bool had_changed_flag = false;
    nvs_handle_t nvs;
    err = nvs_open("airkeys", NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        size_t slen = sizeof(previous_ssid);
        if (nvs_get_str(nvs, "ssid", previous_ssid, &slen) != ESP_OK || !previous_ssid[0]) {
            memcpy(previous_ssid, DEFAULT_SSID, strlen(DEFAULT_SSID) + 1);
        }
        size_t previous_length = sizeof(previous_password);
        err = nvs_get_str(nvs, "wifi_password", previous_password, &previous_length);
        if (err == ESP_OK) {
            esp_err_t flag_err = nvs_get_u8(nvs, "pw_changed", &previous_flag);
            had_changed_flag = flag_err == ESP_OK;
            if (flag_err != ESP_OK && flag_err != ESP_ERR_NVS_NOT_FOUND) err = flag_err;
        }
        if (err == ESP_OK && has_ssid) err = nvs_set_str(nvs, "ssid", ssid);
        if (err == ESP_OK) err = nvs_set_str(nvs, "wifi_password", password);
        if (err == ESP_OK) err = nvs_set_u8(nvs, "pw_changed", 1);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    mbedtls_platform_zeroize(password, sizeof(password));
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(previous_password, sizeof(previous_password));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not save Wi-Fi settings");
    }

    if (xTaskCreate(restart_ap_with_saved_password, "airkeys_ap_restart", 4096, NULL, 5, NULL) != pdPASS) {
        (void)restore_credentials(previous_ssid, previous_password, had_changed_flag, previous_flag);
        mbedtls_platform_zeroize(previous_password, sizeof(previous_password));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not restart access point");
    }
    mbedtls_platform_zeroize(previous_password, sizeof(previous_password));
    return send_json(req, "{\"saved\":true,\"reconnect\":true}");
}

static void delayed_restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));
    ESP_LOGW(TAG, "Restarting device after factory reset");
    esp_restart();
}

static esp_err_t factory_reset(httpd_req_t *req)
{
    char marker[24];
    if (!same_origin(req) ||
        httpd_req_get_hdr_value_str(req, "X-AirKeys-Request", marker, sizeof(marker)) != ESP_OK ||
        strcmp(marker, "factory-reset-v1") != 0) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    }
    if (!boot_button_held())
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Hold BOOT while confirming factory reset");

    esp_err_t err = perform_factory_reset_nvs();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Factory reset failed (%s)", esp_err_to_name(err));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Factory reset failed");
    }

    if (xTaskCreate(delayed_restart_task, "airkeys_reset", 3072, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Factory reset saved but could not schedule reboot");
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Reset saved; please power-cycle");
    }
    ESP_LOGW(TAG, "Factory reset completed; rebooting to defaults (SSID=%s)", DEFAULT_SSID);
    return send_json(req, "{\"reset\":true,\"ssid\":\"AirKeys\",\"reconnect\":true}");
}

esp_err_t airkeys_wifi_settings_api_register(httpd_handle_t server)
{
    const httpd_uri_t status = {
        .uri = "/api/wifi/password-status", .method = HTTP_GET, .handler = password_status,
    };
    const httpd_uri_t change = {
        .uri = "/api/wifi/password", .method = HTTP_POST, .handler = change_password,
    };
    const httpd_uri_t reset = {
        .uri = "/api/factory-reset", .method = HTTP_POST, .handler = factory_reset,
    };
    esp_err_t err = httpd_register_uri_handler(server, &status);
    if (err == ESP_OK) err = httpd_register_uri_handler(server, &change);
    if (err == ESP_OK) err = httpd_register_uri_handler(server, &reset);
    return err;
}
