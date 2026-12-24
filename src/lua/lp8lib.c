
#define lp8lib_c
#define LUA_LIB

#include "lprefix.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"

#include "lauxlib.h"
#include "lgc.h"
#include "lobject.h"
#include "lp8lib.h"
#include "lstate.h"
#include "lstring.h"
#include "ltable.h"
#include "lvm.h"

unsigned char *luaP8_memory = NULL;
int luaP8_errorline = 0;
unsigned int (*luaP8_address) (unsigned int address) = NULL;


#define count(L)	cast_int((L)->top - ((L)->ci->func + 1))
#define given(L,i)	(count(L) >= (i))

static inline const TValue *argument (lua_State *L, int i) {
  const TValue *o = L->ci->func + i;
  return o < L->top ? o : luaO_nilobject;
}


static inline lua_Fixed number (lua_State *L, int i) {
  const TValue *o = argument(L, i);
  lua_Fixed x;
  if (ttisnumber(o)) return fixvalue(o);
  return luaO_tofix(o, &x) ? x : 0;
}


static inline int answer (lua_State *L, lua_Fixed x) {
  setfixvalue(L->top, x);
  L->top++;
  return 1;
}


#define QUARTER		4096
#define EIGHTH		2048

static unsigned short sines[QUARTER + 1];
static unsigned short angles[EIGHTH + 1];

static void filltables (void) {
  const double turn = 6.28318530717958647693;
  int i;
  if (angles[EIGHTH] != 0) return;
  for (i = 0; i <= QUARTER; i++)
    sines[i] = (unsigned short)floor(sin(turn * i / (QUARTER * 4)) * 65536.0 + 0.5);
  for (i = 0; i <= EIGHTH; i++)
    angles[i] = (unsigned short)floor(atan((double)i / EIGHTH) / turn * 65536.0 + 0.5);
}


static lua_Fixed downsine (lua_Fixed x) {
  const unsigned int step = (((unsigned int)x + 2) >> 2) & (QUARTER * 4 - 1);
  const unsigned int rest = step & (QUARTER - 1);
  const unsigned int at = step & QUARTER ? QUARTER - rest : rest;
  const lua_Fixed value = sines[at] == 0 && at != 0 ? FIX_ONE : sines[at];
  return step & (QUARTER * 2) ? value : -value;
}


static int p8_sin (lua_State *L) { return answer(L, downsine(number(L, 1))); }
static int p8_cos (lua_State *L) { return answer(L, -downsine(fix_add(number(L, 1), 0x4000))); }


static int p8_atan2 (lua_State *L) {
  const lua_Fixed dx = number(L, 1), dy = number(L, 2);
  const unsigned int across = fix_size(dx);
  const unsigned int down = dy == INT_MIN ? INT_MAX : fix_size(dy);
  int angle;
  if (dx == 0 && dy == 0)
    return answer(L, 0x4000);
  if (down <= across)
    angle = angles[(((unsigned long long)down << 16) / across) >> 5];
  else if (across == 0)
    angle = 0x4000;
  else {
    const unsigned long long steep = ((unsigned long long)down << 16) / across;
    angle = 0x4000 - angles[(0x100000000ULL / steep) >> 5];
  }
  if (dx < 0) angle = 0x8000 - angle;
  if (dy > 0) angle = -angle;
  return answer(L, angle & 0xffff);
}


static int p8_sqrt (lua_State *L) { return answer(L, fix_sqrt(number(L, 1))); }
static int p8_flr (lua_State *L) { return answer(L, number(L, 1) & ~0xffff); }
static int p8_ceil (lua_State *L) { return answer(L, fix_add(number(L, 1), 0xffff) & ~0xffff); }
static int p8_sgn (lua_State *L) { return answer(L, number(L, 1) < 0 ? -FIX_ONE : FIX_ONE); }


static int p8_abs (lua_State *L) {
  const lua_Fixed x = number(L, 1);
  return answer(L, x == INT_MIN ? FIX_MAX : x < 0 ? -x : x);
}


static int p8_min (lua_State *L) {
  const lua_Fixed a = number(L, 1), b = number(L, 2);
  return answer(L, a < b ? a : b);
}


static int p8_max (lua_State *L) {
  const lua_Fixed a = number(L, 1), b = number(L, 2);
  return answer(L, a > b ? a : b);
}


static int p8_mid (lua_State *L) {
  const lua_Fixed a = number(L, 1), b = number(L, 2), c = number(L, 3);
  const lua_Fixed low = a < b ? a : b, high = a < b ? b : a;
  return answer(L, c < low ? low : c > high ? high : c);
}


static int p8_band (lua_State *L) { return answer(L, number(L, 1) & number(L, 2)); }
static int p8_bor (lua_State *L) { return answer(L, number(L, 1) | number(L, 2)); }
static int p8_bxor (lua_State *L) { return answer(L, number(L, 1) ^ number(L, 2)); }
static int p8_bnot (lua_State *L) { return answer(L, ~number(L, 1)); }
static int p8_shl (lua_State *L) { return answer(L, fix_shl(number(L, 1), number(L, 2))); }
static int p8_shr (lua_State *L) { return answer(L, fix_shr(number(L, 1), number(L, 2))); }
static int p8_lshr (lua_State *L) { return answer(L, fix_lshr(number(L, 1), number(L, 2))); }
static int p8_rotl (lua_State *L) { return answer(L, fix_rotl(number(L, 1), number(L, 2))); }
static int p8_rotr (lua_State *L) { return answer(L, fix_rotr(number(L, 1), number(L, 2))); }


#define isplain(o)	(ttistable(o) && hvalue(o)->metatable == NULL)

static int length (lua_State *L) {
  const TValue *t = argument(L, 1);
  return isplain(t) ? cast_int(luaH_getn(hvalue(t))) : cast_int(luaL_len(L, 1));
}


static void setplain (lua_State *L, Table *h, int i, const TValue *value) {
  const TValue *slot = luaH_getint(h, i);
  if (slot == luaO_nilobject) {
    TValue key;
    setivalue(&key, i);
    slot = luaH_newkey(L, h, &key);
  }
  setobj2t(L, cast(TValue *, slot), value);
  luaC_barrierback(L, h, value);
}


static void move (lua_State *L, int to, int from) {
  const TValue *t = argument(L, 1);
  if (isplain(t)) {
    TValue value;
    setobj(L, &value, luaH_getint(hvalue(t), from));
    setplain(L, hvalue(t), to, &value);
  }
  else {
    lua_geti(L, 1, from);
    lua_seti(L, 1, to);
  }
}


static int take (lua_State *L, int i, int size) {
  lua_geti(L, 1, i);
  for (; i < size; i++)
    move(L, i, i + 1);
  lua_pushnil(L);
  lua_seti(L, 1, size);
  return 1;
}


static int p8_add (lua_State *L) {
  int size;
  if (!ttistable(argument(L, 1))) return 0;
  size = length(L);
  if (ttisnil(argument(L, 3))) {
    if (isplain(argument(L, 1)))
      setplain(L, hvalue(argument(L, 1)), size + 1, argument(L, 2));
    else {
      lua_settop(L, 2);
      lua_pushvalue(L, 2);
      lua_seti(L, 1, size + 1);
    }
  }
  else {
    const int at = fix_floor(number(L, 3));
    int i;
    luaL_argcheck(L, at >= 1 && at <= size + 1, 3, "position out of bounds");
    for (i = size; i >= at; i--)
      move(L, i + 1, i);
    lua_pushvalue(L, 2);
    lua_seti(L, 1, at);
  }
  lua_settop(L, 2);
  return 1;
}


static int p8_del (lua_State *L) {
  int size, i;
  if (!ttistable(argument(L, 1))) return 0;
  lua_settop(L, 2);
  size = length(L);
  for (i = 1; i <= size; i++) {
    int same;
    if (isplain(argument(L, 1)))
      same = luaV_equalobj(L, luaH_getint(hvalue(argument(L, 1)), i), argument(L, 2));
    else {
      lua_geti(L, 1, i);
      same = lua_compare(L, -1, 2, LUA_OPEQ);
      lua_settop(L, 2);
    }
    if (same)
      return take(L, i, size);
  }
  lua_pushnil(L);
  return 1;
}


static int p8_deli (lua_State *L) {
  int size, i;
  if (!ttistable(argument(L, 1))) return 0;
  size = length(L);
  i = given(L, 2) ? fix_floor(number(L, 2)) : size;
  if (i >= 1 && i <= size)
    return take(L, i, size);
  lua_pushnil(L);
  return 1;
}


static int p8_count (lua_State *L) {
  int size, i, found = 0;
  if (!ttistable(argument(L, 1))) return 0;
  size = length(L);
  if (!given(L, 2))
    return answer(L, fix_whole(size));
  for (i = 1; i <= size; i++) {
    lua_geti(L, 1, i);
    found += lua_compare(L, -1, 2, LUA_OPEQ);
    lua_pop(L, 1);
  }
  return answer(L, fix_whole(found));
}


int luaP8_nothing (lua_State *L) {
  UNUSED(L);
  return 0;
}


int luaP8_allnext (lua_State *L) {
  CClosure *c = clCvalue(L->ci->func);
  TValue *place = &c->upvalue[1], *last = &c->upvalue[2];
  const TValue *t = &c->upvalue[0];
  int i = fix_floor(fixvalue(place));
  if (isplain(t)) {
    Table *h = hvalue(t);
    const TValue *item = luaH_getint(h, i);
    if (luaV_rawequalobj(item, last)) item = luaH_getint(h, ++i);
    if (ttisnil(item)) {
      const int size = cast_int(luaH_getn(h));
      while (ttisnil(item) && i <= size) item = luaH_getint(h, ++i);
    }
    setobj2s(L, L->top, item);
    L->top++;
  }
  else {
    lua_geti(L, lua_upvalueindex(1), i);
    if (lua_rawequal(L, -1, lua_upvalueindex(3))) {
      lua_pop(L, 1);
      lua_geti(L, lua_upvalueindex(1), ++i);
    }
    while (lua_isnil(L, -1) && i <= luaL_len(L, lua_upvalueindex(1))) {
      lua_pop(L, 1);
      lua_geti(L, lua_upvalueindex(1), ++i);
    }
  }
  setfixvalue(place, fix_whole(i));
  setobj(L, last, L->top - 1);
  luaC_barrier(L, c, last);
  return 1;
}


static int p8_all (lua_State *L) {
  if (ttisnil(argument(L, 1)))
    lua_pushcfunction(L, luaP8_nothing);
  else {
    lua_settop(L, 1);
    lua_pushinteger(L, 1);
    lua_pushnil(L);
    lua_pushcclosure(L, luaP8_allnext, 3);
  }
  return 1;
}


static int p8_inext (lua_State *L) {
  const int i = fix_floor(number(L, 2)) + 1;
  lua_pushinteger(L, i);
  lua_geti(L, 1, i);
  if (!lua_isnil(L, -1)) return 2;
  lua_pushnil(L);
  return 1;
}


static int p8_ipairs (lua_State *L) {
  if (ttisnil(argument(L, 1)))
    lua_pushcfunction(L, luaP8_nothing);
  else
    lua_pushcfunction(L, p8_inext);
  lua_pushvalue(L, 1);
  lua_pushinteger(L, 0);
  return 3;
}


int luaP8_next (lua_State *L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_settop(L, 2);
  if (lua_next(L, 1)) return 2;
  lua_pushnil(L);
  return 1;
}


static int p8_pairs (lua_State *L) {
  if (ttisnil(argument(L, 1))) {
    lua_pushcfunction(L, luaP8_nothing);
    return 1;
  }
  if (luaL_getmetafield(L, 1, "__pairs") != LUA_TNIL) {
    lua_pushvalue(L, 1);
    lua_call(L, 1, 3);
    return 3;
  }
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_pushcfunction(L, luaP8_next);
  lua_pushvalue(L, 1);
  lua_pushnil(L);
  return 3;
}



static const char *text (lua_State *L, int i, size_t *size) {
  return lua_isstring(L, i) ? lua_tolstring(L, i, size) : NULL;
}


static int p8_sub (lua_State *L) {
  size_t size = 0;
  const char *s = text(L, 1, &size);
  const int end = cast_int(size);
  int first, last;
  if (s == NULL) return 0;
  first = given(L, 2) ? fix_floor(number(L, 2)) : 1;
  last = ttisnumber(argument(L, 3)) ? fix_floor(number(L, 3)) : -1;
  if (first < 0) first += end + 1;
  if (first < 1) first = 1;
  if (last < 0) last += end + 1;
  if (last > end) last = end;
  lua_pushlstring(L, s + (first > last ? 0 : first - 1), first > last ? 0 : last - first + 1);
  return 1;
}


int luaP8_stringindex (lua_State *L) {
  size_t size;
  const char *s = text(L, 1, &size);
  lua_Fixed at;
  int i;
  if (s == NULL || !luaO_tofix(argument(L, 2), &at)) return 0;
  i = fix_floor(at);
  if (i < 0) i += cast_int(size) + 1;
  if (i < 1 || (size_t)i > size) return 0;
  lua_pushlstring(L, s + i - 1, 1);
  return 1;
}


static int p8_chr (lua_State *L) {
  const int size = count(L);
  luaL_Buffer b;
  char *s = luaL_buffinitsize(L, &b, size);
  int i;
  for (i = 0; i < size; i++) {
    lua_Fixed code;
    s[i] = cast(char, luaO_tofix(L->ci->func + 1 + i, &code) ? fix_floor(code) : 0);
  }
  luaL_pushresultsize(&b, size);
  return 1;
}


static int p8_ord (lua_State *L) {
  size_t size;
  const char *s = text(L, 1, &size);
  const int first = given(L, 2) ? fix_floor(number(L, 2)) : 1;
  const int amount = given(L, 3) ? fix_floor(number(L, 3)) : 1;
  int i;
  if (s == NULL) {
    lua_pushnil(L);
    return 1;
  }
  if (amount <= 0) return 0;
  luaL_checkstack(L, amount, "string slice too long");
  for (i = first; i < first + amount; i++) {
    if (i >= 1 && (size_t)i <= size) lua_pushinteger(L, cast_uchar(s[i - 1]));
    else lua_pushnil(L);
  }
  return amount;
}


static int p8_split (lua_State *L) {
  size_t size, at = 0;
  const char *s = text(L, 1, &size);
  const TValue *by = argument(L, 2);
  const int convert = !given(L, 3) || lua_toboolean(L, 3);
  int width = 0, parts = 0;
  char separator = ',';
  if (s == NULL) return 0;
  if (ttisnumber(by)) {
    width = fix_floor(fixvalue(by));
    if (width < 1) width = 1;
  }
  else if (ttisstring(by)) {
    if (vslen(by) == 0) width = 1;
    else separator = svalue(by)[0];
  }
  lua_newtable(L);
  while (width != 0 ? at < size : at <= size) {
    size_t end;
    if (width != 0)
      end = size - at < (size_t)width ? size : at + width;
    else {
      const char *found = cast(const char *, memchr(s + at, separator, size - at));
      end = found == NULL ? size : (size_t)(found - s);
    }
    lua_pushlstring(L, s + at, end - at);
    if (convert && end > at) {
      lua_Fixed x;
      if (luaO_tofix(L->top - 1, &x)) setfixvalue(L->top - 1, x);
    }
    lua_rawseti(L, -2, ++parts);
    at = width != 0 ? end : end + 1;
  }
  return 1;
}


static int p8_tostr (lua_State *L) {
  char buffer[32];
  const TValue *o = argument(L, 1);
  const TValue *how = argument(L, 2);
  const int flags = ttisboolean(how) ? bvalue(how) : fix_floor(number(L, 2));
  if (count(L) == 0) {
    lua_pushliteral(L, "");
    return 1;
  }
  switch (ttnov(o)) {
    case LUA_TNIL:
      lua_pushliteral(L, "[nil]");
      return 1;
    case LUA_TBOOLEAN:
      lua_pushstring(L, bvalue(o) ? "true" : "false");
      return 1;
    case LUA_TSTRING:
      lua_pushvalue(L, 1);
      return 1;
    case LUA_TNUMBER: {
      const unsigned int bits = cast(unsigned int, fixvalue(o));
      if ((flags & 3) == 3) sprintf(buffer, "0x%08x", bits);
      else if (flags & 2) sprintf(buffer, "%d", cast_int(bits));
      else if (flags & 1) sprintf(buffer, "0x%04x.%04x", bits >> 16, bits & 0xffff);
      else {
        lua_pushvalue(L, 1);
        lua_tostring(L, -1);
        return 1;
      }
      lua_pushstring(L, buffer);
      return 1;
    }
    default:
      if (luaL_callmeta(L, 1, "__tostring")) return 1;
      if (flags & 1) lua_pushfstring(L, "%s: %p", luaL_typename(L, 1), lua_topointer(L, 1));
      else lua_pushfstring(L, "[%s]", luaL_typename(L, 1));
      return 1;
  }
}


static int p8_tonum (lua_State *L) {
  const TValue *o = argument(L, 1);
  const int flags = fix_floor(number(L, 2));
  if (ttisnumber(o))
    return answer(L, fixvalue(o));
  if (ttisboolean(o))
    return answer(L, bvalue(o) ? FIX_ONE : 0);
  if (ttisstring(o)) {
    lua_Fixed x;
    if (flags & 1) {
      const char *s = svalue(o);
      unsigned int bits = 0;
      for (; *s != '\0'; s++) {
        const int c = cast_uchar(*s) | 0x20;
        bits = (bits << 4) | cast(unsigned int, c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= '0' && c <= '9' ? c - '0' : 0);
      }
      return answer(L, cast(lua_Fixed, flags & 2 ? bits : bits << 16));
    }
    if (flags & 2)
      return answer(L, cast(lua_Fixed, cast(unsigned int, strtoll(svalue(o), NULL, 10))));
    if (luaO_tofix(o, &x))
      return answer(L, x);
    if (flags & 4)
      return answer(L, 0);
  }
  return 0;
}


static int p8_type (lua_State *L) {
  if (count(L) == 0) return 0;
  lua_pushstring(L, luaL_typename(L, 1));
  return 1;
}


static const luaL_Reg functions[] = {
  {"abs", p8_abs}, {"add", p8_add}, {"all", p8_all}, {"atan2", p8_atan2}, {"band", p8_band}, {"bnot", p8_bnot},
  {"bor", p8_bor}, {"bxor", p8_bxor}, {"ceil", p8_ceil}, {"chr", p8_chr}, {"cos", p8_cos}, {"count", p8_count},
  {"del", p8_del}, {"deli", p8_deli}, {"flr", p8_flr}, {"inext", p8_inext}, {"ipairs", p8_ipairs}, {"lshl", p8_shl},
  {"lshr", p8_lshr}, {"max", p8_max}, {"mid", p8_mid}, {"min", p8_min}, {"next", luaP8_next}, {"ord", p8_ord},
  {"pairs", p8_pairs}, {"rotl", p8_rotl}, {"rotr", p8_rotr}, {"sgn", p8_sgn}, {"shl", p8_shl}, {"shr", p8_shr},
  {"sin", p8_sin}, {"split", p8_split}, {"sqrt", p8_sqrt}, {"sub", p8_sub}, {"tonum", p8_tonum}, {"tostr", p8_tostr},
  {"type", p8_type},
  {NULL, NULL}
};


void luaP8_register (lua_State *L) {
  filltables();
  lua_pushglobaltable(L);
  luaL_setfuncs(L, functions, 0);
  lua_pop(L, 1);
}
