#ifndef AIRKEYS_INPUT_DISPATCH_H
#define AIRKEYS_INPUT_DISPATCH_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mode_actions.h"

typedef uint32_t airkeys_roles_t;
enum {
    AIRKEYS_ROLE_KEYBOARD = 1u << 0,
    AIRKEYS_ROLE_TRACKPAD = 1u << 1,
    AIRKEYS_ROLE_PRESENTER = 1u << 2,
    AIRKEYS_ROLE_TV = 1u << 3,
    AIRKEYS_ROLE_GAMEPAD = 1u << 4,
    AIRKEYS_ROLE_MEDIA = 1u << 5,
    AIRKEYS_ROLE_MACROS = 1u << 6,
    AIRKEYS_ROLE_VAULT = 1u << 7,
    AIRKEYS_ROLE_ADMIN = 1u << 8,
};

typedef struct {
    uint32_t next_sequence;
    airkeys_roles_t roles;
    airkeys_keyboard_report_t held_keyboard;
    airkeys_gamepad_report_t gamepad[2];
    uint8_t mouse_buttons;
    bool gamepad_valid[2];
    uint8_t macro_status;
    bool active;
} airkeys_input_client_t;

/* Invoke only after transport authentication and role checks. Frames are v1: type:u8, seq:u32 BE, payload. */
void airkeys_input_client_init(airkeys_input_client_t *client, airkeys_roles_t roles);
bool airkeys_input_dispatch(airkeys_input_client_t *client, const uint8_t *frame, size_t length, airkeys_host_t host);
void airkeys_input_client_disconnect(airkeys_input_client_t *client);

#endif
