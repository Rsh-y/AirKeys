#ifndef AIRKEYS_MACRO_ENGINE_H
#define AIRKEYS_MACRO_ENGINE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Compiles and queues one bounded script. Only authenticated Macro-role clients call this. */
bool airkeys_macro_init(void);
bool airkeys_macro_enqueue(const char *script, size_t length);
bool airkeys_macro_store(const char *script, size_t length);
bool airkeys_macro_load(char *script, size_t capacity, size_t *length);
bool airkeys_macro_cancel(void);

#endif
