#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

enum {
    AIRKEYS_TOKEN_BYTES = 32,
    AIRKEYS_NONCE_BYTES = 16,
    AIRKEYS_SESSION_KEY_BYTES = 32,
    AIRKEYS_SESSION_TAG_BYTES = 8,
    AIRKEYS_SESSION_MAX_PAYLOAD = 240,
    AIRKEYS_SESSION_OVERHEAD = 13,
};

typedef struct {
    uint8_t rx_key[AIRKEYS_SESSION_KEY_BYTES];
    uint8_t tx_key[AIRKEYS_SESSION_KEY_BYTES];
    uint32_t rx_counter;
    uint32_t tx_counter;
    bool active;
} airkeys_session_t;

esp_err_t airkeys_token_hash(const uint8_t token[AIRKEYS_TOKEN_BYTES], uint8_t out[AIRKEYS_TOKEN_BYTES]);
esp_err_t airkeys_auth_proof(const uint8_t token_hash[AIRKEYS_TOKEN_BYTES],
    const uint8_t server_nonce[AIRKEYS_NONCE_BYTES], const uint8_t client_nonce[AIRKEYS_NONCE_BYTES],
    uint8_t out[AIRKEYS_SESSION_KEY_BYTES]);
esp_err_t airkeys_session_open(airkeys_session_t *session, const uint8_t token_hash[AIRKEYS_TOKEN_BYTES],
    const uint8_t server_nonce[AIRKEYS_NONCE_BYTES], const uint8_t client_nonce[AIRKEYS_NONCE_BYTES],
    const uint8_t proof[AIRKEYS_SESSION_KEY_BYTES]);
/* Verify MAC/counter and return the original authenticated header+payload bytes. */
bool airkeys_session_verify(airkeys_session_t *session, const uint8_t *frame, size_t frame_len,
    uint8_t *verified_frame, size_t verified_capacity, size_t *verified_len);
bool airkeys_session_sign(airkeys_session_t *session, uint8_t type, const uint8_t *payload, size_t payload_len,
    uint8_t *frame, size_t frame_capacity, size_t *frame_len);
void airkeys_session_close(airkeys_session_t *session);

typedef struct airkeys_pairing airkeys_pairing_t;
esp_err_t airkeys_pairing_start(airkeys_pairing_t **pairing, uint8_t public_key[32]);
esp_err_t airkeys_pairing_finish(airkeys_pairing_t *pairing, const uint8_t peer_public_key[32], uint8_t shared_secret[32]);
void airkeys_pairing_free(airkeys_pairing_t *pairing);
esp_err_t airkeys_pairing_token(const uint8_t shared_secret[32], const uint8_t client_nonce[16],
    const uint8_t server_nonce[16], uint8_t token[32]);
esp_err_t airkeys_pairing_code(const uint8_t shared_secret[32], const uint8_t client_nonce[16],
    const uint8_t server_nonce[16], uint32_t *six_digit_code);
