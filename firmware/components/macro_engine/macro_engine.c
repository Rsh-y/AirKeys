#include "macro_engine.h"
#include "macro_program.h"
#include "usb_hid.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include <string.h>

enum { MACRO_QUEUE_DEPTH=2, MACRO_TASK_STACK=8192 };
static QueueHandle_t queue;
static SemaphoreHandle_t compiler_mutex;
static airkeys_macro_program_t compiler_buffer;
static volatile uint32_t generation;
static volatile bool worker_active;
static portMUX_TYPE state_mux=portMUX_INITIALIZER_UNLOCKED;

static void pause_ms(uint32_t ms, uint32_t token) {
    while (ms && generation==token) {
        uint32_t slice=ms>20 ? 20 : ms;
        vTaskDelay(pdMS_TO_TICKS(slice)); ms-=slice;
    }
}

static bool char_key(unsigned char c, uint8_t *usage, uint8_t *modifier) {
    *modifier=0;
    if (c>='a'&&c<='z') { *usage=(uint8_t)(0x04 + c - 'a'); return true; }
    if (c>='A'&&c<='Z') { *usage=(uint8_t)(0x04 + c - 'A'); *modifier=2; return true; }
    if (c>='1'&&c<='9') { *usage=(uint8_t)(0x1e + c - '1'); return true; }
    if (c=='0') { *usage=0x27; return true; }
    switch (c) {
        case ' ': *usage=0x2c; break; case '\n': *usage=0x28; break; case '\t': *usage=0x2b; break;
        case '-': *usage=0x2d; break; case '_': *usage=0x2d; *modifier=2; break;
        case '=': *usage=0x2e; break; case '+': *usage=0x2e; *modifier=2; break;
        case '[': *usage=0x2f; break; case '{': *usage=0x2f; *modifier=2; break;
        case ']': *usage=0x30; break; case '}': *usage=0x30; *modifier=2; break;
        case '\\': *usage=0x31; break; case '|': *usage=0x31; *modifier=2; break;
        case ';': *usage=0x33; break; case ':': *usage=0x33; *modifier=2; break;
        case '\'': *usage=0x34; break; case '"': *usage=0x34; *modifier=2; break;
        case '`': *usage=0x35; break; case '~': *usage=0x35; *modifier=2; break;
        case ',': *usage=0x36; break; case '<': *usage=0x36; *modifier=2; break;
        case '.': *usage=0x37; break; case '>': *usage=0x37; *modifier=2; break;
        case '/': *usage=0x38; break; case '?': *usage=0x38; *modifier=2; break;
        case '!': *usage=0x1e; *modifier=2; break; case '@': *usage=0x1f; *modifier=2; break;
        case '#': *usage=0x20; *modifier=2; break; case '$': *usage=0x21; *modifier=2; break;
        case '%': *usage=0x22; *modifier=2; break; case '^': *usage=0x23; *modifier=2; break;
        case '&': *usage=0x24; *modifier=2; break; case '*': *usage=0x25; *modifier=2; break;
        case '(': *usage=0x26; *modifier=2; break; case ')': *usage=0x27; *modifier=2; break;
        default: return false;
    }
    return true;
}

static void tap_key(uint8_t usage, uint8_t modifiers, uint32_t token) {
    airkeys_keyboard_report_t report={.modifiers=modifiers,.keys={usage}};
    if (generation!=token) return;
    (void)airkeys_usb_hid_keyboard(&report); pause_ms(12,token);
    airkeys_keyboard_neutral(&report); (void)airkeys_usb_hid_keyboard(&report); pause_ms(8,token);
}

static void run_program(const airkeys_macro_program_t *program, uint32_t token) {
    uint8_t repeats[AIRKEYS_MACRO_MAX_OPS]={0};
    for (unsigned pc=0;pc<program->count && generation==token;) {
        const airkeys_macro_op_t *op=&program->ops[pc];
        switch (op->opcode) {
            case AIRKEYS_MACRO_TEXT:
                for (const unsigned char *p=(const unsigned char *)op->text;*p && generation==token;p++) {
                    uint8_t usage,modifier; if (!char_key(*p,&usage,&modifier)) break;
                    tap_key(usage,modifier,token);
                }
                pc++; break;
            case AIRKEYS_MACRO_KEY: tap_key((uint8_t)op->a,(uint8_t)op->b,token); pc++; break;
            case AIRKEYS_MACRO_WAIT: pause_ms((uint32_t)op->a,token); pc++; break;
            case AIRKEYS_MACRO_ACTION: {
                uint16_t consumer;
                if (airkeys_action_consumer_usage(op->text,&consumer)) {
                    if (generation==token) (void)airkeys_usb_hid_consumer(consumer);
                    pause_ms(30,token); if (generation==token) (void)airkeys_usb_hid_consumer(0);
                } else {
                    airkeys_keyboard_report_t report;
                    if (airkeys_action_report(op->text,AIRKEYS_HOST_WINDOWS,&report)) tap_key(report.keys[0],report.modifiers,token);
                }
                pc++; break;
            }
            case AIRKEYS_MACRO_MOUSE: {
                airkeys_mouse_report_t mouse={.x=(int16_t)op->a,.y=(int16_t)op->b,.wheel=(int8_t)op->c,.pan=(int8_t)op->d,.buttons=(uint8_t)op->e};
                if (generation==token) (void)airkeys_usb_hid_mouse(&mouse);
                pause_ms(12,token); mouse.x=mouse.y=0; mouse.wheel=mouse.pan=0; mouse.buttons=0;
                if (generation==token) (void)airkeys_usb_hid_mouse(&mouse);
                pc++; break;
            }
            case AIRKEYS_MACRO_REPEAT: repeats[pc]=(uint8_t)op->a; pc++; break;
            case AIRKEYS_MACRO_END: {
                unsigned start=(unsigned)op->a;
                if (start>=program->count || !repeats[start]) return;
                if (--repeats[start]) pc=start+1; else pc++;
                break;
            }
            default: return;
        }
    }
    airkeys_keyboard_report_t key; airkeys_keyboard_neutral(&key); (void)airkeys_usb_hid_keyboard(&key);
    airkeys_mouse_report_t mouse; airkeys_mouse_neutral(&mouse); (void)airkeys_usb_hid_mouse(&mouse);
    (void)airkeys_usb_hid_consumer(0);
}

static void macro_task(void *unused) {
    (void)unused; airkeys_macro_program_t program;
    for (;;) {
        uint32_t token=generation;
        if (xQueueReceive(queue,&program,portMAX_DELAY)!=pdTRUE) continue;
        portENTER_CRITICAL(&state_mux);
        bool run=generation==token;
        if (run) worker_active=true;
        portEXIT_CRITICAL(&state_mux);
        if (!run) continue;
        run_program(&program,token);
        portENTER_CRITICAL(&state_mux);
        worker_active=false;
        portEXIT_CRITICAL(&state_mux);
    }
}

bool airkeys_macro_init(void) {
    if (queue) return true;
    compiler_mutex=xSemaphoreCreateMutex();
    if (!compiler_mutex) return false;
    queue=xQueueCreate(MACRO_QUEUE_DEPTH,sizeof(airkeys_macro_program_t));
    if (!queue) { vSemaphoreDelete(compiler_mutex); compiler_mutex=NULL; return false; }
    if (xTaskCreate(macro_task,"airkeys_macro",MACRO_TASK_STACK,NULL,4,NULL)!=pdPASS) { vQueueDelete(queue); queue=NULL; vSemaphoreDelete(compiler_mutex); compiler_mutex=NULL; return false; }
    return true;
}

bool airkeys_macro_enqueue(const char *script,size_t length) {
    if (!queue || !compiler_mutex || xSemaphoreTake(compiler_mutex,portMAX_DELAY)!=pdTRUE) return false;
    bool accepted=airkeys_macro_compile(script,length,&compiler_buffer) && xQueueSend(queue,&compiler_buffer,0)==pdTRUE;
    xSemaphoreGive(compiler_mutex);
    return accepted;
}

bool airkeys_macro_store(const char *script,size_t length) {
    if (!script || !compiler_mutex || xSemaphoreTake(compiler_mutex,portMAX_DELAY)!=pdTRUE) return false;
    bool valid=airkeys_macro_compile(script,length,&compiler_buffer);
    xSemaphoreGive(compiler_mutex);
    if (!valid) return false;
    nvs_handle_t handle;
    if (nvs_open("macro",NVS_READWRITE,&handle)!=ESP_OK) return false;
    uint8_t record[AIRKEYS_MACRO_MAX_SCRIPT+1]; record[0]=1; memcpy(record+1,script,length);
    esp_err_t err=nvs_set_blob(handle,"slot0",record,length+1);
    if (err==ESP_OK) err=nvs_commit(handle);
    nvs_close(handle);
    memset(record,0,sizeof(record));
    return err==ESP_OK;
}

bool airkeys_macro_load(char *script,size_t capacity,size_t *length) {
    if (!script || !length || capacity>AIRKEYS_MACRO_MAX_SCRIPT) return false;
    nvs_handle_t handle;
    if (nvs_open("macro",NVS_READONLY,&handle)!=ESP_OK) return false;
    uint8_t record[AIRKEYS_MACRO_MAX_SCRIPT+1]; size_t stored=sizeof(record);
    esp_err_t err=nvs_get_blob(handle,"slot0",record,&stored);
    nvs_close(handle);
    if (err!=ESP_OK || stored<2 || stored>sizeof(record) || record[0]!=1 || stored-1>capacity) { memset(record,0,sizeof(record)); return false; }
    stored--;
    if (!compiler_mutex || xSemaphoreTake(compiler_mutex,portMAX_DELAY)!=pdTRUE) { memset(record,0,sizeof(record)); return false; }
    bool valid=airkeys_macro_compile((char *)record+1,stored,&compiler_buffer);
    xSemaphoreGive(compiler_mutex);
    if (!valid) { memset(record,0,sizeof(record)); return false; }
    memcpy(script,record+1,stored); memset(record,0,sizeof(record));
    *length=stored;
    return true;
}

bool airkeys_macro_cancel(void) {
    portENTER_CRITICAL(&state_mux);
    generation++;
    bool was_active=worker_active;
    portEXIT_CRITICAL(&state_mux);
    if (queue) xQueueReset(queue);
    /* Let the worker release any in-flight key before the caller emits new HID state. */
    while (worker_active) vTaskDelay(1);
    return was_active;
}
