#include "mode_actions.h"
#include <string.h>

enum { MOD_LCTRL=0x01, MOD_LSHIFT=0x02, MOD_LALT=0x04, MOD_LGUI=0x08 };
enum { KEY_A=0x04, KEY_B=0x05, KEY_C=0x06, KEY_V=0x19, KEY_X=0x1b, KEY_Z=0x1d, KEY_TAB=0x2b,
       KEY_ESC=0x29, KEY_ENTER=0x28, KEY_SPACE=0x2c, KEY_RIGHT=0x4f, KEY_LEFT=0x50,
       KEY_DOWN=0x51, KEY_UP=0x52, KEY_HOME=0x4a, KEY_END=0x4d, KEY_F4=0x3d,
       KEY_D=0x07, KEY_F5=0x3e, KEY_F6=0x3f, KEY_F11=0x44 };
static bool chord(airkeys_key_chord_t *out, uint8_t modifiers, uint8_t usage) {
    out->modifiers=modifiers; out->usage=usage; return true;
}
bool airkeys_action_lookup(const char *name, airkeys_host_t host, airkeys_key_chord_t *out) {
    if (!name || !out) return false;
    if (!strcmp(name,"slide.next") || !strcmp(name,"tv.right")) return chord(out,0,KEY_RIGHT);
    if (!strcmp(name,"slide.previous") || !strcmp(name,"tv.left")) return chord(out,0,KEY_LEFT);
    if (!strcmp(name,"slide.start")) return chord(out,0,KEY_F5);
    if (!strcmp(name,"slide.start_current")) return chord(out,MOD_LSHIFT,KEY_F5);
    if (!strcmp(name,"slide.exit") || !strcmp(name,"tv.back")) return chord(out,0,KEY_ESC);
    if (!strcmp(name,"slide.blank")) return chord(out,0,KEY_B);
    if (!strcmp(name,"tv.up")) return chord(out,0,KEY_UP);
    if (!strcmp(name,"tv.down")) return chord(out,0,KEY_DOWN);
    if (!strcmp(name,"tv.ok")) return chord(out,0,KEY_ENTER);
    if (!strcmp(name,"tv.home")) return chord(out,0,KEY_HOME);
    if (!strcmp(name,"tv.menu")) return chord(out,0,KEY_F6);
    if (!strcmp(name,"app.switch")) return chord(out,host==AIRKEYS_HOST_MACOS?MOD_LGUI:MOD_LALT,KEY_TAB);
    if (!strcmp(name,"window.close")) return chord(out,host==AIRKEYS_HOST_MACOS?MOD_LGUI:MOD_LALT,KEY_F4);
    if (!strcmp(name,"desktop.show")) return chord(out,host==AIRKEYS_HOST_MACOS?0:MOD_LGUI,host==AIRKEYS_HOST_MACOS?KEY_F11:KEY_D);
    if (!strcmp(name,"edit.copy")) return chord(out,host==AIRKEYS_HOST_MACOS?MOD_LGUI:MOD_LCTRL,KEY_C);
    if (!strcmp(name,"edit.paste")) return chord(out,host==AIRKEYS_HOST_MACOS?MOD_LGUI:MOD_LCTRL,KEY_V);
    if (!strcmp(name,"edit.cut")) return chord(out,host==AIRKEYS_HOST_MACOS?MOD_LGUI:MOD_LCTRL,KEY_X);
    if (!strcmp(name,"edit.undo")) return chord(out,host==AIRKEYS_HOST_MACOS?MOD_LGUI:MOD_LCTRL,KEY_Z);
    if (!strcmp(name,"edit.select_all")) return chord(out,host==AIRKEYS_HOST_MACOS?MOD_LGUI:MOD_LCTRL,KEY_A);
    if (!strcmp(name,"type.enter")) return chord(out,0,KEY_ENTER);
    if (!strcmp(name,"type.space")) return chord(out,0,KEY_SPACE);
    return false;
}
bool airkeys_action_consumer_usage(const char *name, uint16_t *usage) {
    if (!name || !usage) return false;
    if (!strcmp(name,"tv.power")) *usage=0x0030;
    else if (!strcmp(name,"tv.guide")) *usage=0x008d;
    else if (!strcmp(name,"volume.up")) *usage=0x00e9;
    else if (!strcmp(name,"volume.down")) *usage=0x00ea;
    else if (!strcmp(name,"volume.mute")) *usage=0x00e2;
    else if (!strcmp(name,"media.play_pause")) *usage=0x00cd;
    else if (!strcmp(name,"media.next")) *usage=0x00b5;
    else if (!strcmp(name,"media.previous")) *usage=0x00b6;
    else if (!strcmp(name,"media.stop")) *usage=0x00b7;
    else return false;
    return true;
}
bool airkeys_action_report(const char *name, airkeys_host_t host, airkeys_keyboard_report_t *out) {
    airkeys_key_chord_t key;
    if (!out || !airkeys_action_lookup(name,host,&key) || key.usage==0) return false;
    airkeys_keyboard_neutral(out); out->modifiers=key.modifiers; out->keys[0]=key.usage; return true;
}
void airkeys_gamepad_neutral(airkeys_gamepad_report_t *out) {
    if (!out) return;
    memset(out,0,sizeof(*out)); out->hat=8; /* HID hat value 8 means centered. */
}
