#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_http_server.h"

enum {
    AIRKEYS_VAULT_MAX_ENTRIES = 24,
    AIRKEYS_VAULT_LABEL_MAX = 32,
    AIRKEYS_VAULT_ID_MAX = 64,
    AIRKEYS_VAULT_SECRET_MAX = 64,
};

typedef enum {
    AIRKEYS_VAULT_CAT_LOGIN = 0,
    AIRKEYS_VAULT_CAT_EMAIL = 1,
    AIRKEYS_VAULT_CAT_PHONE = 2,
    AIRKEYS_VAULT_CAT_OTHER = 3,
} airkeys_vault_category_t;

esp_err_t airkeys_vault_register(httpd_handle_t server);
void airkeys_vault_lock(void);
void airkeys_vault_wipe_nvs(void);
