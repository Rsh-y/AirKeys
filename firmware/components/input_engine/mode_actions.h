#ifndef AIRKEYS_MODE_ACTIONS_H
#define AIRKEYS_MODE_ACTIONS_H
#include <stdbool.h>
#include <stdint.h>
#include "hid_report.h"
typedef enum { AIRKEYS_HOST_WINDOWS, AIRKEYS_HOST_MACOS, AIRKEYS_HOST_LINUX, AIRKEYS_HOST_ANDROID, AIRKEYS_HOST_CHROMEOS } airkeys_host_t;
typedef struct { uint8_t modifiers; uint8_t usage; } airkeys_key_chord_t;
typedef struct {
    uint32_t buttons;
    uint8_t hat;
    int16_t lx, ly, rx, ry;
    uint8_t lt, rt;
} airkeys_gamepad_report_t;

/* Translate a named UI action to a boot-keyboard chord for the selected host profile. */
bool airkeys_action_lookup(const char *name, airkeys_host_t host, airkeys_key_chord_t *out);
bool airkeys_action_report(const char *name, airkeys_host_t host, airkeys_keyboard_report_t *out);
bool airkeys_action_consumer_usage(const char *name, uint16_t *usage);
void airkeys_gamepad_neutral(airkeys_gamepad_report_t *out);
#endif
