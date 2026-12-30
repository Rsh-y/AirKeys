#include "airkeys_net.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "captive_dns.h"
#include "mdns.h"
#include "nvs.h"
#include "thermal_monitor.h"
#include "web_server.h"
#include "wifi_settings_api.h"

static const char *TAG = "airkeys_net";
static portMUX_TYPE s_diag_lock = portMUX_INITIALIZER_UNLOCKED;
static airkeys_net_diagnostics_t s_diag;
static bool s_events_registered;

static void net_event_handler(void *arg, esp_event_base_t base, int32_t event_id, void *event_data)
{
    (void)arg;
    if (base == WIFI_EVENT) {
        switch (event_id) {
            case WIFI_EVENT_AP_START:
                portENTER_CRITICAL(&s_diag_lock);
                s_diag.ap_started = true;
                portEXIT_CRITICAL(&s_diag_lock);
                ESP_LOGI(TAG, "Wi-Fi AP started");
                break;
            case WIFI_EVENT_AP_STOP:
                portENTER_CRITICAL(&s_diag_lock);
                s_diag.ap_started = false;
                portEXIT_CRITICAL(&s_diag_lock);
                ESP_LOGW(TAG, "Wi-Fi AP stopped");
                break;
            case WIFI_EVENT_AP_STACONNECTED: {
                const wifi_event_ap_staconnected_t *ev = (const wifi_event_ap_staconnected_t *)event_data;
                portENTER_CRITICAL(&s_diag_lock);
                s_diag.sta_connected_count++;
                portEXIT_CRITICAL(&s_diag_lock);
                ESP_LOGI(TAG, "Station connected: " MACSTR " (AID=%d)", MAC2STR(ev->mac), ev->aid);
                break;
            }
            case WIFI_EVENT_AP_STADISCONNECTED: {
                const wifi_event_ap_stadisconnected_t *ev = (const wifi_event_ap_stadisconnected_t *)event_data;
                portENTER_CRITICAL(&s_diag_lock);
                s_diag.sta_disconnected_count++;
                s_diag.last_disconnect_reason = ev->reason;
                portEXIT_CRITICAL(&s_diag_lock);
                ESP_LOGW(TAG, "Station disconnected: " MACSTR " (AID=%d, reason=%u)",
                         MAC2STR(ev->mac), ev->aid, (unsigned)ev->reason);
                break;
            }
            default:
                break;
        }
    } else if (base == IP_EVENT && event_id == IP_EVENT_AP_STAIPASSIGNED) {
        const ip_event_ap_staipassigned_t *ev = (const ip_event_ap_staipassigned_t *)event_data;
        char ip_buf[16];
        snprintf(ip_buf, sizeof(ip_buf), IPSTR, IP2STR(&ev->ip));
        portENTER_CRITICAL(&s_diag_lock);
        s_diag.ip_assigned_count++;
        memcpy(s_diag.last_ip, ip_buf, sizeof(s_diag.last_ip));
        portEXIT_CRITICAL(&s_diag_lock);
        ESP_LOGI(TAG, "DHCP assigned IP %s to " MACSTR, ip_buf, MAC2STR(ev->mac));
    }
}

void airkeys_net_get_diagnostics(airkeys_net_diagnostics_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_diag_lock);
    *out = s_diag;
    portEXIT_CRITICAL(&s_diag_lock);
}

static esp_err_t start_mdns(void)
{
    esp_err_t err = mdns_init();
    if (err != ESP_OK) return err;
    err = mdns_hostname_set("airkeys");
    if (err == ESP_OK) err = mdns_instance_name_set("AirKeys Control");
    if (err == ESP_OK) err = mdns_service_add("AirKeys Control", "_http", "_tcp", 80, NULL, 0);
    if (err != ESP_OK) mdns_free();
    return err;
}

static esp_err_t read_credential(nvs_handle_t nvs, const char *key, char *out, size_t capacity)
{
    size_t length = capacity;
    esp_err_t err = nvs_get_str(nvs, key, out, &length);
    if (err != ESP_OK) return err;
    if (length < 2 || length > capacity || out[length - 1] != '\0') return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

static esp_err_t migrate_default_ssid(char ssid[33])
{
    if (strcmp(ssid, "AirKeys-BDE7CE") != 0 && strcmp(ssid, "AirKeys_v1") != 0) return ESP_OK;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("airkeys", NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, "ssid", "AirKeys");
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (err == ESP_OK) memcpy(ssid, "AirKeys", sizeof("AirKeys"));
    return err;
}

static esp_err_t seed_default_credentials(char ssid[33], char password[64], uint8_t *pw_changed)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("airkeys", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;

    if (read_credential(nvs, "ssid", ssid, 33) != ESP_OK) {
        memcpy(ssid, "AirKeys", sizeof("AirKeys"));
        err = nvs_set_str(nvs, "ssid", ssid);
    }
    if (err == ESP_OK && read_credential(nvs, "wifi_password", password, 64) != ESP_OK) {
        memcpy(password, "airkeys123", sizeof("airkeys123"));
        err = nvs_set_str(nvs, "wifi_password", password);
        if (err == ESP_OK) {
            *pw_changed = 0;
            err = nvs_set_u8(nvs, "pw_changed", 0);
        }
    } else if (err == ESP_OK) {
        esp_err_t flag_err = nvs_get_u8(nvs, "pw_changed", pw_changed);
        if (flag_err == ESP_ERR_NVS_NOT_FOUND) {
            *pw_changed = 0;
            err = nvs_set_u8(nvs, "pw_changed", 0);
        } else if (flag_err != ESP_OK) {
            err = flag_err;
        }
    }
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

esp_err_t airkeys_net_start(void)
{
    char ssid[33] = {0};
    char password[64] = {0};
    uint8_t pw_changed = 0;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("airkeys", NVS_READONLY, &nvs);
    if (err == ESP_OK) {
        err = read_credential(nvs, "ssid", ssid, sizeof(ssid));
        if (err == ESP_OK) err = read_credential(nvs, "wifi_password", password, sizeof(password));
        if (err == ESP_OK) {
            esp_err_t flag_err = nvs_get_u8(nvs, "pw_changed", &pw_changed);
            if (flag_err == ESP_ERR_NVS_NOT_FOUND) pw_changed = 0;
            else if (flag_err != ESP_OK) err = flag_err;
        }
        nvs_close(nvs);
    }
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "Wi-Fi credentials missing in NVS; seeding defaults for fresh install");
        err = seed_default_credentials(ssid, password, &pw_changed);
    }
    if (err != ESP_OK) return err;
    err = migrate_default_ssid(ssid);
    if (err != ESP_OK) return err;

    size_t password_len = strlen(password);
    if (strlen(ssid) > 32 || password_len < 8 || password_len > 63) return ESP_ERR_INVALID_ARG;

    portENTER_CRITICAL(&s_diag_lock);
    memcpy(s_diag.ssid, ssid, sizeof(s_diag.ssid));
    s_diag.channel = 1;
    s_diag.password_len = (uint8_t)password_len;
    s_diag.pw_changed = (pw_changed != 0);
    portEXIT_CRITICAL(&s_diag_lock);

    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init_config);
    if (err != ESP_OK) return err;
    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    if (ap_netif == NULL) return ESP_FAIL;

    if (!s_events_registered) {
        err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, net_event_handler, NULL);
        if (err == ESP_OK) {
            err = esp_event_handler_register(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, net_event_handler, NULL);
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Wi-Fi event logging unavailable (%s)", esp_err_to_name(err));
        } else {
            s_events_registered = true;
        }
    }

    // Configure the simplest conflict-free private AP subnet (10.0.0.1/24)
    // and hand out 10.0.0.1 as both gateway and DNS so OS connectivity checks
    // reach the local portal instead of failing at DNS resolution.
    esp_netif_ip_info_t ip_info = {0};
    ip_info.ip.addr = ESP_IP4TOADDR(10, 0, 0, 1);
    ip_info.gw.addr = ESP_IP4TOADDR(10, 0, 0, 1);
    ip_info.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
    err = esp_netif_dhcps_stop(ap_netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) return err;
    if ((err = esp_netif_set_ip_info(ap_netif, &ip_info)) != ESP_OK) return err;
    esp_netif_dns_info_t dns = {0};
    dns.ip.u_addr.ip4.addr = ESP_IP4TOADDR(10, 0, 0, 1);
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    if ((err = esp_netif_set_dns_info(ap_netif, ESP_NETIF_DNS_MAIN, &dns)) != ESP_OK) return err;
    if ((err = esp_netif_dhcps_start(ap_netif)) != ESP_OK) return err;

    wifi_config_t config = {0};
    memcpy(config.ap.ssid, ssid, strlen(ssid));
    config.ap.ssid_len = strlen(ssid);
    memcpy(config.ap.password, password, password_len);
    config.ap.channel = 1;
    config.ap.max_connection = 4;
    config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    config.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
    config.ap.pmf_cfg.capable = false;
    config.ap.pmf_cfg.required = false;

    if ((err = esp_wifi_set_mode(WIFI_MODE_AP)) != ESP_OK) return err;
    if ((err = esp_wifi_set_config(WIFI_IF_AP, &config)) != ESP_OK) return err;
    memset(password, 0, sizeof(password));
    memset(config.ap.password, 0, sizeof(config.ap.password));

    if ((err = esp_wifi_start()) != ESP_OK) return err;
    if ((err = airkeys_captive_dns_start()) != ESP_OK) {
        ESP_LOGW(TAG, "Captive DNS unavailable (%s)", esp_err_to_name(err));
    }
    err = esp_wifi_set_ps(WIFI_PS_NONE);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_set_ps(NONE) returned %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "WPA2-CCMP access point '%s' started (ch=%u, pw_changed=%u, pw_len=%u, pmf=off)",
             ssid, (unsigned)config.ap.channel, (unsigned)(pw_changed != 0), (unsigned)password_len);
    err = airkeys_wifi_recovery_start();
    if (err != ESP_OK) ESP_LOGW(TAG, "BOOT-button recovery unavailable (%s)", esp_err_to_name(err));
    err = airkeys_thermal_start();
    if (err != ESP_OK) ESP_LOGW(TAG, "Thermal monitor unavailable (%s)", esp_err_to_name(err));
    err = start_mdns();
    if (err != ESP_OK) ESP_LOGW(TAG, "mDNS unavailable (%s); use http://10.0.0.1/", esp_err_to_name(err));
    return airkeys_web_start();
}
