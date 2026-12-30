#include <assert.h>
#include "../../firmware/components/input_engine/hid_report.h"
#include "../../firmware/components/input_engine/mode_actions.h"
int main(void) {
    airkeys_keyboard_report_t key = {.modifiers=255,.reserved=9,.keys={1,2,3,4,5,6}};
    airkeys_keyboard_neutral(&key);
    assert(key.modifiers == 0 && key.reserved == 0);
    for (unsigned i=0;i<6;i++) assert(key.keys[i] == 0);
    airkeys_mouse_report_t mouse = {.buttons=31,.x=5,.y=-3,.wheel=1,.pan=-1};
    airkeys_mouse_neutral(&mouse);
    assert(mouse.buttons == 0 && mouse.x == 0 && mouse.y == 0 && mouse.wheel == 0 && mouse.pan == 0);
    airkeys_key_chord_t chord;
    assert(airkeys_action_lookup("slide.next", AIRKEYS_HOST_WINDOWS, &chord) && chord.usage == 0x4f);
    assert(airkeys_action_lookup("edit.copy", AIRKEYS_HOST_WINDOWS, &chord) && chord.modifiers == 1);
    assert(airkeys_action_lookup("edit.copy", AIRKEYS_HOST_MACOS, &chord) && chord.modifiers == 8);
    assert(!airkeys_action_lookup("unrecognized.action", AIRKEYS_HOST_WINDOWS, &chord));
    assert(airkeys_action_report("edit.copy", AIRKEYS_HOST_WINDOWS, &key) && key.modifiers == 1 && key.keys[0] == 0x06);
    assert(!airkeys_action_report("media.play_pause", AIRKEYS_HOST_WINDOWS, &key));
    uint16_t usage=0; assert(airkeys_action_consumer_usage("media.play_pause", &usage) && usage==0x00cd);
    assert(airkeys_action_consumer_usage("volume.up", &usage) && usage==0x00e9);
    airkeys_gamepad_report_t gamepad = {.buttons=65535,.hat=0,.lx=1234,.rt=255};
    airkeys_gamepad_neutral(&gamepad);
    assert(gamepad.buttons == 0 && gamepad.hat == 8 && gamepad.lx == 0 && gamepad.rt == 0);
    return 0;
}
