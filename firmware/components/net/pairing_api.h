#pragma once

#include "esp_err.h"
#include "esp_http_server.h"
#include "session.h"
#include <stdint.h>

esp_err_t airkeys_pairing_api_register(httpd_handle_t server);
bool airkeys_pairing_authenticate(airkeys_session_t *session, const uint8_t server_nonce[16],
    const uint8_t client_nonce[16], const uint8_t proof[32], uint32_t *roles);
