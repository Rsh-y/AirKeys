#include <assert.h>
#include <string.h>
#include "../../firmware/components/net_input/input_dispatch.h"
#include "../../firmware/components/usb_hid/usb_hid.h"
#include "../../firmware/components/macro_engine/macro_engine.h"

static int macro_calls, macro_store_calls, macro_cancels;
bool airkeys_macro_enqueue(const char *script,size_t length){assert(script&&length>0);macro_calls++;return true;}
bool airkeys_macro_store(const char *script,size_t length){assert(script&&length>0);macro_store_calls++;return true;}
bool airkeys_macro_cancel(void){macro_cancels++;return false;}

static int keyboard_calls, mouse_calls, consumer_calls, gamepad_calls, release_calls;
static airkeys_keyboard_report_t last_key;
static airkeys_mouse_report_t last_mouse;
static airkeys_gamepad_report_t last_gamepad;
static airkeys_gamepad_report_t gamepad_reports[3];
static uint16_t last_consumer;
bool airkeys_usb_hid_keyboard(const airkeys_keyboard_report_t *r){last_key=*r;keyboard_calls++;return true;}
bool airkeys_usb_hid_mouse(const airkeys_mouse_report_t *r){last_mouse=*r;mouse_calls++;return true;}
bool airkeys_usb_hid_consumer(uint16_t usage){last_consumer=usage;consumer_calls++;return true;}
bool airkeys_usb_hid_gamepad(uint8_t player,const airkeys_gamepad_report_t *r){assert(player==1 || player==2);last_gamepad=*r;gamepad_reports[player]=*r;gamepad_calls++;return true;}
void airkeys_usb_hid_release_all(void){release_calls++;}
bool airkeys_usb_hid_is_suspended(void){return false;}
bool airkeys_usb_hid_wake_host(void){return false;}
uint8_t airkeys_usb_hid_lock_leds(void){return 0;}

static size_t frame(uint8_t *out,uint8_t type,uint32_t seq,const uint8_t *payload,size_t size){
    out[0]=type;out[1]=(uint8_t)(seq>>24);out[2]=(uint8_t)(seq>>16);out[3]=(uint8_t)(seq>>8);out[4]=(uint8_t)seq;
    if(size) { memcpy(out+5,payload,size); }
    return size+5;
}
int main(void){
    const airkeys_roles_t all_roles = AIRKEYS_ROLE_KEYBOARD | AIRKEYS_ROLE_TRACKPAD | AIRKEYS_ROLE_PRESENTER | AIRKEYS_ROLE_TV | AIRKEYS_ROLE_GAMEPAD | AIRKEYS_ROLE_MEDIA | AIRKEYS_ROLE_MACROS;
    airkeys_input_client_t client;airkeys_input_client_init(&client,all_roles);
    uint8_t data[32],key[8]={2,0,4,0,0,0,0,0};size_t n=frame(data,1,1,key,sizeof(key));
    assert(airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));assert(keyboard_calls==1&&last_key.modifiers==2&&last_key.keys[0]==4);
    assert(!airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));
    uint8_t short_mouse[6]={0};n=frame(data,2,2,short_mouse,sizeof(short_mouse));assert(!airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));
    uint8_t mouse[7]={1,0xff,0xfe,0,3,0xff,1};n=frame(data,2,2,mouse,sizeof(mouse));assert(airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));
    assert(mouse_calls==1&&last_mouse.x==-2&&last_mouse.y==3&&last_mouse.wheel==-1&&last_mouse.pan==1);
    uint8_t action[]={10,'s','l','i','d','e','.','n','e','x','t'};n=frame(data,3,3,action,sizeof(action));
    assert(airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));assert(keyboard_calls==3&&last_key.keys[0]==4);
    uint8_t bad_action[]={15,'s','l','i','d','e','.','n','e','x','t',0,'x','x','x','x'};n=frame(data,3,4,bad_action,sizeof(bad_action));assert(!airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));
    uint8_t volume[]={9,'v','o','l','u','m','e','.','u','p'};n=frame(data,3,4,volume,sizeof(volume));assert(airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));assert(last_consumer==0&&consumer_calls==2);
    uint8_t consumer[]={0x00,0xe9,1};n=frame(data,4,5,consumer,sizeof(consumer));assert(airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));assert(last_consumer==0xe9);
    uint8_t gamepad[]={2,0x12,0x34,8,0xff,0xfe,0,3,0,4,0xff,0xff,5,6};n=frame(data,5,6,gamepad,sizeof(gamepad));
    assert(airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));assert(gamepad_calls==1&&last_gamepad.buttons==0x1234&&last_gamepad.hat==8&&last_gamepad.lx==-2&&last_gamepad.ry==-1&&last_gamepad.lt==5&&last_gamepad.rt==6);
    const uint8_t macro[]="WAIT 10";n=frame(data,7,7,macro,sizeof(macro)-1);assert(airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS)&&macro_calls==1&&client.macro_status==1);
    n=frame(data,8,8,macro,sizeof(macro)-1);assert(airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS)&&macro_store_calls==1&&client.macro_status==1);
    n=frame(data,9,9,NULL,0);assert(airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));
    n=frame(data,0x7e,10,NULL,0);assert(airkeys_input_dispatch(&client,data,n,AIRKEYS_HOST_WINDOWS));assert(release_calls==1&&macro_cancels>0);
    airkeys_input_client_disconnect(&client);assert(release_calls==1&&!client.active&&last_key.keys[0]==0);
    airkeys_input_client_t keyboard_only;airkeys_input_client_init(&keyboard_only,AIRKEYS_ROLE_KEYBOARD);
    n=frame(data,3,1,action,sizeof(action));
    assert(!airkeys_input_dispatch(&keyboard_only,data,n,AIRKEYS_HOST_WINDOWS));
    assert(keyboard_only.next_sequence==1&&keyboard_calls==4);
    n=frame(data,1,1,key,sizeof(key));
    assert(airkeys_input_dispatch(&keyboard_only,data,n,AIRKEYS_HOST_WINDOWS));
    n=frame(data,7,2,macro,sizeof(macro)-1);assert(!airkeys_input_dispatch(&keyboard_only,data,n,AIRKEYS_HOST_WINDOWS)&&macro_calls==1&&keyboard_only.next_sequence==2);
    airkeys_input_client_t second_keyboard;airkeys_input_client_init(&second_keyboard,AIRKEYS_ROLE_KEYBOARD);
    uint8_t second_key[8]={0,0,5,0,0,0,0,0};n=frame(data,1,1,second_key,sizeof(second_key));
    assert(airkeys_input_dispatch(&second_keyboard,data,n,AIRKEYS_HOST_WINDOWS));
    assert(last_key.keys[0]==4&&last_key.keys[1]==5);
    airkeys_input_client_disconnect(&keyboard_only);
    assert(last_key.keys[0]==5&&second_keyboard.active);
    airkeys_input_client_disconnect(&second_keyboard);
    assert(last_key.keys[0]==0);

    airkeys_input_client_t mouse_a,mouse_b;airkeys_input_client_init(&mouse_a,AIRKEYS_ROLE_TRACKPAD);airkeys_input_client_init(&mouse_b,AIRKEYS_ROLE_TRACKPAD);
    uint8_t mouse_a_down[7]={1,0,0,0,0,0,0};n=frame(data,2,1,mouse_a_down,sizeof(mouse_a_down));assert(airkeys_input_dispatch(&mouse_a,data,n,AIRKEYS_HOST_WINDOWS));
    uint8_t mouse_b_down[7]={2,0,0,0,0,0,0};n=frame(data,2,1,mouse_b_down,sizeof(mouse_b_down));assert(airkeys_input_dispatch(&mouse_b,data,n,AIRKEYS_HOST_WINDOWS));
    assert(last_mouse.buttons==3);
    airkeys_input_client_disconnect(&mouse_a);assert(last_mouse.buttons==2);
    airkeys_input_client_disconnect(&mouse_b);assert(last_mouse.buttons==0);

    airkeys_input_client_t game_a,game_b;airkeys_input_client_init(&game_a,AIRKEYS_ROLE_GAMEPAD);airkeys_input_client_init(&game_b,AIRKEYS_ROLE_GAMEPAD);
    uint8_t game_a_state[14]={1,0,1,8,0,10,0,0,0,0,0,0,0};n=frame(data,5,1,game_a_state,sizeof(game_a_state));assert(airkeys_input_dispatch(&game_a,data,n,AIRKEYS_HOST_WINDOWS));
    uint8_t game_b_state[14]={1,0,2,8,0,20,0,0,0,0,0,0,0};n=frame(data,5,1,game_b_state,sizeof(game_b_state));assert(airkeys_input_dispatch(&game_b,data,n,AIRKEYS_HOST_WINDOWS));
    assert(gamepad_reports[1].buttons==2&&gamepad_reports[1].lx==20);
    airkeys_input_client_disconnect(&game_b);assert(gamepad_reports[1].buttons==1&&gamepad_reports[1].lx==10);
    airkeys_input_client_disconnect(&game_a);assert(gamepad_reports[1].buttons==0&&gamepad_reports[1].hat==8);
    return 0;
}
