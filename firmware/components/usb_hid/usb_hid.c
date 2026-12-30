#include "usb_hid.h"
#include <string.h>
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "class/hid/hid_device.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_log.h"

#define IF_COUNT 4
#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + IF_COUNT * TUD_HID_DESC_LEN)
#define QUEUE_LEN 64
#define HID_READY_WAIT_MS 20
static const char *TAG="airkeys.usb";
static QueueHandle_t report_queue;
static portMUX_TYPE mouse_mux = portMUX_INITIALIZER_UNLOCKED;
static bool pending_mouse_valid;
static airkeys_mouse_report_t pending_mouse;
static int32_t smooth_x, smooth_y;
static int smooth_steps;
static uint8_t smooth_buttons;
static volatile bool suspended;
static volatile bool mounted;
static volatile bool remote_wakeup_allowed;
static volatile uint8_t led_state;

static int16_t clamp_i16(int32_t v) { return v < -32768 ? -32768 : (v > 32767 ? 32767 : (int16_t)v); }
static int8_t clamp_i8(int32_t v) { return v < -127 ? -127 : (v > 127 ? 127 : (int8_t)v); }

static const uint8_t keyboard_desc[]={ TUD_HID_REPORT_DESC_KEYBOARD() };
static const uint8_t mouse_desc[]={
  0x05,0x01,0x09,0x02,0xA1,0x01,0x09,0x01,0xA1,0x00,
  0x05,0x09,0x19,0x01,0x29,0x05,0x15,0x00,0x25,0x01,0x95,0x05,0x75,0x01,0x81,0x02,
  0x95,0x01,0x75,0x03,0x81,0x03,
  0x05,0x01,0x09,0x30,0x09,0x31,0x16,0x00,0x80,0x26,0xFF,0x7F,0x75,0x10,0x95,0x02,0x81,0x06,
  0x09,0x38,0x15,0x81,0x25,0x7F,0x75,0x08,0x95,0x01,0x81,0x06,
  0x05,0x0C,0x0A,0x38,0x02,0x15,0x81,0x25,0x7F,0x75,0x08,0x95,0x01,0x81,0x06,0xC0,0xC0
};
static const uint8_t consumer_desc[]={
  0x05,0x0C,0x09,0x01,0xA1,0x01,0x85,0x01,0x15,0x00,0x26,0xFF,0x03,0x19,0x00,0x2A,0xFF,0x03,0x75,0x10,0x95,0x01,0x81,0x00,0xC0
};
static const uint8_t gamepad_desc[]={
  0x05,0x01,0x09,0x05,0xA1,0x01,
  0x85,0x01,
  0x05,0x09,0x19,0x01,0x29,0x18,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x18,0x81,0x02,
  0x05,0x01,0x09,0x30,0x09,0x31,0x09,0x32,0x09,0x35,0x16,0x01,0x80,0x26,0xFF,0x7F,0x75,0x10,0x95,0x04,0x81,0x02,
  0x09,0x36,0x09,0x33,0x15,0x00,0x26,0xFF,0x00,0x75,0x08,0x95,0x02,0x81,0x02,
  0x09,0x39,0x15,0x00,0x25,0x07,0x35,0x00,0x46,0x3B,0x01,0x65,0x14,0x75,0x04,0x95,0x01,0x81,0x42,0x75,0x04,0x95,0x01,0x81,0x03,
  0x35,0x00,0x45,0x00,0x65,0x00,
  0x85,0x02,
  0x05,0x09,0x19,0x01,0x29,0x18,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x18,0x81,0x02,
  0x05,0x01,0x09,0x30,0x09,0x31,0x09,0x32,0x09,0x35,0x16,0x01,0x80,0x26,0xFF,0x7F,0x75,0x10,0x95,0x04,0x81,0x02,
  0x09,0x36,0x09,0x33,0x15,0x00,0x26,0xFF,0x00,0x75,0x08,0x95,0x02,0x81,0x02,
  0x09,0x39,0x15,0x00,0x25,0x07,0x35,0x00,0x46,0x3B,0x01,0x65,0x14,0x75,0x04,0x95,0x01,0x81,0x42,0x75,0x04,0x95,0x01,0x81,0x03,
  0x35,0x00,0x45,0x00,0x65,0x00,0xC0
};
static const char *strings[]={ (char[]){0x09,0x04}, "AirKeys", "AirKeys HID", "S3", "Keyboard", "Mouse", "Consumer", "Gamepad" };
static const uint8_t config_desc[]={
  TUD_CONFIG_DESCRIPTOR(1,IF_COUNT,0,CONFIG_LEN,TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP,100),
  TUD_HID_DESCRIPTOR(0,4,HID_ITF_PROTOCOL_KEYBOARD,sizeof(keyboard_desc),0x81,16,1),
  TUD_HID_DESCRIPTOR(1,5,0,sizeof(mouse_desc),0x82,16,1),
  TUD_HID_DESCRIPTOR(2,6,0,sizeof(consumer_desc),0x83,16,1),
  TUD_HID_DESCRIPTOR(3,7,0,sizeof(gamepad_desc),0x84,16,1)
};
static const tusb_desc_device_t device_desc={ .bLength=sizeof(tusb_desc_device_t), .bDescriptorType=TUSB_DESC_DEVICE, .bcdUSB=0x0200,
  .bDeviceClass=0,.bDeviceSubClass=0,.bDeviceProtocol=0,.bMaxPacketSize0=CFG_TUD_ENDPOINT0_SIZE,
  .idVendor=0x303A,.idProduct=0x4001,.bcdDevice=0x0100,.iManufacturer=1,.iProduct=2,.iSerialNumber=3,.bNumConfigurations=1 };

typedef struct { uint8_t kind, report_id, length; uint8_t data[16]; } hid_item_t;
static void wait_hid_ready(uint8_t instance) {
  TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(HID_READY_WAIT_MS);
  while (!suspended && tud_ready() && !tud_hid_n_ready(instance) && (int32_t)(deadline - xTaskGetTickCount()) > 0) {
    vTaskDelay(1);
  }
}
static bool enqueue_mouse_bytes(const airkeys_mouse_report_t *r) {
  uint8_t d[7]={r->buttons,(uint8_t)r->x,(uint8_t)(r->x>>8),(uint8_t)r->y,(uint8_t)(r->y>>8),(uint8_t)r->wheel,(uint8_t)r->pan};
  hid_item_t item={.kind=AIRKEYS_HID_MOUSE,.report_id=0,.length=sizeof(d)}; memcpy(item.data,d,sizeof(d));
  return xQueueSend(report_queue,&item,0)==pdTRUE;
}
static bool submit(uint8_t kind,uint8_t id,const void *data,uint8_t len) {
  if (!report_queue || suspended || !data || len>sizeof(((hid_item_t*)0)->data)) return false;
  hid_item_t item={.kind=kind,.report_id=id,.length=len}; memcpy(item.data,data,len);
  return xQueueSend(report_queue,&item,0)==pdTRUE;
}
static void flush_pending_mouse(void) {
  airkeys_mouse_report_t r;
  bool send = false;
  portENTER_CRITICAL(&mouse_mux);
  if (pending_mouse_valid) {
    r = pending_mouse;
    pending_mouse_valid = false;
    send = true;
  }
  portEXIT_CRITICAL(&mouse_mux);
  if (send && !suspended && tud_ready()) {
    wait_hid_ready(1);
    uint8_t d[7]={r.buttons,(uint8_t)r.x,(uint8_t)(r.x>>8),(uint8_t)r.y,(uint8_t)(r.y>>8),(uint8_t)r.wheel,(uint8_t)r.pan};
    (void)tud_hid_n_report(1,0,d,sizeof(d));
  }
}
static void flush_smooth_step(void) {
  int16_t sx = 0, sy = 0;
  uint8_t btns = 0;
  bool send = false;
  portENTER_CRITICAL(&mouse_mux);
  if (smooth_steps > 0) {
    sx = (int16_t)(smooth_x / smooth_steps);
    if (sx == 0 && smooth_x != 0) sx = smooth_x > 0 ? 1 : -1;
    sy = (int16_t)(smooth_y / smooth_steps);
    if (sy == 0 && smooth_y != 0) sy = smooth_y > 0 ? 1 : -1;
    smooth_x -= sx;
    smooth_y -= sy;
    smooth_steps--;
    if (smooth_steps == 0) {
      sx = clamp_i16((int32_t)sx + smooth_x);
      sy = clamp_i16((int32_t)sy + smooth_y);
      smooth_x = 0;
      smooth_y = 0;
    }
    btns = smooth_buttons;
    send = (sx != 0 || sy != 0);
  }
  portEXIT_CRITICAL(&mouse_mux);
  if (send && !suspended && tud_ready()) {
    wait_hid_ready(1);
    uint8_t d[7]={btns,(uint8_t)sx,(uint8_t)(sx>>8),(uint8_t)sy,(uint8_t)(sy>>8),0,0};
    (void)tud_hid_n_report(1,0,d,sizeof(d));
  }
}
static void hid_worker(void *arg) {
  (void)arg; hid_item_t item;
  for (;;) {
    bool pending;
    portENTER_CRITICAL(&mouse_mux);
    pending = pending_mouse_valid || smooth_steps > 0;
    portEXIT_CRITICAL(&mouse_mux);
    TickType_t wait_ticks = pending ? pdMS_TO_TICKS(2) : pdMS_TO_TICKS(100);
    if (wait_ticks == 0) wait_ticks = 1;
    bool got = xQueueReceive(report_queue,&item,wait_ticks)==pdTRUE;
    if (suspended || !tud_ready()) {
      portENTER_CRITICAL(&mouse_mux);
      pending_mouse_valid = false;
      smooth_x = 0; smooth_y = 0; smooth_steps = 0;
      portEXIT_CRITICAL(&mouse_mux);
      continue;
    }
    if (!got) {
      flush_smooth_step();
      flush_pending_mouse();
      continue;
    }
    switch(item.kind) {
      case AIRKEYS_HID_KEYBOARD:
        wait_hid_ready(0);
        if (tud_hid_n_get_protocol(0)==HID_PROTOCOL_BOOT) {
          uint8_t boot[8]={item.data[0],0,item.data[2],item.data[3],item.data[4],item.data[5],item.data[6],item.data[7]};
          (void)tud_hid_n_report(0,0,boot,sizeof(boot));
        } else (void)tud_hid_n_report(0,0,item.data,item.length);
        break;
      case AIRKEYS_HID_MOUSE:
        wait_hid_ready(1);
        (void)tud_hid_n_report(1,0,item.data,item.length);
        break;
      case AIRKEYS_HID_CONSUMER:
        wait_hid_ready(2);
        (void)tud_hid_n_report(2,item.report_id,item.data,item.length);
        break;
      case AIRKEYS_HID_GAMEPAD:
        wait_hid_ready(3);
        (void)tud_hid_n_report(3,item.report_id,item.data,item.length);
        break;
    }
    flush_pending_mouse();
  }
}
uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance) {
  switch(instance){case 0:return keyboard_desc;case 1:return mouse_desc;case 2:return consumer_desc;case 3:return gamepad_desc;default:return NULL;}
}
void tud_hid_set_report_cb(uint8_t instance,uint8_t report_id,hid_report_type_t type,uint8_t const *buffer,uint16_t size) {
  if(instance==0 && type==HID_REPORT_TYPE_OUTPUT && report_id==0 && buffer && size) led_state=buffer[0]&0x07;
}
uint16_t tud_hid_get_report_cb(uint8_t instance,uint8_t report_id,hid_report_type_t type,uint8_t *buffer,uint16_t requested) {
  uint8_t report[14]={0}; uint16_t length=0;
  if(type==HID_REPORT_TYPE_OUTPUT && instance==0 && report_id==0) { report[0]=led_state; length=1; }
  else if(type==HID_REPORT_TYPE_INPUT) {
    switch(instance) {
      case 0: length=8; break;
      case 1: length=7; break;
      case 2: if(report_id==1) length=2; break;
      case 3: if(report_id==1 || report_id==2) { length=14; report[13]=8; } break;
      default: break;
    }
  }
  if(!buffer || !length || requested<length) return 0;
  memcpy(buffer,report,length); return length;
}
static void usb_event(tinyusb_event_t *event,void *arg){(void)arg;if(event->id==TINYUSB_EVENT_SUSPENDED){suspended=true;remote_wakeup_allowed=event->suspended.remote_wakeup;}else if(event->id==TINYUSB_EVENT_RESUMED){suspended=false;remote_wakeup_allowed=false;}else if(event->id==TINYUSB_EVENT_ATTACHED){mounted=true;suspended=false;}else if(event->id==TINYUSB_EVENT_DETACHED){mounted=false;suspended=true;remote_wakeup_allowed=false;airkeys_usb_hid_release_all();}}
bool airkeys_usb_hid_init(void) {
  report_queue=xQueueCreate(QUEUE_LEN,sizeof(hid_item_t)); if(!report_queue)return false;
  tinyusb_config_t cfg=TINYUSB_DEFAULT_CONFIG(usb_event);
  cfg.descriptor.device=&device_desc;
  cfg.descriptor.string=strings;
  cfg.descriptor.string_count=sizeof(strings)/sizeof(strings[0]);
  cfg.descriptor.full_speed_config=config_desc;
  if(tinyusb_driver_install(&cfg)!=ESP_OK)return false;
  if(xTaskCreatePinnedToCore(hid_worker,"airkeys_hid",3072,NULL,configMAX_PRIORITIES-4,NULL,1)!=pdPASS)return false;
  ESP_LOGI(TAG,"Four-interface HID device started"); return true;
}
bool airkeys_usb_hid_keyboard(const airkeys_keyboard_report_t *r){return r && submit(AIRKEYS_HID_KEYBOARD,0,r,sizeof(*r));}
bool airkeys_usb_hid_mouse(const airkeys_mouse_report_t *r){
  if(!r || !report_queue || suspended) return false;
  if (r->wheel == 0 && r->pan == 0 && (r->x != 0 || r->y != 0) &&
      r->x >= -200 && r->x <= 200 && r->y >= -200 && r->y <= 200) {
    bool send_first = false;
    airkeys_mouse_report_t first = { .buttons = r->buttons };
    portENTER_CRITICAL(&mouse_mux);
    if (smooth_steps == 0 || smooth_buttons == r->buttons) {
      bool was_idle = (smooth_steps == 0);
      smooth_x += r->x;
      smooth_y += r->y;
      smooth_buttons = r->buttons;
      smooth_steps = 4;
      if (was_idle) {
        int16_t sx = (int16_t)(smooth_x / smooth_steps);
        if (sx == 0 && smooth_x != 0) sx = smooth_x > 0 ? 1 : -1;
        int16_t sy = (int16_t)(smooth_y / smooth_steps);
        if (sy == 0 && smooth_y != 0) sy = smooth_y > 0 ? 1 : -1;
        smooth_x -= sx;
        smooth_y -= sy;
        smooth_steps--;
        first.x = sx;
        first.y = sy;
        send_first = true;
      }
      portEXIT_CRITICAL(&mouse_mux);
      /* Wake hid_worker immediately via report_queue when transitioning from idle */
      if (send_first) (void)enqueue_mouse_bytes(&first);
      return true;
    }
    portEXIT_CRITICAL(&mouse_mux);
  }
  airkeys_mouse_report_t merged_r = *r;
  portENTER_CRITICAL(&mouse_mux);
  if (smooth_steps > 0) {
    merged_r.x = clamp_i16((int32_t)merged_r.x + smooth_x);
    merged_r.y = clamp_i16((int32_t)merged_r.y + smooth_y);
    smooth_x = 0; smooth_y = 0; smooth_steps = 0;
  }
  smooth_buttons = merged_r.buttons;
  portEXIT_CRITICAL(&mouse_mux);
  r = &merged_r;
  bool queued=false;
  bool flush_first=false;
  airkeys_mouse_report_t to_flush={0};
  portENTER_CRITICAL(&mouse_mux);
  if (pending_mouse_valid) {
    if (pending_mouse.buttons == r->buttons) {
      pending_mouse.x = clamp_i16((int32_t)pending_mouse.x + r->x);
      pending_mouse.y = clamp_i16((int32_t)pending_mouse.y + r->y);
      pending_mouse.wheel = clamp_i8((int32_t)pending_mouse.wheel + r->wheel);
      pending_mouse.pan = clamp_i8((int32_t)pending_mouse.pan + r->pan);
      portEXIT_CRITICAL(&mouse_mux);
      return true;
    }
    to_flush = pending_mouse;
    pending_mouse_valid = false;
    flush_first = true;
  }
  portEXIT_CRITICAL(&mouse_mux);
  if (flush_first) (void)enqueue_mouse_bytes(&to_flush);
  if (enqueue_mouse_bytes(r)) return true;
  portENTER_CRITICAL(&mouse_mux);
  if (pending_mouse_valid && pending_mouse.buttons == r->buttons) {
    pending_mouse.x = clamp_i16((int32_t)pending_mouse.x + r->x);
    pending_mouse.y = clamp_i16((int32_t)pending_mouse.y + r->y);
    pending_mouse.wheel = clamp_i8((int32_t)pending_mouse.wheel + r->wheel);
    pending_mouse.pan = clamp_i8((int32_t)pending_mouse.pan + r->pan);
    queued = true;
  } else if (!pending_mouse_valid) {
    pending_mouse = *r;
    pending_mouse_valid = true;
    queued = true;
  }
  portEXIT_CRITICAL(&mouse_mux);
  return queued;
}
bool airkeys_usb_hid_consumer(uint16_t usage){uint8_t d[2]={(uint8_t)usage,(uint8_t)(usage>>8)};return submit(AIRKEYS_HID_CONSUMER,1,d,sizeof(d));}
bool airkeys_usb_hid_gamepad(uint8_t player,const airkeys_gamepad_report_t *r){if(player<1||player>2||!r)return false;uint8_t d[14]={(uint8_t)r->buttons,(uint8_t)(r->buttons>>8),(uint8_t)(r->buttons>>16),(uint8_t)r->lx,(uint8_t)(r->lx>>8),(uint8_t)r->ly,(uint8_t)(r->ly>>8),(uint8_t)r->rx,(uint8_t)(r->rx>>8),(uint8_t)r->ry,(uint8_t)(r->ry>>8),r->lt,r->rt,r->hat};return submit(AIRKEYS_HID_GAMEPAD,player,d,sizeof(d));}
void airkeys_usb_hid_release_all(void){portENTER_CRITICAL(&mouse_mux);pending_mouse_valid=false;smooth_x=0;smooth_y=0;smooth_steps=0;smooth_buttons=0;portEXIT_CRITICAL(&mouse_mux);if(report_queue)xQueueReset(report_queue);if(suspended)return;airkeys_keyboard_report_t k;airkeys_keyboard_neutral(&k);(void)airkeys_usb_hid_keyboard(&k);airkeys_mouse_report_t m;airkeys_mouse_neutral(&m);(void)airkeys_usb_hid_mouse(&m);uint8_t empty[14]={0};empty[13]=8;(void)submit(AIRKEYS_HID_GAMEPAD,1,empty,sizeof(empty));(void)submit(AIRKEYS_HID_GAMEPAD,2,empty,sizeof(empty));(void)airkeys_usb_hid_consumer(0);}
bool airkeys_usb_hid_is_suspended(void){return suspended;}
bool airkeys_usb_hid_wake_host(void){return suspended && remote_wakeup_allowed && tud_remote_wakeup();}
uint8_t airkeys_usb_hid_lock_leds(void){return led_state;}
airkeys_usb_host_state_t airkeys_usb_hid_host_state(void){if(!mounted)return AIRKEYS_USB_HOST_DETACHED;return suspended?AIRKEYS_USB_HOST_SUSPENDED:AIRKEYS_USB_HOST_AWAKE;}
