#include "macro_program.h"
#include "mode_actions.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t op_index; uint8_t repeat_count; uint32_t child_ms; } repeat_scope_t;

static char *skip_spaces(char *p) { while (*p==' ' || *p=='\t') ++p; return p; }
static bool parse_integer(char **cursor, long minimum, long maximum, long *value)
{
    char *p=skip_spaces(*cursor);
    if (!*p) return false;
    errno=0; char *end=NULL;
    long parsed=strtol(p,&end,0);
    if (errno || end==p || parsed<minimum || parsed>maximum) return false;
    if (*end && *end!=' ' && *end!='\t') return false;
    *value=parsed; *cursor=end; return true;
}
static bool parse_word(char **cursor, const char *word)
{
    size_t length=strlen(word);
    if (strncmp(*cursor,word,length)!=0 || ((*cursor)[length] && (*cursor)[length]!=' ' && (*cursor)[length]!='\t')) return false;
    *cursor=skip_spaces(*cursor+length); return true;
}
static bool parse_action(const char *text)
{
    size_t length=strlen(text);
    if (!length || length>AIRKEYS_MACRO_MAX_ACTION) return false;
    for (size_t i=0;i<length;i++) {
        const unsigned char c=(unsigned char)text[i];
        if (!((c>='a'&&c<='z') || c=='.' || c=='_')) return false;
    }
    return true;
}
static bool parse_line(char *line, airkeys_macro_program_t *program, repeat_scope_t scopes[2], unsigned *depth)
{
    char *p=skip_spaces(line);
    if (!*p) return true;
    airkeys_macro_op_t op={0};
    uint32_t cost=0;
    if (parse_word(&p,"TEXT")) {
        size_t n=strlen(p);
        if (!n || n>AIRKEYS_MACRO_MAX_TEXT) return false;
        for (size_t i=0;i<n;i++) if ((unsigned char)p[i]<0x20 || (unsigned char)p[i]>0x7e) return false;
        op.opcode=AIRKEYS_MACRO_TEXT; memcpy(op.text,p,n+1); cost=(uint32_t)n*60u;
    } else if (parse_word(&p,"KEY")) {
        long usage, modifiers=0;
        if (!parse_integer(&p,0x04,0x65,&usage)) return false;
        p=skip_spaces(p);
        if (*p && !parse_integer(&p,0,0xff,&modifiers)) return false;
        if (*skip_spaces(p)) return false;
        op.opcode=AIRKEYS_MACRO_KEY; op.a=(int32_t)usage; op.b=(int32_t)modifiers; cost=60;
    } else if (parse_word(&p,"WAIT")) {
        long milliseconds;
        if (!parse_integer(&p,1,10000,&milliseconds) || *skip_spaces(p)) return false;
        op.opcode=AIRKEYS_MACRO_WAIT; op.a=(int32_t)milliseconds; cost=(uint32_t)milliseconds;
    } else if (parse_word(&p,"ACTION")) {
        if (!parse_action(p)) return false;
        airkeys_key_chord_t chord; uint16_t consumer;
        if (!airkeys_action_lookup(p,AIRKEYS_HOST_WINDOWS,&chord) && !airkeys_action_consumer_usage(p,&consumer)) return false;
        op.opcode=AIRKEYS_MACRO_ACTION; memcpy(op.text,p,strlen(p)+1); cost=100;
    } else if (parse_word(&p,"MOUSE")) {
        long x,y,wheel,pan,buttons;
        if (!parse_integer(&p,-32768,32767,&x) || !parse_integer(&p,-32768,32767,&y) ||
            !parse_integer(&p,-127,127,&wheel) || !parse_integer(&p,-127,127,&pan) ||
            !parse_integer(&p,0,31,&buttons) || *skip_spaces(p)) return false;
        op.opcode=AIRKEYS_MACRO_MOUSE; op.a=(int32_t)x; op.b=(int32_t)y; op.c=(int32_t)wheel; op.d=(int32_t)pan; op.e=(int32_t)buttons; cost=60;
    } else if (parse_word(&p,"REPEAT")) {
        long count;
        if (*depth>=2 || !parse_integer(&p,1,20,&count) || *skip_spaces(p) || program->count>=AIRKEYS_MACRO_MAX_OPS) return false;
        op.opcode=AIRKEYS_MACRO_REPEAT; op.a=(int32_t)count;
        scopes[*depth]=(repeat_scope_t){ .op_index=program->count, .repeat_count=(uint8_t)count, .child_ms=0 };
        (*depth)++;
    } else if (!strcmp(p,"END")) {
        if (!*depth || program->count>=AIRKEYS_MACRO_MAX_OPS) return false;
        op.opcode=AIRKEYS_MACRO_END; op.a=scopes[*depth-1].op_index;
        const repeat_scope_t scope=scopes[*depth-1]; (*depth)--;
        cost=scope.child_ms*(uint32_t)scope.repeat_count;
        program->ops[scope.op_index].b=program->count;
    } else return false;

    if (program->count>=AIRKEYS_MACRO_MAX_OPS) return false;
    program->ops[program->count++]=op;
    if (cost) {
        if (*depth) scopes[*depth-1].child_ms += cost;
        else program->estimated_ms += cost;
    }
    return program->estimated_ms<=AIRKEYS_MACRO_MAX_RUNTIME_MS &&
        (!*depth || scopes[*depth-1].child_ms<=AIRKEYS_MACRO_MAX_RUNTIME_MS);
}

bool airkeys_macro_compile(const char *script, size_t length, airkeys_macro_program_t *out)
{
    if (!script || !out || !length || length>AIRKEYS_MACRO_MAX_SCRIPT) return false;
    for (size_t i=0;i<length;i++) if (!script[i] || ((unsigned char)script[i]<0x09) ||
        ((unsigned char)script[i]>0x0d && (unsigned char)script[i]<0x20)) return false;
    memset(out,0,sizeof(*out));
    char source[AIRKEYS_MACRO_MAX_SCRIPT+1]; memcpy(source,script,length); source[length]='\0';
    repeat_scope_t scopes[2]={0}; unsigned depth=0;
    char *line=source;
    while (line) {
        char *next=strchr(line,'\n');
        if (next) *next++='\0';
        size_t n=strlen(line); if (n && line[n-1]=='\r') line[n-1]='\0';
        if (!parse_line(line,out,scopes,&depth)) { memset(out,0,sizeof(*out)); return false; }
        line=next;
    }
    if (depth || !out->count || out->estimated_ms>AIRKEYS_MACRO_MAX_RUNTIME_MS) {
        memset(out,0,sizeof(*out)); return false;
    }
    return true;
}
