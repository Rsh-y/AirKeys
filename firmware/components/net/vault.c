#include "vault.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "macro_engine.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "usb_hid.h"

#ifndef CONFIG_AIRKEYS_BOOT_BUTTON_GPIO
#define CONFIG_AIRKEYS_BOOT_BUTTON_GPIO 0
#endif

enum {
    VAULT_PIN_MIN = 6,
    VAULT_PIN_MAX = 63,
    VAULT_SALT_BYTES = 16,
    VAULT_IV_BYTES = 12,
    VAULT_TAG_BYTES = 16,
    VAULT_KEY_BYTES = 32,
    VAULT_PBKDF2_ITERS = 20000,
    VAULT_IDLE_LOCK_US = 300000000LL, /* 5 minutes */
    VAULT_MAGIC = 0x56414C54u,        /* "VALT" */
    VAULT_VERSION = 1,
};

typedef struct {
    uint32_t id;
    uint8_t category;
    char label[AIRKEYS_VAULT_LABEL_MAX + 1];
    char identifier[AIRKEYS_VAULT_ID_MAX + 1];
    char secret[AIRKEYS_VAULT_SECRET_MAX + 1];
} vault_entry_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t count;
    uint32_t next_id;
    vault_entry_t entries[AIRKEYS_VAULT_MAX_ENTRIES];
} vault_plain_t;

typedef struct {
    uint8_t salt[VAULT_SALT_BYTES];
    uint8_t iv[VAULT_IV_BYTES];
    uint8_t tag[VAULT_TAG_BYTES];
    uint32_t cipher_len;
    uint8_t cipher[sizeof(vault_plain_t)];
} vault_blob_t;

static const char *TAG = "airkeys_vault";
static const char *VAULT_AAD = "AirKeys-Vault-v1";
static const char *NVS_NS = "vault";

static SemaphoreHandle_t s_mutex;
static bool s_unlocked;
static uint8_t s_key[VAULT_KEY_BYTES];
static uint8_t s_salt[VAULT_SALT_BYTES];
static vault_plain_t s_plain;
static int64_t s_last_activity_us;
static volatile uint32_t s_type_gen;
static bool s_lock_task_started;

static void ensure_mutex(void)
{
    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
}

static bool same_origin(httpd_req_t *req)
{
    char host[96], origin[112], expected_http[112], expected_https[112];
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) return false;
    int lh = snprintf(expected_http, sizeof(expected_http), "http://%s", host);
    int ls = snprintf(expected_https, sizeof(expected_https), "https://%s", host);
    if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) == ESP_OK) {
        bool match_http = lh > 0 && (size_t)lh < sizeof(expected_http) && strcmp(origin, expected_http) == 0;
        bool match_https = ls > 0 && (size_t)ls < sizeof(expected_https) && strcmp(origin, expected_https) == 0;
        return match_http || match_https;
    }
    /* Same-origin GET requests omit Origin; X-AirKeys-Request header already blocks cross-origin reads. */
    char fetch_site[32];
    if (httpd_req_get_hdr_value_str(req, "Sec-Fetch-Site", fetch_site, sizeof(fetch_site)) == ESP_OK) {
        return strcmp(fetch_site, "same-origin") == 0 || strcmp(fetch_site, "none") == 0;
    }
    return true;
}

static bool check_vault_req(httpd_req_t *req)
{
    char marker[16];
    return same_origin(req) &&
           httpd_req_get_hdr_value_str(req, "X-AirKeys-Request", marker, sizeof(marker)) == ESP_OK &&
           strcmp(marker, "vault-v1") == 0;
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

static esp_err_t send_json(httpd_req_t *req, const char *body)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

static void lock_locked(void)
{
    s_type_gen++;
    s_unlocked = false;
    mbedtls_platform_zeroize(s_key, sizeof(s_key));
    mbedtls_platform_zeroize(s_salt, sizeof(s_salt));
    mbedtls_platform_zeroize(&s_plain, sizeof(s_plain));
    s_last_activity_us = 0;
}

void airkeys_vault_lock(void)
{
    ensure_mutex();
    if (!s_mutex) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    lock_locked();
    xSemaphoreGive(s_mutex);
}

void airkeys_vault_wipe_nvs(void)
{
    airkeys_vault_lock();
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) == ESP_OK) {
        (void)nvs_erase_all(nvs);
        (void)nvs_commit(nvs);
        nvs_close(nvs);
    }
}

static void auto_lock_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        if (!s_mutex) continue;
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        if (s_unlocked && (esp_timer_get_time() - s_last_activity_us > VAULT_IDLE_LOCK_US)) {
            ESP_LOGI(TAG, "Vault auto-locked after idle timeout");
            lock_locked();
        }
        xSemaphoreGive(s_mutex);
    }
}

static esp_err_t pbkdf2_sha256(const char *pin, const uint8_t salt[VAULT_SALT_BYTES], uint8_t out[VAULT_KEY_BYTES])
{
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!info) return ESP_FAIL;
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    int rc = mbedtls_md_setup(&ctx, info, 1);
    if (rc != 0) {
        mbedtls_md_free(&ctx);
        return ESP_FAIL;
    }

    size_t pin_len = strlen(pin);
    uint8_t u[32], t[32], block_salt[VAULT_SALT_BYTES + 4];
    memcpy(block_salt, salt, VAULT_SALT_BYTES);
    block_salt[VAULT_SALT_BYTES] = 0;
    block_salt[VAULT_SALT_BYTES + 1] = 0;
    block_salt[VAULT_SALT_BYTES + 2] = 0;
    block_salt[VAULT_SALT_BYTES + 3] = 1;

    rc = mbedtls_md_hmac_starts(&ctx, (const unsigned char *)pin, pin_len);
    if (rc == 0) rc = mbedtls_md_hmac_update(&ctx, block_salt, sizeof(block_salt));
    if (rc == 0) rc = mbedtls_md_hmac_finish(&ctx, u);
    if (rc == 0) memcpy(t, u, sizeof(t));

    for (unsigned iter = 1; iter < VAULT_PBKDF2_ITERS && rc == 0; iter++) {
        rc = mbedtls_md_hmac_reset(&ctx);
        if (rc == 0) rc = mbedtls_md_hmac_update(&ctx, u, sizeof(u));
        if (rc == 0) rc = mbedtls_md_hmac_finish(&ctx, u);
        if (rc == 0) {
            for (size_t i = 0; i < sizeof(t); i++) t[i] ^= u[i];
        }
    }

    if (rc == 0) memcpy(out, t, VAULT_KEY_BYTES);
    mbedtls_platform_zeroize(u, sizeof(u));
    mbedtls_platform_zeroize(t, sizeof(t));
    mbedtls_md_free(&ctx);
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

static bool vault_exists_in_nvs(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK) return false;
    size_t len = 0;
    esp_err_t err = nvs_get_blob(nvs, "blob", NULL, &len);
    nvs_close(nvs);
    return err == ESP_OK && len > offsetof(vault_blob_t, cipher);
}

static uint32_t get_fail_count(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK) return 0;
    uint32_t fails = 0;
    (void)nvs_get_u32(nvs, "fails", &fails);
    nvs_close(nvs);
    return fails;
}

static void set_fail_count(uint32_t fails)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    (void)nvs_set_u32(nvs, "fails", fails);
    (void)nvs_commit(nvs);
    nvs_close(nvs);
}

static int64_t s_lockout_until_us;

static uint32_t lockout_seconds_remaining(void)
{
    int64_t now = esp_timer_get_time();
    if (s_lockout_until_us <= now) return 0;
    return (uint32_t)((s_lockout_until_us - now + 999999LL) / 1000000LL);
}

static esp_err_t save_vault_locked(void)
{
    vault_blob_t *blob = calloc(1, sizeof(*blob));
    if (!blob) return ESP_ERR_NO_MEM;

    memcpy(blob->salt, s_salt, VAULT_SALT_BYTES);
    esp_fill_random(blob->iv, VAULT_IV_BYTES);
    size_t plain_size = offsetof(vault_plain_t, entries) + (size_t)s_plain.count * sizeof(vault_entry_t);
    blob->cipher_len = (uint32_t)plain_size;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, s_key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, plain_size,
                                       blob->iv, VAULT_IV_BYTES,
                                       (const unsigned char *)VAULT_AAD, strlen(VAULT_AAD),
                                       (const unsigned char *)&s_plain, blob->cipher,
                                       VAULT_TAG_BYTES, blob->tag);
    }
    mbedtls_gcm_free(&gcm);
    if (rc != 0) {
        mbedtls_platform_zeroize(blob, sizeof(*blob));
        free(blob);
        return ESP_FAIL;
    }

    size_t store_size = offsetof(vault_blob_t, cipher) + plain_size;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_blob(nvs, "blob", blob, store_size);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    mbedtls_platform_zeroize(blob, sizeof(*blob));
    free(blob);
    return err;
}

static esp_err_t read_req_body(httpd_req_t *req, char *buf, size_t max_len)
{
    if (req->content_len == 0 || req->content_len >= max_len) return ESP_ERR_INVALID_SIZE;
    size_t received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, buf + received, req->content_len - received);
        if (n <= 0) return ESP_FAIL;
        received += (size_t)n;
    }
    buf[received] = '\0';
    return ESP_OK;
}

/* Simple line-based payload parser: "KEY\tVALUE\n" avoids heavy JSON parsing on embedded RAM. */
static bool extract_field(const char *body, const char *key, char *out, size_t out_cap)
{
    size_t klen = strlen(key);
    const char *p = body;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t line_len = eol ? (size_t)(eol - p) : strlen(p);
        if (line_len > klen + 1 && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t vlen = line_len - (klen + 1);
            if (vlen >= out_cap) vlen = out_cap - 1;
            memcpy(out, p + klen + 1, vlen);
            out[vlen] = '\0';
            return true;
        }
        if (!eol) break;
        p = eol + 1;
    }
    out[0] = '\0';
    return false;
}

static void json_escape(const char *in, char *out, size_t cap)
{
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 6 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '"' || c == '\\') {
            out[j++] = '\\';
            out[j++] = (char)c;
        } else if (c < 0x20) {
            out[j++] = ' ';
        } else {
            out[j++] = (char)c;
        }
    }
    out[j] = '\0';
}

static bool char_key(unsigned char c, uint8_t *usage, uint8_t *modifier)
{
    *modifier = 0;
    if (c >= 'a' && c <= 'z') { *usage = (uint8_t)(0x04 + c - 'a'); return true; }
    if (c >= 'A' && c <= 'Z') { *usage = (uint8_t)(0x04 + c - 'A'); *modifier = 2; return true; }
    if (c >= '1' && c <= '9') { *usage = (uint8_t)(0x1e + c - '1'); return true; }
    if (c == '0') { *usage = 0x27; return true; }
    switch (c) {
        case ' ': *usage = 0x2c; break;
        case '\n': *usage = 0x28; break;
        case '\t': *usage = 0x2b; break;
        case '-': *usage = 0x2d; break;
        case '_': *usage = 0x2d; *modifier = 2; break;
        case '=': *usage = 0x2e; break;
        case '+': *usage = 0x2e; *modifier = 2; break;
        case '[': *usage = 0x2f; break;
        case '{': *usage = 0x2f; *modifier = 2; break;
        case ']': *usage = 0x30; break;
        case '}': *usage = 0x30; *modifier = 2; break;
        case '\\': *usage = 0x31; break;
        case '|': *usage = 0x31; *modifier = 2; break;
        case ';': *usage = 0x33; break;
        case ':': *usage = 0x33; *modifier = 2; break;
        case '\'': *usage = 0x34; break;
        case '"': *usage = 0x34; *modifier = 2; break;
        case '`': *usage = 0x35; break;
        case '~': *usage = 0x35; *modifier = 2; break;
        case ',': *usage = 0x36; break;
        case '<': *usage = 0x36; *modifier = 2; break;
        case '.': *usage = 0x37; break;
        case '>': *usage = 0x37; *modifier = 2; break;
        case '/': *usage = 0x38; break;
        case '?': *usage = 0x38; *modifier = 2; break;
        case '!': *usage = 0x1e; *modifier = 2; break;
        case '@': *usage = 0x1f; *modifier = 2; break;
        case '#': *usage = 0x20; *modifier = 2; break;
        case '$': *usage = 0x21; *modifier = 2; break;
        case '%': *usage = 0x22; *modifier = 2; break;
        case '^': *usage = 0x23; *modifier = 2; break;
        case '&': *usage = 0x24; *modifier = 2; break;
        case '*': *usage = 0x25; *modifier = 2; break;
        case '(': *usage = 0x26; *modifier = 2; break;
        case ')': *usage = 0x27; *modifier = 2; break;
        default: return false;
    }
    return true;
}

typedef struct {
    char text[AIRKEYS_VAULT_ID_MAX + AIRKEYS_VAULT_SECRET_MAX + 4];
    uint32_t gen;
} vault_type_job_t;

static void type_job_task(void *arg)
{
    vault_type_job_t *job = (vault_type_job_t *)arg;
    for (size_t i = 0; job->text[i] && s_type_gen == job->gen; i++) {
        uint8_t usage = 0, mod = 0;
        if (!char_key((unsigned char)job->text[i], &usage, &mod)) continue;
        airkeys_keyboard_report_t down = { .modifiers = mod, .keys = { usage } };
        (void)airkeys_usb_hid_keyboard(&down);
        vTaskDelay(pdMS_TO_TICKS(15));
        airkeys_keyboard_report_t up;
        airkeys_keyboard_neutral(&up);
        (void)airkeys_usb_hid_keyboard(&up);
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    airkeys_keyboard_report_t neutral;
    airkeys_keyboard_neutral(&neutral);
    (void)airkeys_usb_hid_keyboard(&neutral);
    mbedtls_platform_zeroize(job, sizeof(*job));
    free(job);
    vTaskDelete(NULL);
}

static esp_err_t vault_status_handler(httpd_req_t *req)
{
    ensure_mutex();
    if (!s_mutex) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Unavailable");
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool configured = vault_exists_in_nvs();
    bool unlocked = s_unlocked;
    uint16_t count = unlocked ? s_plain.count : 0;
    uint32_t lock_rem = lockout_seconds_remaining();
    uint32_t fails = get_fail_count();
    xSemaphoreGive(s_mutex);

    char json[192];
    snprintf(json, sizeof(json),
             "{\"configured\":%s,\"unlocked\":%s,\"count\":%u,\"max\":%u,\"lockoutSec\":%u,\"fails\":%u}",
             configured ? "true" : "false", unlocked ? "true" : "false",
             (unsigned)count, (unsigned)AIRKEYS_VAULT_MAX_ENTRIES,
             (unsigned)lock_rem, (unsigned)fails);
    return send_json(req, json);
}

static esp_err_t vault_setup_handler(httpd_req_t *req)
{
    if (!check_vault_req(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    char body[128];
    if (read_req_body(req, body, sizeof(body)) != ESP_OK)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request");
    char pin[VAULT_PIN_MAX + 1] = {0};
    if (!extract_field(body, "pin", pin, sizeof(pin)) || strlen(pin) < VAULT_PIN_MIN) {
        mbedtls_platform_zeroize(body, sizeof(body));
        mbedtls_platform_zeroize(pin, sizeof(pin));
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "PIN must be at least 6 characters");
    }
    mbedtls_platform_zeroize(body, sizeof(body));

    ensure_mutex();
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (vault_exists_in_nvs()) {
        xSemaphoreGive(s_mutex);
        mbedtls_platform_zeroize(pin, sizeof(pin));
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Vault already exists");
    }

    esp_fill_random(s_salt, VAULT_SALT_BYTES);
    esp_err_t err = pbkdf2_sha256(pin, s_salt, s_key);
    mbedtls_platform_zeroize(pin, sizeof(pin));
    if (err == ESP_OK) {
        memset(&s_plain, 0, sizeof(s_plain));
        s_plain.magic = VAULT_MAGIC;
        s_plain.version = VAULT_VERSION;
        s_plain.count = 0;
        s_plain.next_id = 1;
        err = save_vault_locked();
    }
    if (err == ESP_OK) {
        s_unlocked = true;
        s_last_activity_us = esp_timer_get_time();
        set_fail_count(0);
        s_lockout_until_us = 0;
    } else {
        lock_locked();
    }
    xSemaphoreGive(s_mutex);
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Setup failed");
    return send_json(req, "{\"ok\":true,\"unlocked\":true}");
}

static esp_err_t vault_unlock_handler(httpd_req_t *req)
{
    if (!check_vault_req(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    char body[128];
    if (read_req_body(req, body, sizeof(body)) != ESP_OK)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request");
    char pin[VAULT_PIN_MAX + 1] = {0};
    bool has_pin = extract_field(body, "pin", pin, sizeof(pin));
    mbedtls_platform_zeroize(body, sizeof(body));
    if (!has_pin || strlen(pin) < VAULT_PIN_MIN) {
        mbedtls_platform_zeroize(pin, sizeof(pin));
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid PIN");
    }

    ensure_mutex();
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    uint32_t lock_rem = lockout_seconds_remaining();
    if (lock_rem > 0) {
        xSemaphoreGive(s_mutex);
        mbedtls_platform_zeroize(pin, sizeof(pin));
        char msg[64];
        snprintf(msg, sizeof(msg), "{\"error\":\"locked_out\",\"lockoutSec\":%u}", (unsigned)lock_rem);
        httpd_resp_set_status(req, "429 Too Many Requests");
        return send_json(req, msg);
    }

    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK) {
        xSemaphoreGive(s_mutex);
        mbedtls_platform_zeroize(pin, sizeof(pin));
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Vault not configured");
    }
    vault_blob_t *blob = calloc(1, sizeof(*blob));
    if (!blob) {
        nvs_close(nvs);
        xSemaphoreGive(s_mutex);
        mbedtls_platform_zeroize(pin, sizeof(pin));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No memory");
    }
    size_t blob_len = sizeof(*blob);
    esp_err_t err = nvs_get_blob(nvs, "blob", blob, &blob_len);
    nvs_close(nvs);

    if (err != ESP_OK || blob_len < offsetof(vault_blob_t, cipher) ||
        blob->cipher_len > sizeof(vault_plain_t) ||
        blob_len != offsetof(vault_blob_t, cipher) + blob->cipher_len) {
        free(blob);
        xSemaphoreGive(s_mutex);
        mbedtls_platform_zeroize(pin, sizeof(pin));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Corrupt vault");
    }

    uint8_t candidate_key[VAULT_KEY_BYTES];
    err = pbkdf2_sha256(pin, blob->salt, candidate_key);
    mbedtls_platform_zeroize(pin, sizeof(pin));

    vault_plain_t *plain = calloc(1, sizeof(*plain));
    if (!plain || err != ESP_OK) {
        mbedtls_platform_zeroize(candidate_key, sizeof(candidate_key));
        free(plain);
        free(blob);
        xSemaphoreGive(s_mutex);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Crypto error");
    }

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, candidate_key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_auth_decrypt(&gcm, blob->cipher_len,
                                      blob->iv, VAULT_IV_BYTES,
                                      (const unsigned char *)VAULT_AAD, strlen(VAULT_AAD),
                                      blob->tag, VAULT_TAG_BYTES,
                                      blob->cipher, (unsigned char *)plain);
    }
    mbedtls_gcm_free(&gcm);
    free(blob);

    if (rc != 0 || plain->magic != VAULT_MAGIC || plain->count > AIRKEYS_VAULT_MAX_ENTRIES) {
        mbedtls_platform_zeroize(candidate_key, sizeof(candidate_key));
        mbedtls_platform_zeroize(plain, sizeof(*plain));
        free(plain);

        uint32_t fails = get_fail_count() + 1;
        set_fail_count(fails);
        uint32_t wait_s = 0;
        if (fails >= 6) wait_s = 300;
        else if (fails == 5) wait_s = 120;
        else if (fails == 4) wait_s = 30;
        else if (fails == 3) wait_s = 10;
        if (wait_s > 0) s_lockout_until_us = esp_timer_get_time() + (int64_t)wait_s * 1000000LL;
        xSemaphoreGive(s_mutex);
        ESP_LOGW(TAG, "Vault unlock failed (attempt %u, lockout=%us)", (unsigned)fails, (unsigned)wait_s);
        char msg[80];
        snprintf(msg, sizeof(msg), "{\"error\":\"wrong_pin\",\"fails\":%u,\"lockoutSec\":%u}",
                 (unsigned)fails, (unsigned)wait_s);
        httpd_resp_set_status(req, "403 Forbidden");
        return send_json(req, msg);
    }

    memcpy(s_key, candidate_key, VAULT_KEY_BYTES);
    memcpy(&s_plain, plain, sizeof(s_plain));
    mbedtls_platform_zeroize(candidate_key, sizeof(candidate_key));
    mbedtls_platform_zeroize(plain, sizeof(*plain));
    free(plain);
    /* Re-read salt from NVS blob? Keep salt in s_salt via NVS when saving. */
    nvs_handle_t nvs2;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs2) == ESP_OK) {
        vault_blob_t *b2 = calloc(1, sizeof(*b2));
        if (b2) {
            size_t l2 = sizeof(*b2);
            if (nvs_get_blob(nvs2, "blob", b2, &l2) == ESP_OK) memcpy(s_salt, b2->salt, VAULT_SALT_BYTES);
            free(b2);
        }
        nvs_close(nvs2);
    }

    s_unlocked = true;
    s_last_activity_us = esp_timer_get_time();
    set_fail_count(0);
    s_lockout_until_us = 0;
    xSemaphoreGive(s_mutex);
    return send_json(req, "{\"ok\":true,\"unlocked\":true}");
}

static esp_err_t vault_lock_handler(httpd_req_t *req)
{
    if (!check_vault_req(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    airkeys_vault_lock();
    return send_json(req, "{\"ok\":true,\"unlocked\":false}");
}

static esp_err_t vault_list_handler(httpd_req_t *req)
{
    if (!check_vault_req(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    ensure_mutex();
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (!s_unlocked) {
        xSemaphoreGive(s_mutex);
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Vault locked");
    }
    s_last_activity_us = esp_timer_get_time();

    size_t cap = 64 + (size_t)s_plain.count * 300;
    char *json = malloc(cap);
    if (!json) {
        xSemaphoreGive(s_mutex);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No memory");
    }
    size_t pos = (size_t)snprintf(json, cap, "{\"entries\":[");
    for (uint16_t i = 0; i < s_plain.count; i++) {
        const vault_entry_t *e = &s_plain.entries[i];
        char esc_label[AIRKEYS_VAULT_LABEL_MAX * 2 + 2];
        char esc_id[AIRKEYS_VAULT_ID_MAX * 2 + 2];
        json_escape(e->label, esc_label, sizeof(esc_label));
        json_escape(e->identifier, esc_id, sizeof(esc_id));
        const char *cat = e->category == AIRKEYS_VAULT_CAT_EMAIL ? "email" :
                          e->category == AIRKEYS_VAULT_CAT_PHONE ? "phone" :
                          e->category == AIRKEYS_VAULT_CAT_OTHER ? "other" : "login";
        int written = snprintf(json + pos, cap - pos,
                               "%s{\"id\":%u,\"category\":\"%s\",\"label\":\"%s\",\"identifier\":\"%s\",\"hasSecret\":%s}",
                               i ? "," : "", (unsigned)e->id, cat, esc_label, esc_id,
                               e->secret[0] ? "true" : "false");
        if (written < 0 || pos + (size_t)written + 3 >= cap) break;
        pos += (size_t)written;
    }
    snprintf(json + pos, cap - pos, "]}");
    xSemaphoreGive(s_mutex);
    esp_err_t res = send_json(req, json);
    free(json);
    return res;
}

static esp_err_t vault_add_handler(httpd_req_t *req)
{
    if (!check_vault_req(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    char body[256];
    if (read_req_body(req, body, sizeof(body)) != ESP_OK)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request");

    vault_entry_t entry = {0};
    char cat[16] = {0};
    (void)extract_field(body, "category", cat, sizeof(cat));
    if (strcmp(cat, "email") == 0) entry.category = AIRKEYS_VAULT_CAT_EMAIL;
    else if (strcmp(cat, "phone") == 0) entry.category = AIRKEYS_VAULT_CAT_PHONE;
    else if (strcmp(cat, "other") == 0) entry.category = AIRKEYS_VAULT_CAT_OTHER;
    else entry.category = AIRKEYS_VAULT_CAT_LOGIN;

    (void)extract_field(body, "label", entry.label, sizeof(entry.label));
    (void)extract_field(body, "identifier", entry.identifier, sizeof(entry.identifier));
    (void)extract_field(body, "secret", entry.secret, sizeof(entry.secret));
    mbedtls_platform_zeroize(body, sizeof(body));

    if (!entry.label[0] || (!entry.identifier[0] && !entry.secret[0])) {
        mbedtls_platform_zeroize(&entry, sizeof(entry));
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Label and at least one field required");
    }

    ensure_mutex();
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (!s_unlocked) {
        xSemaphoreGive(s_mutex);
        mbedtls_platform_zeroize(&entry, sizeof(entry));
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Vault locked");
    }
    if (s_plain.count >= AIRKEYS_VAULT_MAX_ENTRIES) {
        xSemaphoreGive(s_mutex);
        mbedtls_platform_zeroize(&entry, sizeof(entry));
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Vault full (max 24)");
    }

    entry.id = s_plain.next_id++;
    s_plain.entries[s_plain.count++] = entry;
    esp_err_t err = save_vault_locked();
    if (err != ESP_OK) s_plain.count--;
    s_last_activity_us = esp_timer_get_time();
    xSemaphoreGive(s_mutex);
    mbedtls_platform_zeroize(&entry, sizeof(entry));
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Save failed");
    return send_json(req, "{\"ok\":true}");
}

static esp_err_t vault_delete_handler(httpd_req_t *req)
{
    if (!check_vault_req(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    char body[64];
    if (read_req_body(req, body, sizeof(body)) != ESP_OK)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request");
    char id_str[16] = {0};
    if (!extract_field(body, "id", id_str, sizeof(id_str)))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing id");
    uint32_t id = (uint32_t)strtoul(id_str, NULL, 10);

    ensure_mutex();
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (!s_unlocked) {
        xSemaphoreGive(s_mutex);
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Vault locked");
    }
    int found = -1;
    for (uint16_t i = 0; i < s_plain.count; i++) {
        if (s_plain.entries[i].id == id) { found = (int)i; break; }
    }
    if (found < 0) {
        xSemaphoreGive(s_mutex);
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
    }
    mbedtls_platform_zeroize(&s_plain.entries[found], sizeof(vault_entry_t));
    for (uint16_t i = (uint16_t)found; i + 1 < s_plain.count; i++) {
        s_plain.entries[i] = s_plain.entries[i + 1];
    }
    s_plain.count--;
    mbedtls_platform_zeroize(&s_plain.entries[s_plain.count], sizeof(vault_entry_t));
    esp_err_t err = save_vault_locked();
    s_last_activity_us = esp_timer_get_time();
    xSemaphoreGive(s_mutex);
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Save failed");
    return send_json(req, "{\"ok\":true}");
}

static esp_err_t vault_type_handler(httpd_req_t *req)
{
    if (!check_vault_req(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    char body[64];
    if (read_req_body(req, body, sizeof(body)) != ESP_OK)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request");
    char id_str[16] = {0}, mode[16] = {0};
    if (!extract_field(body, "id", id_str, sizeof(id_str)) ||
        !extract_field(body, "mode", mode, sizeof(mode))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing id or mode");
    }
    uint32_t id = (uint32_t)strtoul(id_str, NULL, 10);

    vault_type_job_t *job = calloc(1, sizeof(*job));
    if (!job) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No memory");

    ensure_mutex();
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (!s_unlocked) {
        xSemaphoreGive(s_mutex);
        free(job);
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Vault locked");
    }
    const vault_entry_t *found = NULL;
    for (uint16_t i = 0; i < s_plain.count; i++) {
        if (s_plain.entries[i].id == id) { found = &s_plain.entries[i]; break; }
    }
    if (!found) {
        xSemaphoreGive(s_mutex);
        free(job);
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
    }
    s_last_activity_us = esp_timer_get_time();

    if (strcmp(mode, "user") == 0) {
        snprintf(job->text, sizeof(job->text), "%s", found->identifier);
    } else if (strcmp(mode, "pass") == 0) {
        snprintf(job->text, sizeof(job->text), "%s", found->secret);
    } else if (strcmp(mode, "both") == 0) {
        snprintf(job->text, sizeof(job->text), "%s\t%s", found->identifier, found->secret);
    } else if (strcmp(mode, "login") == 0) {
        snprintf(job->text, sizeof(job->text), "%s\t%s\n", found->identifier, found->secret);
    } else {
        xSemaphoreGive(s_mutex);
        free(job);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid mode");
    }
    job->gen = ++s_type_gen;
    xSemaphoreGive(s_mutex);

    if (!job->text[0]) {
        free(job);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Field empty");
    }
    (void)airkeys_macro_cancel();
    if (xTaskCreate(type_job_task, "airkeys_vault_type", 3072, job, 4, NULL) != pdPASS) {
        mbedtls_platform_zeroize(job, sizeof(*job));
        free(job);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Type busy");
    }
    return send_json(req, "{\"ok\":true}");
}

static esp_err_t vault_wipe_handler(httpd_req_t *req)
{
    if (!check_vault_req(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
    if (!boot_button_held())
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Hold BOOT while erasing Vault");
    airkeys_vault_wipe_nvs();
    set_fail_count(0);
    s_lockout_until_us = 0;
    return send_json(req, "{\"ok\":true,\"wiped\":true}");
}

esp_err_t airkeys_vault_register(httpd_handle_t server)
{
    ensure_mutex();
    if (!s_lock_task_started) {
        if (xTaskCreate(auto_lock_task, "airkeys_vault_lock", 2048, NULL, 2, NULL) == pdPASS) {
            s_lock_task_started = true;
        }
    }
    const httpd_uri_t uris[] = {
        { .uri = "/api/vault/status", .method = HTTP_GET, .handler = vault_status_handler },
        { .uri = "/api/vault/setup",  .method = HTTP_POST, .handler = vault_setup_handler },
        { .uri = "/api/vault/unlock", .method = HTTP_POST, .handler = vault_unlock_handler },
        { .uri = "/api/vault/lock",   .method = HTTP_POST, .handler = vault_lock_handler },
        { .uri = "/api/vault/list",   .method = HTTP_GET, .handler = vault_list_handler },
        { .uri = "/api/vault/add",    .method = HTTP_POST, .handler = vault_add_handler },
        { .uri = "/api/vault/delete", .method = HTTP_POST, .handler = vault_delete_handler },
        { .uri = "/api/vault/type",   .method = HTTP_POST, .handler = vault_type_handler },
        { .uri = "/api/vault/wipe",   .method = HTTP_POST, .handler = vault_wipe_handler },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        esp_err_t err = httpd_register_uri_handler(server, &uris[i]);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}
