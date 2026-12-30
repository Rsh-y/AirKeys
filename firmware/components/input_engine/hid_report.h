#ifndef AIRKEYS_HID_REPORT_H
#define AIRKEYS_HID_REPORT_H
#include <stdint.h>
typedef struct { uint8_t modifiers, reserved, keys[6]; } airkeys_keyboard_report_t;
typedef struct { uint8_t buttons; int16_t x, y; int8_t wheel, pan; } airkeys_mouse_report_t;
static inline void airkeys_keyboard_neutral(airkeys_keyboard_report_t *r) {
    r->modifiers = 0; r->reserved = 0; for (unsigned i=0;i<6;i++) r->keys[i]=0;
}
static inline void airkeys_mouse_neutral(airkeys_mouse_report_t *r) {
    r->buttons = 0; r->x = r->y = 0; r->wheel = r->pan = 0;
}
#endif
