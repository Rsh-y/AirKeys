#pragma once

#include <stdbool.h>
#include "esp_err.h"

#define AIRKEYS_THERMAL_WARN_C 80.0f
#define AIRKEYS_THERMAL_HOT_C 92.0f
#define AIRKEYS_THERMAL_CRITICAL_C 95.0f

typedef struct {
    bool available;
    float temp_c;
    float peak_c;
    float warn_c;
    float shutdown_c;
    unsigned hot_streak;
} airkeys_thermal_status_t;

esp_err_t airkeys_thermal_start(void);
void airkeys_thermal_get_status(airkeys_thermal_status_t *out);
const char *airkeys_thermal_status_label(const airkeys_thermal_status_t *status);
