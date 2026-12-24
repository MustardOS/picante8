#ifndef lp8lib_h
#define lp8lib_h

#include "lua.h"

extern unsigned char *luaP8_memory;
extern unsigned int (*luaP8_address) (unsigned int address);

extern int luaP8_errorline;

LUAI_FUNC int luaP8_allnext (lua_State *L);
LUAI_FUNC int luaP8_next (lua_State *L);
LUAI_FUNC int luaP8_nothing (lua_State *L);
LUAI_FUNC int luaP8_stringindex (lua_State *L);
LUAI_FUNC void luaP8_register (lua_State *L);

#endif
