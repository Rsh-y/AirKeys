#include "thermal_monitor.h"

#include <math.h>
#include "driver/temperature_sensor.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"
#include "macro_engine.h"
#include "usb_hid.h"
#include "vault.h"

enum {
    THERMAL_SAMPLE_INTERVAL_MS = 2000,
    THERMAL_CRITICAL_STREAK = 3,
};

static const char *TAG = "airkeys_thermal";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static airkeys_thermal_status_t s_status = {
    .available = false,
    .temp_c = 0.0f,
    .peak_c = 0.0f,
    .warn_c = AIRKEYS_THERMAL_WARN_C,
    .shutdown_c = AIRKEYS_THERMAL_CRITICAL_C,
    .hot_streak = 0,
};
static bool s_started;

static void emergency_shutdown(float temp_c, unsigned streak)
{
    ESP_LOGE(TAG,
             "CRITICAL temperature %.1f C (>= %.0f C for %u consecutive readings). Shutting down to protect ESP32-S3.",
             (double)temp_c, (double)AIRKEYS_THERMAL_CRITICAL_C, streak);
    (void)airkeys_macro_cancel();
    airkeys_usb_hid_release_all();
    airkeys_vault_lock();
    (void)esp_wifi_stop();
    vTaskDelay(pdMS_TO_TICKS(250));
    (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    esp_deep_sleep_start();
}

static void thermal_task(void *arg)
{
    temperature_sensor_handle_t sensor = (temperature_sensor_handle_t)arg;
    unsigned hot_streak = 0;

    for (;;) {
        float celsius = 0.0f;
        esp_err_t err = temperature_sensor_get_celsius(sensor, &celsius);
        if (err == ESP_OK && isfinite(celsius) && celsius > -40.0f && celsius < 130.0f) {
            if (celsius >= AIRKEYS_THERMAL_CRITICAL_C) {
                hot_streak++;
                ESP_LOGW(TAG, "Die temp %.1f C at/above critical threshold %.0f C (%u/%d)",
                         (double)celsius, (double)AIRKEYS_THERMAL_CRITICAL_C,
                         hot_streak, THERMAL_CRITICAL_STREAK);
            } else {
                hot_streak = 0;
            }

            portENTER_CRITICAL(&s_lock);
            s_status.available = true;
            s_status.temp_c = celsius;
            if (celsius > s_status.peak_c) s_status.peak_c = celsius;
            s_status.hot_streak = hot_streak;
            portEXIT_CRITICAL(&s_lock);

            if (hot_streak >= THERMAL_CRITICAL_STREAK) {
                emergency_shutdown(celsius, hot_streak);
            }
        } else {
            ESP_LOGW(TAG, "Temperature read failed (%s)", esp_err_to_name(err));
        }
        vTaskDelay(pdMS_TO_TICKS(THERMAL_SAMPLE_INTERVAL_MS));
    }
}

esp_err_t airkeys_thermal_start(void)
{
    if (s_started) return ESP_OK;

    // ESP32-S3 hardware calibration range 20..100 C (+/- 2 C) covers normal
    // continuous Wi-Fi operation and reaches past the 95 C shutdown threshold.
    temperature_sensor_handle_t sensor = NULL;
    temperature_sensor_config_t config = TEMPERATURE_SENSOR_CONFIG_DEFAULT(20, 100);
    esp_err_t err = temperature_sensor_install(&config, &sensor);
    if (err != ESP_OK) return err;
    err = temperature_sensor_enable(sensor);
    if (err != ESP_OK) {
        (void)temperature_sensor_uninstall(sensor);
        return err;
    }

    float initial = 0.0f;
    if (temperature_sensor_get_celsius(sensor, &initial) == ESP_OK &&
        isfinite(initial) && initial > -40.0f && initial < 130.0f) {
        portENTER_CRITICAL(&s_lock);
        s_status.available = true;
        s_status.temp_c = initial;
        s_status.peak_c = initial;
        portEXIT_CRITICAL(&s_lock);
    }

    if (xTaskCreate(thermal_task, "airkeys_thermal", 3072, sensor, 2, NULL) != pdPASS) {
        (void)temperature_sensor_disable(sensor);
        (void)temperature_sensor_uninstall(sensor);
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    ESP_LOGI(TAG, "Thermal monitor started (initial=%.1f C, warn=%.0f C, shutdown=%.0f C x%d)",
             (double)initial, (double)AIRKEYS_THERMAL_WARN_C,
             (double)AIRKEYS_THERMAL_CRITICAL_C, THERMAL_CRITICAL_STREAK);
    return ESP_OK;
}

void airkeys_thermal_get_status(airkeys_thermal_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_lock);
    *out = s_status;
    portEXIT_CRITICAL(&s_lock);
}

const char *airkeys_thermal_status_label(const airkeys_thermal_status_t *status)
{
    if (!status || !status->available) return "unavailable";
    if (status->temp_c >= AIRKEYS_THERMAL_HOT_C) return "hot";
    if (status->temp_c >= AIRKEYS_THERMAL_WARN_C) return "warm";
    return "ok";
}
