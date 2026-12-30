#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    char ssid[33];
    uint8_t channel;
    uint8_t password_len;
    bool pw_changed;
    bool ap_started;
    uint32_t sta_connected_count;
    uint32_t sta_disconnected_count;
    uint8_t last_disconnect_reason;
    uint32_t ip_assigned_count;
    char last_ip[16];
} airkeys_net_diagnostics_t;

esp_err_t airkeys_net_start(void);
void airkeys_net_get_diagnostics(airkeys_net_diagnostics_t *out);
