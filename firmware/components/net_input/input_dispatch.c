#include "input_dispatch.h"
#include <string.h>
#include "usb_hid.h"
#include "macro_engine.h"
#include "macro_program.h"

enum { FRAME_HEADER_SIZE=5, FRAME_MAX_SIZE=245, ACTION_MAX=48 };
enum { TYPE_KEYBOARD=1, TYPE_MOUSE=2, TYPE_ACTION=3, TYPE_CONSUMER=4, TYPE_GAMEPAD=5, TYPE_HEARTBEAT=6, TYPE_MACRO=7, TYPE_MACRO_STORE=8, TYPE_MACRO_LOAD=9, TYPE_STOP=0x7e };
enum { INPUT_CLIENT_LIMIT=4 };
static airkeys_input_client_t *clients[INPUT_CLIENT_LIMIT];
static airkeys_input_client_t *gamepad_owner[2];
static void emit_gamepad_state(unsigned player);

static uint16_t read_u16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t read_u24(const uint8_t *p) { return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]; }
static int16_t read_i16(const uint8_t *p) {
    uint16_t value=read_u16(p);
    return (int16_t)((value & 0x8000u) ? (int32_t)value-65536 : value);
}
static bool valid_action_name(const uint8_t *name, size_t length) {
    for (size_t i=0;i<length;i++) {
        uint8_t c=name[i];
        if (!((c>='a' && c<='z') || c=='.' || c=='_' )) return false;
    }
    return true;
}
static bool starts_with(const uint8_t *name, size_t length, const char *prefix) {
    size_t prefix_len = strlen(prefix);
    return length >= prefix_len && memcmp(name, prefix, prefix_len) == 0;
}
static void emit_keyboard_state(void) {
    airkeys_keyboard_report_t merged;
    airkeys_keyboard_neutral(&merged);
    for (size_t i=0;i<INPUT_CLIENT_LIMIT;i++) {
        const airkeys_input_client_t *client=clients[i];
        if (!client || !client->active) continue;
        merged.modifiers |= client->held_keyboard.modifiers;
        for (size_t k=0;k<6;k++) {
            uint8_t usage=client->held_keyboard.keys[k];
            if (!usage) continue;
            bool found=false;
            for (size_t j=0;j<6;j++) if (merged.keys[j]==usage) { found=true; break; }
            if (found) continue;
            size_t empty=0;
            while (empty<6 && merged.keys[empty]) empty++;
            if (empty==6) { memset(merged.keys,1,sizeof(merged.keys)); break; }
            merged.keys[empty]=usage;
        }
    }
    (void)airkeys_usb_hid_keyboard(&merged);
}

static uint8_t merged_mouse_buttons(void) {
    uint8_t buttons=0;
    for (size_t i=0;i<INPUT_CLIENT_LIMIT;i++) if (clients[i] && clients[i]->active) buttons |= clients[i]->mouse_buttons;
    return buttons;
}

static void restore_held_outputs(void) {
    emit_keyboard_state();
    airkeys_mouse_report_t mouse; airkeys_mouse_neutral(&mouse); mouse.buttons=merged_mouse_buttons();
    (void)airkeys_usb_hid_mouse(&mouse);
    emit_gamepad_state(0); emit_gamepad_state(1);
}

static void emit_gamepad_state(unsigned player) {
    airkeys_input_client_t *owner=gamepad_owner[player];
    bool registered=false;
    for (size_t i=0;i<INPUT_CLIENT_LIMIT;i++) if (clients[i]==owner && owner && owner->active && owner->gamepad_valid[player]) registered=true;
    if (!registered) {
        owner=NULL;
        for (size_t i=0;i<INPUT_CLIENT_LIMIT;i++) {
            if (clients[i] && clients[i]->active && clients[i]->gamepad_valid[player]) { owner=clients[i]; break; }
        }
        gamepad_owner[player]=owner;
    }
    airkeys_gamepad_report_t neutral;
    airkeys_gamepad_neutral(&neutral);
    (void)airkeys_usb_hid_gamepad((uint8_t)(player+1),owner ? &owner->gamepad[player] : &neutral);
}

static void clear_client_state(airkeys_input_client_t *client) {
    airkeys_keyboard_neutral(&client->held_keyboard);
    client->mouse_buttons=0;
    for (unsigned i=0;i<2;i++) {
        airkeys_gamepad_neutral(&client->gamepad[i]);
        client->gamepad_valid[i]=false;
    }
}
static airkeys_roles_t required_role(uint8_t type, const uint8_t *payload, size_t length) {
    switch (type) {
        case TYPE_KEYBOARD: return AIRKEYS_ROLE_KEYBOARD;
        case TYPE_MOUSE: return AIRKEYS_ROLE_TRACKPAD;
        case TYPE_CONSUMER: return AIRKEYS_ROLE_MEDIA;
        case TYPE_GAMEPAD: return AIRKEYS_ROLE_GAMEPAD;
        case TYPE_MACRO: return AIRKEYS_ROLE_MACROS;
        case TYPE_MACRO_STORE:
        case TYPE_MACRO_LOAD: return AIRKEYS_ROLE_MACROS;
        case TYPE_ACTION:
            if (length < 2 || payload[0] == 0 || length != (size_t)payload[0] + 1) return 0;
            if (starts_with(payload + 1, payload[0], "slide.")) return AIRKEYS_ROLE_PRESENTER;
            if (starts_with(payload + 1, payload[0], "tv.")) return AIRKEYS_ROLE_TV;
            if (starts_with(payload + 1, payload[0], "volume.") || starts_with(payload + 1, payload[0], "media.")) return AIRKEYS_ROLE_MEDIA;
            if (starts_with(payload + 1, payload[0], "edit.") || starts_with(payload + 1, payload[0], "type.")) return AIRKEYS_ROLE_KEYBOARD;
            return 0;
        case TYPE_HEARTBEAT:
        case TYPE_STOP: return 0;
        default: return UINT32_MAX;
    }
}
static bool keyboard_tap(airkeys_input_client_t *client, const airkeys_keyboard_report_t *key) {
    airkeys_keyboard_report_t previous=client->held_keyboard;
    client->held_keyboard=*key;
    emit_keyboard_state();
    client->held_keyboard=previous;
    emit_keyboard_state();
    return true;
}

void airkeys_input_client_init(airkeys_input_client_t *client, airkeys_roles_t roles) {
    if (!client) return;
    for (size_t i=0;i<INPUT_CLIENT_LIMIT;i++) if (clients[i]==client) clients[i]=NULL;
    memset(client,0,sizeof(*client));
    client->next_sequence=1; client->roles=roles;
    for (size_t i=0;i<INPUT_CLIENT_LIMIT;i++) {
        if (!clients[i]) { clients[i]=client; client->active=true; break; }
    }
    for (unsigned i=0;i<2;i++) airkeys_gamepad_neutral(&client->gamepad[i]);
}

static bool dispatch_payload(airkeys_input_client_t *client, uint8_t type, const uint8_t *p, size_t n, airkeys_host_t host) {
    switch (type) {
        case TYPE_KEYBOARD: {
            if (n != 8) return false;
            airkeys_keyboard_report_t key={.modifiers=p[0],.reserved=p[1]};
            memcpy(key.keys,p+2,sizeof(key.keys));
            client->held_keyboard=key;
            emit_keyboard_state();
            return true;
        }
        case TYPE_MOUSE: {
            if (n != 7) return false;
            client->mouse_buttons=p[0];
            airkeys_mouse_report_t mouse={.buttons=merged_mouse_buttons(),.x=read_i16(p+1),.y=read_i16(p+3),.wheel=(int8_t)p[5],.pan=(int8_t)p[6]};
            return airkeys_usb_hid_mouse(&mouse);
        }
        case TYPE_ACTION: {
            if (n < 2 || p[0] == 0 || p[0] > ACTION_MAX || n != (size_t)p[0]+1) return false;
            if (!valid_action_name(p+1,p[0])) return false;
            char name[ACTION_MAX+1]; memcpy(name,p+1,p[0]); name[p[0]]='\0';
            uint16_t consumer_usage;
            if (airkeys_action_consumer_usage(name,&consumer_usage)) {
                if (!airkeys_usb_hid_consumer(consumer_usage)) return false;
                if (airkeys_usb_hid_consumer(0)) return true;
                airkeys_usb_hid_release_all(); return false;
            }
            airkeys_keyboard_report_t key;
            if (!airkeys_action_report(name,host,&key)) return false;
            return keyboard_tap(client,&key);
        }
        case TYPE_CONSUMER: {
            if (n != 3 || p[2] > 1) return false;
            return airkeys_usb_hid_consumer(p[2] ? read_u16(p) : 0);
        }
        case TYPE_GAMEPAD: {
            if (n != 15 || p[0] < 1 || p[0] > 2 || p[4] > 8) return false;
            airkeys_gamepad_report_t gamepad={.buttons=read_u24(p+1),.hat=p[4],.lx=read_i16(p+5),.ly=read_i16(p+7),.rx=read_i16(p+9),.ry=read_i16(p+11),.lt=p[13],.rt=p[14]};
            unsigned player=(unsigned)p[0]-1;
            client->gamepad[player]=gamepad; client->gamepad_valid[player]=true; gamepad_owner[player]=client;
            emit_gamepad_state(player);
            return true;
        }
        case TYPE_HEARTBEAT: return n == 0;
        case TYPE_MACRO:
            if (!n || n>AIRKEYS_MACRO_MAX_SCRIPT) { client->macro_status=0; return true; }
            client->macro_status=airkeys_macro_enqueue((const char *)p,n) ? 1 : 0; return true;
        case TYPE_MACRO_STORE:
            if (!n || n>AIRKEYS_MACRO_MAX_SCRIPT) { client->macro_status=0; return true; }
            client->macro_status=airkeys_macro_store((const char *)p,n) ? 1 : 0; return true;
        case TYPE_MACRO_LOAD: return n==0;
        case TYPE_STOP:
            if (n != 0) return false;
            (void)airkeys_macro_cancel();
            airkeys_usb_hid_release_all();
            for (size_t i=0;i<INPUT_CLIENT_LIMIT;i++) if (clients[i]) clear_client_state(clients[i]);
            gamepad_owner[0]=gamepad_owner[1]=NULL;
            return true;
        default: return false;
    }
}

bool airkeys_input_dispatch(airkeys_input_client_t *client, const uint8_t *frame, size_t length, airkeys_host_t host) {
    if (!client || !client->active || !frame || length < FRAME_HEADER_SIZE || length > FRAME_MAX_SIZE) return false;
    const uint32_t sequence=((uint32_t)frame[1]<<24)|((uint32_t)frame[2]<<16)|((uint32_t)frame[3]<<8)|frame[4];
    if (!sequence || sequence != client->next_sequence) return false;
    airkeys_roles_t role = required_role(frame[0], frame + FRAME_HEADER_SIZE, length - FRAME_HEADER_SIZE);
    if (role == UINT32_MAX || (role != 0 && (client->roles & role) == 0)) return false;
    /* A live remote-control event takes priority over a running macro. */
    if (frame[0] != TYPE_MACRO && frame[0] != TYPE_HEARTBEAT && frame[0] != TYPE_STOP) {
        if (airkeys_macro_cancel()) restore_held_outputs();
    }
    if (!dispatch_payload(client,frame[0],frame+FRAME_HEADER_SIZE,length-FRAME_HEADER_SIZE,host)) return false;
    client->next_sequence=sequence+1;
    return true;
}

void airkeys_input_client_disconnect(airkeys_input_client_t *client) {
    if (!client || !client->active) return;
    if (client->roles & AIRKEYS_ROLE_MACROS) (void)airkeys_macro_cancel();
    clear_client_state(client);
    client->active=false;
    for (size_t i=0;i<INPUT_CLIENT_LIMIT;i++) if (clients[i]==client) clients[i]=NULL;
    emit_keyboard_state();
    airkeys_mouse_report_t mouse; airkeys_mouse_neutral(&mouse); mouse.buttons=merged_mouse_buttons();
    (void)airkeys_usb_hid_mouse(&mouse);
    emit_gamepad_state(0); emit_gamepad_state(1);
}
