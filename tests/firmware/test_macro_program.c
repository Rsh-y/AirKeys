#include "macro_program.h"
#include <assert.h>
#include <string.h>

int main(void) {
    airkeys_macro_program_t p;
    const char valid[]="TEXT Hello, @!\nWAIT 25\nREPEAT 2\nKEY 0x28 0x02\nREPEAT 3\nACTION slide.next\nEND\nEND";
    assert(airkeys_macro_compile(valid,sizeof(valid)-1,&p));
    assert(p.count==8 && p.estimated_ms==1285);
    assert(p.ops[2].opcode==AIRKEYS_MACRO_REPEAT && p.ops[2].b==7);
    assert(p.ops[6].opcode==AIRKEYS_MACRO_END && p.ops[6].a==4);
    assert(!airkeys_macro_compile("WAIT 0",6,&p));
    assert(!airkeys_macro_compile("KEY 0x03",8,&p));
    assert(!airkeys_macro_compile("ACTION shell.launch",19,&p));
    assert(!airkeys_macro_compile("REPEAT 21\nEND",13,&p));
    assert(!airkeys_macro_compile("REPEAT 1\nREPEAT 1\nREPEAT 1\nEND\nEND\nEND",39,&p));
    const char too_slow[]="REPEAT 2\nWAIT 10000\nWAIT 10000\nWAIT 10000\nWAIT 10000\nWAIT 10000\nWAIT 10000\nWAIT 10000\nEND";
    assert(!airkeys_macro_compile(too_slow,sizeof(too_slow)-1,&p));
    char too_long[AIRKEYS_MACRO_MAX_SCRIPT+1]; memset(too_long,'x',sizeof(too_long));
    assert(!airkeys_macro_compile(too_long,sizeof(too_long),&p));
    return 0;
}
