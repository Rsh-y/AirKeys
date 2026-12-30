#include "wifi_settings_api.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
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

enum { WIFI_PASSWORD_MIN = 8, WIFI_PASSWORD_MAX = 63, WIFI_BODY_MAX = 63 };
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
    char password[WIFI_PASSWORD_MAX + 1] = {0};
    nvs_handle_t nvs;
    esp_err_t err = esp_wifi_get_config(WIFI_IF_AP, &config);
    if (err == ESP_OK) err = nvs_open("airkeys", NVS_READONLY, &nvs);
    if (err == ESP_OK) {
        size_t length = sizeof(password);
        err = nvs_get_str(nvs, "wifi_password", password, &length);
        nvs_close(nvs);
    }
    if (err == ESP_OK) {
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

static bool recover_wifi_password(void)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("airkeys", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return false;
    err = nvs_set_str(nvs, "wifi_password", RECOVERY_PASSWORD);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "pw_changed", 0);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    if (err != ESP_OK) return false;
    if (xTaskCreate(restart_ap_with_saved_password, "airkeys_ap_restart", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Password reset saved but could not schedule AP restart");
        return false;
    }
    ESP_LOGW(TAG, "Five BOOT presses detected; Wi-Fi password reset to the setup password");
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
    bool sampled_pressed = false, stable_pressed = false;
    TickType_t sample_changed = xTaskGetTickCount();
    TickType_t first_press = 0;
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
            }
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

static esp_err_t read_password_body(httpd_req_t *req, char password[WIFI_PASSWORD_MAX + 1])
{
    if (req->content_len < WIFI_PASSWORD_MIN || req->content_len > WIFI_BODY_MAX)
        return ESP_ERR_INVALID_SIZE;
    size_t received = 0;
    while (received < req->content_len) {
        int count = httpd_req_recv(req, password + received, req->content_len - received);
        if (count <= 0) return ESP_FAIL;
        received += (size_t)count;
    }
    password[received] = '\0';
    for (size_t i = 0; i < received; ++i) {
        unsigned char c = (unsigned char)password[i];
        if (c < 0x20 || c > 0x7e) return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

static esp_err_t restore_credentials(const char *previous_password, bool had_changed_flag, uint8_t previous_flag)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("airkeys", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_str(nvs, "wifi_password", previous_password);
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

    char password[WIFI_PASSWORD_MAX + 1] = {0};
    esp_err_t err = read_password_body(req, password);
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(password, sizeof(password));
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Password must be 8-63 printable ASCII characters");
    }

    char previous_password[WIFI_PASSWORD_MAX + 1] = {0};
    uint8_t previous_flag = 0;
    bool had_changed_flag = false;
    nvs_handle_t nvs;
    err = nvs_open("airkeys", NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        size_t previous_length = sizeof(previous_password);
        err = nvs_get_str(nvs, "wifi_password", previous_password, &previous_length);
        if (err == ESP_OK) {
            esp_err_t flag_err = nvs_get_u8(nvs, "pw_changed", &previous_flag);
            had_changed_flag = flag_err == ESP_OK;
            if (flag_err != ESP_OK && flag_err != ESP_ERR_NVS_NOT_FOUND) err = flag_err;
        }
        if (err == ESP_OK) err = nvs_set_str(nvs, "wifi_password", password);
        if (err == ESP_OK) err = nvs_set_u8(nvs, "pw_changed", 1);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    mbedtls_platform_zeroize(password, sizeof(password));
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(previous_password, sizeof(previous_password));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not save password");
    }

    if (xTaskCreate(restart_ap_with_saved_password, "airkeys_ap_restart", 4096, NULL, 5, NULL) != pdPASS) {
        (void)restore_credentials(previous_password, had_changed_flag, previous_flag);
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
