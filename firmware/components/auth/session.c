#include "session.h"

#include <string.h>
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"

static void secure_zero(void *buffer, size_t length)
{
    mbedtls_platform_zeroize(buffer, length);
}

static const mbedtls_md_info_t *sha256_info(void)
{
    return mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
}

static esp_err_t hmac_sha256(const uint8_t key[AIRKEYS_TOKEN_BYTES], const uint8_t *input,
    size_t input_len, uint8_t out[AIRKEYS_SESSION_KEY_BYTES])
{
    const mbedtls_md_info_t *info = sha256_info();
    if (!info || mbedtls_md_hmac(info, key, AIRKEYS_TOKEN_BYTES, input, input_len, out) != 0) return ESP_FAIL;
    return ESP_OK;
}

esp_err_t airkeys_token_hash(const uint8_t token[AIRKEYS_TOKEN_BYTES], uint8_t out[AIRKEYS_TOKEN_BYTES])
{
    if (!token || !out) return ESP_ERR_INVALID_ARG;
    const mbedtls_md_info_t *info = sha256_info();
    if (!info || mbedtls_md(info, token, AIRKEYS_TOKEN_BYTES, out) != 0) return ESP_FAIL;
    return ESP_OK;
}

static esp_err_t make_domain_proof(const char *domain, const uint8_t token_hash[AIRKEYS_TOKEN_BYTES],
    const uint8_t server_nonce[AIRKEYS_NONCE_BYTES], const uint8_t client_nonce[AIRKEYS_NONCE_BYTES],
    uint8_t out[AIRKEYS_SESSION_KEY_BYTES])
{
    if (!domain || !token_hash || !server_nonce || !client_nonce || !out) return ESP_ERR_INVALID_ARG;
    uint8_t message[32 + AIRKEYS_NONCE_BYTES * 2];
    size_t domain_len = strlen(domain);
    if (domain_len > 32) return ESP_ERR_INVALID_SIZE;
    memcpy(message, domain, domain_len);
    memcpy(message + domain_len, server_nonce, AIRKEYS_NONCE_BYTES);
    memcpy(message + domain_len + AIRKEYS_NONCE_BYTES, client_nonce, AIRKEYS_NONCE_BYTES);
    esp_err_t err = hmac_sha256(token_hash, message, domain_len + AIRKEYS_NONCE_BYTES * 2, out);
    secure_zero(message, sizeof(message));
    return err;
}

esp_err_t airkeys_auth_proof(const uint8_t token_hash[AIRKEYS_TOKEN_BYTES],
    const uint8_t server_nonce[AIRKEYS_NONCE_BYTES], const uint8_t client_nonce[AIRKEYS_NONCE_BYTES],
    uint8_t out[AIRKEYS_SESSION_KEY_BYTES])
{
    return make_domain_proof("AirKeys auth v1", token_hash, server_nonce, client_nonce, out);
}

static bool constant_time_equal(const uint8_t *a, const uint8_t *b, size_t length)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < length; ++i) diff |= a[i] ^ b[i];
    return diff == 0;
}

esp_err_t airkeys_session_open(airkeys_session_t *session, const uint8_t token_hash[AIRKEYS_TOKEN_BYTES],
    const uint8_t server_nonce[AIRKEYS_NONCE_BYTES], const uint8_t client_nonce[AIRKEYS_NONCE_BYTES],
    const uint8_t proof[AIRKEYS_SESSION_KEY_BYTES])
{
    if (!session) return ESP_ERR_INVALID_ARG;
    airkeys_session_close(session);
    if (!token_hash || !server_nonce || !client_nonce || !proof) return ESP_ERR_INVALID_ARG;
    uint8_t expected[AIRKEYS_SESSION_KEY_BYTES];
    esp_err_t err = airkeys_auth_proof(token_hash, server_nonce, client_nonce, expected);
    if (err != ESP_OK) return err;
    if (!constant_time_equal(expected, proof, sizeof(expected))) {
        secure_zero(expected, sizeof(expected));
        return ESP_ERR_INVALID_CRC;
    }
    secure_zero(expected, sizeof(expected));
    uint8_t secret[AIRKEYS_SESSION_KEY_BYTES];
    err = make_domain_proof("AirKeys session v1", token_hash, server_nonce, client_nonce, secret);
    if (err != ESP_OK) {
        secure_zero(secret, sizeof(secret));
        airkeys_session_close(session);
        return err;
    }
    static const char rx_domain[] = "AirKeys c2s v1";
    static const char tx_domain[] = "AirKeys s2c v1";
    err = hmac_sha256(secret, (const uint8_t *)rx_domain, sizeof(rx_domain) - 1, session->rx_key);
    if (err == ESP_OK) err = hmac_sha256(secret, (const uint8_t *)tx_domain, sizeof(tx_domain) - 1, session->tx_key);
    secure_zero(secret, sizeof(secret));
    if (err != ESP_OK) {
        airkeys_session_close(session);
        return err;
    }
    session->rx_counter = 1;
    session->tx_counter = 1;
    session->active = true;
    return ESP_OK;
}

static void write_u32_be(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static uint32_t read_u32_be(const uint8_t *in)
{
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) | ((uint32_t)in[2] << 8) | in[3];
}

bool airkeys_session_verify(airkeys_session_t *session, const uint8_t *frame, size_t frame_len,
    uint8_t *verified_frame, size_t verified_capacity, size_t *verified_len)
{
    if (!session || !session->active || !frame || !verified_frame || !verified_len ||
        frame_len < AIRKEYS_SESSION_OVERHEAD || frame_len > AIRKEYS_SESSION_OVERHEAD + AIRKEYS_SESSION_MAX_PAYLOAD ||
        verified_capacity < frame_len - AIRKEYS_SESSION_TAG_BYTES) return false;
    uint32_t counter = read_u32_be(frame + 1);
    if (counter == 0 || counter != session->rx_counter) return false;
    size_t authenticated_len = frame_len - AIRKEYS_SESSION_TAG_BYTES;
    uint8_t tag[AIRKEYS_SESSION_KEY_BYTES];
    if (hmac_sha256(session->rx_key, frame, authenticated_len, tag) != ESP_OK) {
        secure_zero(tag, sizeof(tag));
        return false;
    }
    bool valid = constant_time_equal(tag, frame + authenticated_len, AIRKEYS_SESSION_TAG_BYTES);
    secure_zero(tag, sizeof(tag));
    if (!valid) return false;
    memcpy(verified_frame, frame, authenticated_len);
    *verified_len = authenticated_len;
    if (session->rx_counter == UINT32_MAX) session->active = false;
    else session->rx_counter++;
    return true;
}

bool airkeys_session_sign(airkeys_session_t *session, uint8_t type, const uint8_t *payload, size_t payload_len,
    uint8_t *frame, size_t frame_capacity, size_t *frame_len)
{
    if (!session || !session->active || (!payload && payload_len) || !frame || !frame_len ||
        payload_len > AIRKEYS_SESSION_MAX_PAYLOAD || frame_capacity < AIRKEYS_SESSION_OVERHEAD + payload_len ||
        session->tx_counter == 0) return false;
    frame[0] = type;
    write_u32_be(frame + 1, session->tx_counter);
    if (payload_len) memcpy(frame + 5, payload, payload_len);
    size_t authenticated_len = 5 + payload_len;
    uint8_t tag[AIRKEYS_SESSION_KEY_BYTES];
    if (hmac_sha256(session->tx_key, frame, authenticated_len, tag) != ESP_OK) {
        secure_zero(tag, sizeof(tag));
        return false;
    }
    memcpy(frame + authenticated_len, tag, AIRKEYS_SESSION_TAG_BYTES);
    secure_zero(tag, sizeof(tag));
    *frame_len = authenticated_len + AIRKEYS_SESSION_TAG_BYTES;
    if (session->tx_counter == UINT32_MAX) session->active = false;
    else session->tx_counter++;
    return true;
}

void airkeys_session_close(airkeys_session_t *session)
{
    if (session) secure_zero(session, sizeof(*session));
}
