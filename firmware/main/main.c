#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "usb_hid.h"
#include "airkeys_net.h"
#include "macro_engine.h"
#include "esp_system.h"
static const char *TAG = "airkeys";
void app_main(void) {
    ESP_LOGI(TAG, "Boot reset reason: %d", (int)esp_reset_reason());
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS requires initialization (%s); erasing NVS", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init()); ESP_ERROR_CHECK(esp_event_loop_create_default());
#if CONFIG_AIRKEYS_DIAGNOSTIC_NO_HID
    ESP_LOGW(TAG, "Diagnostic mode: USB HID is disabled; using USB Serial/JTAG logs");
#else
    if (!airkeys_usb_hid_init()) {
        ESP_LOGE(TAG, "USB HID initialization failed; continuing with Wi-Fi so setup remains reachable");
    }
#endif
    ESP_ERROR_CHECK(airkeys_macro_init() ? ESP_OK : ESP_FAIL);
    err = airkeys_net_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Network startup incomplete (%s). Fresh installs may require initial setup. Check the web filesystem image.", esp_err_to_name(err));
    }
}
