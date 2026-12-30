#include "web_server.h"

#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_http_server.h"
#include "wifi_settings_api.h"
#include "websocket_control.h"
#include "esp_log.h"
#include "esp_littlefs.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_wifi.h"
#include "airkeys_net.h"
#include "thermal_monitor.h"
#include "vault.h"

static const char *TAG = "airkeys_web";
static httpd_handle_t server;

static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
        case ESP_RST_POWERON: return "power_on";
        case ESP_RST_EXT: return "external_reset";
        case ESP_RST_SW: return "software_reset";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "interrupt_watchdog";
        case ESP_RST_TASK_WDT: return "task_watchdog";
        case ESP_RST_WDT: return "watchdog";
        case ESP_RST_DEEPSLEEP: return "deep_sleep";
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_SDIO: return "sdio";
        case ESP_RST_USB: return "usb";
        case ESP_RST_JTAG: return "jtag";
        case ESP_RST_EFUSE: return "efuse";
        case ESP_RST_PWR_GLITCH: return "power_glitch";
        case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
        default: return "unknown";
    }
}

static esp_err_t diagnostics_handler(httpd_req_t *req)
{
    wifi_sta_list_t stations = {0};
    unsigned station_count = esp_wifi_ap_get_sta_list(&stations) == ESP_OK ? stations.num : 0;
    airkeys_net_diagnostics_t net = {0};
    airkeys_net_get_diagnostics(&net);
    airkeys_thermal_status_t thermal = {0};
    airkeys_thermal_get_status(&thermal);
    char temp_str[16], peak_str[16];
    if (thermal.available) {
        snprintf(temp_str, sizeof(temp_str), "%.1f", (double)thermal.temp_c);
        snprintf(peak_str, sizeof(peak_str), "%.1f", (double)thermal.peak_c);
    } else {
        strcpy(temp_str, "null");
        strcpy(peak_str, "null");
    }
    char json[640];
    int length = snprintf(json, sizeof(json),
        "{\"resetReason\":\"%s\",\"resetCode\":%d,\"uptimeMs\":%lld,"
        "\"freeHeap\":%u,\"largestFreeBlock\":%u,\"stations\":%u,"
        "\"ssid\":\"%s\",\"channel\":%u,\"pwChanged\":%s,\"passwordLen\":%u,"
        "\"apStarted\":%s,\"staConnected\":%u,\"staDisconnected\":%u,"
        "\"lastDisconnectReason\":%u,\"ipAssigned\":%u,\"lastIp\":\"%s\","
        "\"tempC\":%s,\"peakTempC\":%s,\"tempWarnC\":%.0f,\"tempShutdownC\":%.0f,"
        "\"tempStatus\":\"%s\"}",
        reset_reason_name(esp_reset_reason()), (int)esp_reset_reason(),
        (long long)(esp_timer_get_time() / 1000),
        (unsigned)esp_get_free_heap_size(),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), station_count,
        net.ssid, (unsigned)net.channel, net.pw_changed ? "true" : "false",
        (unsigned)net.password_len, net.ap_started ? "true" : "false",
        (unsigned)net.sta_connected_count, (unsigned)net.sta_disconnected_count,
        (unsigned)net.last_disconnect_reason, (unsigned)net.ip_assigned_count,
        net.last_ip,
        temp_str, peak_str, (double)thermal.warn_c, (double)thermal.shutdown_c,
        airkeys_thermal_status_label(&thermal));
    if (length < 0 || (size_t)length >= sizeof(json))
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Unavailable");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_send(req, json, length);
}

static bool safe_asset_path(const char *uri)
{
    if (strcmp(uri, "/") == 0 || strcmp(uri, "/index.html") == 0 ||
        strcmp(uri, "/manifest.webmanifest") == 0) return true;
    if (strncmp(uri, "/assets/", 8) != 0) return false;
    for (const char *p = uri + 8; *p; p++) {
        if (!( (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
               (*p >= '0' && *p <= '9') || *p == '.' || *p == '_' || *p == '-' || *p == '/')) return false;
        if (*p == '/' && (p[1] == '/' || p[1] == '.' || p[1] == '\\')) return false;
    }
    return true;
}

static const char *content_type(const char *uri)
{
    if (strstr(uri, ".js") != NULL) return "text/javascript; charset=utf-8";
    if (strstr(uri, ".css") != NULL) return "text/css; charset=utf-8";
    if (strstr(uri, ".webmanifest") != NULL) return "application/manifest+json";
    if (strstr(uri, ".svg") != NULL) return "image/svg+xml";
    if (strstr(uri, ".png") != NULL) return "image/png";
    return "text/html; charset=utf-8";
}

static esp_err_t add_security_headers(httpd_req_t *req)
{
    esp_err_t err = httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    if (err == ESP_OK) err = httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    if (err == ESP_OK) err = httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    if (err == ESP_OK) err = httpd_resp_set_hdr(req, "Content-Security-Policy",
        "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self' ws://10.0.0.1 ws://airkeys.local; object-src 'none'; base-uri 'none'; frame-ancestors 'none'");
    return err;
}

static esp_err_t static_handler(httpd_req_t *req)
{
    if (req->method != HTTP_GET) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
        return ESP_OK;
    }
    if (!safe_asset_path(req->uri)) {
        // Legacy captive-portal probes use plain HTTP. Redirect them to the
        // device UI; HTTPS probes cannot be intercepted without TLS.
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://10.0.0.1/");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_send(req, NULL, 0);
    }
    char path[192];
    const char *uri = (strcmp(req->uri, "/") == 0) ? "/index.html" : req->uri;
    bool manifest = strcmp(uri, "/manifest.webmanifest") == 0;
    int written = snprintf(path, sizeof(path), "/littlefs%s.gz", uri);
    if (written < 0 || (size_t)written >= sizeof(path)) {
        httpd_resp_send_err(req, HTTPD_414_URI_TOO_LONG, "Not found");
        return ESP_OK;
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
        return ESP_OK;
    }
    struct stat info;
    if (fstat(fileno(file), &info) != 0 || info.st_size < 0) {
        fclose(file);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Unavailable");
        return ESP_OK;
    }
    esp_err_t err = add_security_headers(req);
    if (err == ESP_OK) err = httpd_resp_set_type(req, content_type(uri));
    if (err == ESP_OK) err = httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    if (err == ESP_OK) err = httpd_resp_set_hdr(req, "Vary", "Accept-Encoding");
    if (err == ESP_OK) err = httpd_resp_set_hdr(req, "Cache-Control", manifest ? "no-cache" :
        (strcmp(uri, "/index.html") == 0 ? "no-cache" : "public, max-age=31536000, immutable"));
    if (err == ESP_OK) {
        rewind(file);
        char buffer[1024];
        size_t n;
        while ((n = fread(buffer, 1, sizeof(buffer), file)) > 0) {
            err = httpd_resp_send_chunk(req, buffer, n);
            if (err != ESP_OK) break;
        }
        if (err == ESP_OK && ferror(file)) err = ESP_FAIL;
        if (err == ESP_OK) err = httpd_resp_send_chunk(req, NULL, 0);
    }
    fclose(file);
    return err;
}

esp_err_t airkeys_web_start(void)
{
    const esp_vfs_littlefs_conf_t fs = {
        .base_path = "/littlefs",
        .partition_label = "littlefs",
        .format_if_mount_failed = false,
        .read_only = true,
        .dont_mount = false,
    };
    esp_err_t err = esp_vfs_littlefs_register(&fs);
    if (err != ESP_OK) return err;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_open_sockets = 7; // ESP-IDF reserves three sockets for server internals.
    config.max_uri_handlers = 20;
    config.stack_size = 8192;
    config.lru_purge_enable = true;
    config.uri_match_fn = httpd_uri_match_wildcard;
    err = httpd_start(&server, &config);
    if (err != ESP_OK) return err;
    err = airkeys_websocket_register(server);
    if (err != ESP_OK) { httpd_stop(server); server = NULL; return err; }
    err = airkeys_wifi_settings_api_register(server);
    if (err != ESP_OK) {
        httpd_stop(server);
        server = NULL;
        return err;
    }
    err = airkeys_vault_register(server);
    if (err != ESP_OK) {
        httpd_stop(server);
        server = NULL;
        return err;
    }
    const httpd_uri_t diagnostics = {
        .uri = "/api/diagnostics", .method = HTTP_GET, .handler = diagnostics_handler,
    };
    err = httpd_register_uri_handler(server, &diagnostics);
    if (err != ESP_OK) {
        httpd_stop(server);
        server = NULL;
        return err;
    }
    const httpd_uri_t assets = { .uri = "/*", .method = HTTP_GET, .handler = static_handler };
    err = httpd_register_uri_handler(server, &assets);
    if (err != ESP_OK) {
        httpd_stop(server);
        server = NULL;
        return err;
    }
    ESP_LOGI(TAG, "Static UI server started on port %u", (unsigned)config.server_port);
    return ESP_OK;
}
