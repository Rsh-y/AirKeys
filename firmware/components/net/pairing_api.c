#include "pairing_api.h"

#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "session.h"

#ifndef CONFIG_AIRKEYS_BOOT_BUTTON_GPIO
#define CONFIG_AIRKEYS_BOOT_BUTTON_GPIO 0
#endif

enum { PAIRING_WINDOW_US = 60000000, PAIRING_MAX_DEVICES = 4, PAIRING_BODY_MAX = 128 };
static airkeys_pairing_t *pending_pairing;
static uint8_t pending_server_nonce[16];
static int64_t pending_since;

static bool decode_b64url(const char *input, size_t input_len, uint8_t *output, size_t expected)
{
    if (!input || !output || input_len > 64 || (input_len % 4) == 1) return false;
    uint32_t accumulator = 0;
    unsigned bits = 0;
    size_t written = 0;
    for (size_t i = 0; i < input_len; ++i) {
        unsigned char c = (unsigned char)input[i];
        int value = c >= 'A' && c <= 'Z' ? c - 'A' :
            c >= 'a' && c <= 'z' ? c - 'a' + 26 :
            c >= '0' && c <= '9' ? c - '0' + 52 : c == '-' ? 62 : c == '_' ? 63 : -1;
        if (value < 0) return false;
        accumulator = (accumulator << 6) | (unsigned)value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (written >= expected) return false;
            output[written++] = (uint8_t)(accumulator >> bits);
        }
    }
    if (written != expected || (bits && (accumulator & ((1u << bits) - 1u)) != 0)) return false;
    return true;
}

static void encode_b64url(const uint8_t *input, size_t length, char *output)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t in = 0, out = 0;
    while (in + 3 <= length) {
        uint32_t n = ((uint32_t)input[in] << 16) | ((uint32_t)input[in + 1] << 8) | input[in + 2];
        output[out++] = alphabet[(n >> 18) & 63]; output[out++] = alphabet[(n >> 12) & 63];
        output[out++] = alphabet[(n >> 6) & 63]; output[out++] = alphabet[n & 63]; in += 3;
    }
    if (length - in == 1) {
        output[out++] = alphabet[input[in] >> 2]; output[out++] = alphabet[(input[in] & 3) << 4];
    } else if (length - in == 2) {
        output[out++] = alphabet[input[in] >> 2];
        output[out++] = alphabet[((input[in] & 3) << 4) | (input[in + 1] >> 4)];
        output[out++] = alphabet[(input[in + 1] & 15) << 2];
    }
    output[out] = '\0';
}

static bool same_origin(httpd_req_t *req)
{
    char host[96], origin[112];
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK ||
        httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK) return false;
    char expected[112];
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

static esp_err_t pairing_start(httpd_req_t *req)
{
    char marker[24];
    if (!same_origin(req) || httpd_req_get_hdr_value_str(req, "X-AirKeys-Request", marker, sizeof(marker)) != ESP_OK ||
        strcmp(marker, "pair-v1") != 0)
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    if (pending_pairing && esp_timer_get_time() - pending_since <= PAIRING_WINDOW_US)
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Pairing window is already active");
    if (pending_pairing) { airkeys_pairing_free(pending_pairing); pending_pairing = NULL; }
    uint8_t public_key[32];
    esp_err_t err = airkeys_pairing_start(&pending_pairing, public_key);
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Unavailable");
    esp_fill_random(pending_server_nonce, sizeof(pending_server_nonce));
    pending_since = esp_timer_get_time();
    char public_encoded[44], nonce_encoded[24], body[160];
    encode_b64url(public_key, sizeof(public_key), public_encoded);
    encode_b64url(pending_server_nonce, sizeof(pending_server_nonce), nonce_encoded);
    mbedtls_platform_zeroize(public_key, sizeof(public_key));
    snprintf(body, sizeof(body), "{\"publicKey\":\"%s\",\"serverNonce\":\"%s\"}", public_encoded, nonce_encoded);
    return send_json(req, body);
}

static bool read_body(httpd_req_t *req, char body[PAIRING_BODY_MAX + 1])
{
    if (req->content_len < 2 || req->content_len > PAIRING_BODY_MAX) return false;
    size_t received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n <= 0) return false;
        received += (size_t)n;
    }
    body[received] = '\0';
    return true;
}

static esp_err_t store_token_hash(const uint8_t token_hash[32])
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("pairing", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    uint8_t count = 0;
    err = nvs_get_u8(nvs, "count", &count);
    if (err == ESP_ERR_NVS_NOT_FOUND) { count = 0; err = ESP_OK; }
    if (err == ESP_OK && count >= PAIRING_MAX_DEVICES) err = ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
        char key[12]; snprintf(key, sizeof(key), "hash%u", (unsigned)count);
        err = nvs_set_blob(nvs, key, token_hash, 32);
        if (err == ESP_OK) {
            snprintf(key, sizeof(key), "roles%u", (unsigned)count);
            // New paired clients receive user-control roles only; admin requires separate enrollment.
            err = nvs_set_u32(nvs, key, 0x000000ffu);
        }
        if (err == ESP_OK) err = nvs_set_u8(nvs, "count", count + 1);
        if (err == ESP_OK) err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

static esp_err_t pairing_finish(httpd_req_t *req)
{
    char request_marker[24];
    if (!same_origin(req) || httpd_req_get_hdr_value_str(req, "X-AirKeys-Request", request_marker, sizeof(request_marker)) != ESP_OK ||
        strcmp(request_marker, "pair-v1") != 0)
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    if (!pending_pairing || esp_timer_get_time() - pending_since > PAIRING_WINDOW_US) {
        if (pending_pairing) { airkeys_pairing_free(pending_pairing); pending_pairing = NULL; }
        return httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Pairing expired");
    }
    char body[PAIRING_BODY_MAX + 1];
    if (!read_body(req, body)) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request");
    // Fixed-format JSON is parsed strictly: exactly the two expected strings, no user-controlled fields.
    char public_text[48] = {0}, nonce_text[24] = {0};
    int consumed = 0;
    int fields = sscanf(body, "{\"publicKey\":\"%47[A-Za-z0-9_-]\",\"clientNonce\":\"%23[A-Za-z0-9_-]\"}%n",
        public_text, nonce_text, &consumed);
    uint8_t peer_public[32], client_nonce[16], shared[32], token[32], token_hash[32];
    if (fields != 2 || consumed != (int)strlen(body) ||
        !decode_b64url(public_text, strlen(public_text), peer_public, sizeof(peer_public)) ||
        !decode_b64url(nonce_text, strlen(nonce_text), client_nonce, sizeof(client_nonce)))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request");

    gpio_config_t button = { .pin_bit_mask = 1ULL << CONFIG_AIRKEYS_BOOT_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE, .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE };
    if (gpio_config(&button) != ESP_OK || gpio_get_level(CONFIG_AIRKEYS_BOOT_BUTTON_GPIO) != 0) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Press the device BOOT button to approve pairing");
    }
    esp_err_t err = airkeys_pairing_finish(pending_pairing, peer_public, shared);
    if (err == ESP_OK) err = airkeys_pairing_token(shared, client_nonce, pending_server_nonce, token);
    if (err == ESP_OK) err = airkeys_token_hash(token, token_hash);
    if (err == ESP_OK) err = store_token_hash(token_hash);
    airkeys_pairing_free(pending_pairing); pending_pairing = NULL;
    mbedtls_platform_zeroize(peer_public, sizeof(peer_public));
    mbedtls_platform_zeroize(client_nonce, sizeof(client_nonce));
    mbedtls_platform_zeroize(shared, sizeof(shared));
    mbedtls_platform_zeroize(token, sizeof(token));
    mbedtls_platform_zeroize(token_hash, sizeof(token_hash));
    mbedtls_platform_zeroize(pending_server_nonce, sizeof(pending_server_nonce));
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Pairing failed");
    return send_json(req, "{\"approved\":true}");
}

static esp_err_t pairing_cancel(httpd_req_t *req)
{
    char marker[24];
    if (!same_origin(req) || httpd_req_get_hdr_value_str(req, "X-AirKeys-Request", marker, sizeof(marker)) != ESP_OK ||
        strcmp(marker, "pair-v1") != 0)
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    if (pending_pairing) { airkeys_pairing_free(pending_pairing); pending_pairing = NULL; }
    mbedtls_platform_zeroize(pending_server_nonce, sizeof(pending_server_nonce));
    pending_since = 0;
    return httpd_resp_send(req, NULL, 0);
}

esp_err_t airkeys_pairing_api_register(httpd_handle_t server)
{
    gpio_config_t button = { .pin_bit_mask = 1ULL << CONFIG_AIRKEYS_BOOT_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE, .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE };
    esp_err_t err = gpio_config(&button);
    if (err != ESP_OK) return err;
    const httpd_uri_t start = { .uri = "/api/pair/start", .method = HTTP_POST, .handler = pairing_start };
    const httpd_uri_t cancel = { .uri = "/api/pair/start", .method = HTTP_DELETE, .handler = pairing_cancel };
    const httpd_uri_t finish = { .uri = "/api/pair/finish", .method = HTTP_POST, .handler = pairing_finish };
    err = httpd_register_uri_handler(server, &start);
    if (err == ESP_OK) err = httpd_register_uri_handler(server, &cancel);
    if (err == ESP_OK) err = httpd_register_uri_handler(server, &finish);
    return err;
}

bool airkeys_pairing_authenticate(airkeys_session_t *session, const uint8_t server_nonce[16],
    const uint8_t client_nonce[16], const uint8_t proof[32], uint32_t *roles)
{
    if (!session || !server_nonce || !client_nonce || !proof || !roles) return false;
    nvs_handle_t nvs;
    if (nvs_open("pairing", NVS_READONLY, &nvs) != ESP_OK) return false;
    uint8_t count = 0;
    esp_err_t err = nvs_get_u8(nvs, "count", &count);
    if (err != ESP_OK || count > PAIRING_MAX_DEVICES) { nvs_close(nvs); return false; }
    bool authenticated = false;
    for (uint8_t i = 0; i < count && !authenticated; ++i) {
        char hash_key[12], role_key[12];
        uint8_t token_hash[32];
        uint32_t assigned_roles = 0;
        size_t hash_length = sizeof(token_hash);
        snprintf(hash_key, sizeof(hash_key), "hash%u", (unsigned)i);
        snprintf(role_key, sizeof(role_key), "roles%u", (unsigned)i);
        if (nvs_get_blob(nvs, hash_key, token_hash, &hash_length) != ESP_OK || hash_length != sizeof(token_hash) ||
            nvs_get_u32(nvs, role_key, &assigned_roles) != ESP_OK) {
            mbedtls_platform_zeroize(token_hash, sizeof(token_hash));
            continue;
        }
        authenticated = airkeys_session_open(session, token_hash, server_nonce, client_nonce, proof) == ESP_OK;
        if (authenticated) *roles = assigned_roles;
        mbedtls_platform_zeroize(token_hash, sizeof(token_hash));
    }
    nvs_close(nvs);
    return authenticated;
}
