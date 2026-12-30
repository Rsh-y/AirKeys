#ifndef AIRKEYS_MACRO_PROGRAM_H
#define AIRKEYS_MACRO_PROGRAM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { AIRKEYS_MACRO_MAX_SCRIPT=235, AIRKEYS_MACRO_MAX_OPS=64, AIRKEYS_MACRO_MAX_TEXT=48,
       AIRKEYS_MACRO_MAX_ACTION=48, AIRKEYS_MACRO_MAX_RUNTIME_MS=120000 };
typedef enum { AIRKEYS_MACRO_TEXT, AIRKEYS_MACRO_KEY, AIRKEYS_MACRO_WAIT,
               AIRKEYS_MACRO_ACTION, AIRKEYS_MACRO_MOUSE, AIRKEYS_MACRO_REPEAT,
               AIRKEYS_MACRO_END } airkeys_macro_opcode_t;
typedef struct {
    airkeys_macro_opcode_t opcode;
    int32_t a, b, c, d, e;
    char text[AIRKEYS_MACRO_MAX_TEXT+1];
} airkeys_macro_op_t;
typedef struct { uint8_t count; uint32_t estimated_ms; airkeys_macro_op_t ops[AIRKEYS_MACRO_MAX_OPS]; } airkeys_macro_program_t;

/* Script commands: TEXT <ASCII>, KEY <usage-hex> [modifier-hex], WAIT <ms>,
   ACTION <named-action>, MOUSE <x> <y> <wheel> <pan> <buttons>, REPEAT <1..20>, END. */
bool airkeys_macro_compile(const char *script, size_t length, airkeys_macro_program_t *out);

#endif
