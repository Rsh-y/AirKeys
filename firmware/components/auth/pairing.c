#include "session.h"

#include <stdlib.h>
#include <string.h>
#include "esp_random.h"
#include "mbedtls/ecdh.h"
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"

struct airkeys_pairing {
    mbedtls_ecdh_context context;
    bool active;
};

static int random_bytes(void *context, unsigned char *output, size_t length)
{
    (void)context;
    esp_fill_random(output, length);
    return 0;
}

static esp_err_t pairing_hmac(const uint8_t key[32], const char *domain, const uint8_t client_nonce[16],
    const uint8_t server_nonce[16], uint8_t output[32])
{
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    uint8_t message[64];
    size_t domain_length = strlen(domain);
    if (!info || domain_length > 32) return ESP_ERR_INVALID_ARG;
    memcpy(message, domain, domain_length);
    memcpy(message + domain_length, client_nonce, 16);
    memcpy(message + domain_length + 16, server_nonce, 16);
    int result = mbedtls_md_hmac(info, key, 32, message, domain_length + 32, output);
    mbedtls_platform_zeroize(message, sizeof(message));
    return result == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t airkeys_pairing_start(airkeys_pairing_t **out, uint8_t public_key[32])
{
    if (!out || !public_key) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    airkeys_pairing_t *pairing = calloc(1, sizeof(*pairing));
    if (!pairing) return ESP_ERR_NO_MEM;
    mbedtls_ecdh_init(&pairing->context);
    int result = mbedtls_ecdh_setup(&pairing->context, MBEDTLS_ECP_DP_CURVE25519);
    size_t public_length = 0;
    if (result == 0) result = mbedtls_ecdh_make_public(&pairing->context, &public_length,
        public_key, 32, random_bytes, NULL);
    if (result != 0 || public_length != 32) {
        mbedtls_ecdh_free(&pairing->context);
        mbedtls_platform_zeroize(pairing, sizeof(*pairing));
        free(pairing);
        return ESP_FAIL;
    }
    pairing->active = true;
    *out = pairing;
    return ESP_OK;
}

esp_err_t airkeys_pairing_finish(airkeys_pairing_t *pairing, const uint8_t peer_public_key[32], uint8_t shared_secret[32])
{
    if (!pairing || !pairing->active || !peer_public_key || !shared_secret) return ESP_ERR_INVALID_ARG;
    int result = mbedtls_ecdh_read_public(&pairing->context, peer_public_key, 32);
    size_t secret_length = 0;
    if (result == 0) result = mbedtls_ecdh_calc_secret(&pairing->context, &secret_length,
        shared_secret, 32, random_bytes, NULL);
    pairing->active = false;
    if (result != 0 || secret_length != 32) {
        mbedtls_platform_zeroize(shared_secret, 32);
        return ESP_FAIL;
    }
    uint8_t aggregate = 0;
    for (size_t i = 0; i < 32; ++i) aggregate |= shared_secret[i];
    if (aggregate == 0) {
        mbedtls_platform_zeroize(shared_secret, 32);
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

void airkeys_pairing_free(airkeys_pairing_t *pairing)
{
    if (!pairing) return;
    mbedtls_ecdh_free(&pairing->context);
    mbedtls_platform_zeroize(pairing, sizeof(*pairing));
    free(pairing);
}

esp_err_t airkeys_pairing_token(const uint8_t shared_secret[32], const uint8_t client_nonce[16],
    const uint8_t server_nonce[16], uint8_t token[32])
{
    if (!shared_secret || !client_nonce || !server_nonce || !token) return ESP_ERR_INVALID_ARG;
    return pairing_hmac(shared_secret, "AirKeys token v1", client_nonce, server_nonce, token);
}

esp_err_t airkeys_pairing_code(const uint8_t shared_secret[32], const uint8_t client_nonce[16],
    const uint8_t server_nonce[16], uint32_t *six_digit_code)
{
    if (!shared_secret || !client_nonce || !server_nonce || !six_digit_code) return ESP_ERR_INVALID_ARG;
    uint8_t digest[32];
    esp_err_t err = pairing_hmac(shared_secret, "AirKeys compare v1", client_nonce, server_nonce, digest);
    if (err == ESP_OK) {
        uint32_t value = ((uint32_t)digest[0] << 24) | ((uint32_t)digest[1] << 16) |
            ((uint32_t)digest[2] << 8) | digest[3];
        *six_digit_code = value % 1000000u;
    }
    mbedtls_platform_zeroize(digest, sizeof(digest));
    return err;
}
