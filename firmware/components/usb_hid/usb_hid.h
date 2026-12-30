#ifndef AIRKEYS_USB_HID_H
#define AIRKEYS_USB_HID_H
#include <stdbool.h>
#include "mode_actions.h"
typedef enum { AIRKEYS_HID_KEYBOARD, AIRKEYS_HID_MOUSE, AIRKEYS_HID_CONSUMER, AIRKEYS_HID_GAMEPAD } airkeys_hid_kind_t;
typedef enum { AIRKEYS_USB_HOST_DETACHED, AIRKEYS_USB_HOST_AWAKE, AIRKEYS_USB_HOST_SUSPENDED } airkeys_usb_host_state_t;
bool airkeys_usb_hid_init(void);
bool airkeys_usb_hid_keyboard(const airkeys_keyboard_report_t *report);
bool airkeys_usb_hid_mouse(const airkeys_mouse_report_t *report);
bool airkeys_usb_hid_consumer(uint16_t usage);
bool airkeys_usb_hid_gamepad(uint8_t player, const airkeys_gamepad_report_t *report);
void airkeys_usb_hid_release_all(void);
bool airkeys_usb_hid_is_suspended(void);
bool airkeys_usb_hid_wake_host(void);
uint8_t airkeys_usb_hid_lock_leds(void);
airkeys_usb_host_state_t airkeys_usb_hid_host_state(void);
#endif
