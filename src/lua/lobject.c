/*
** $Id: lobject.c,v 2.113.1.1 2017/04/19 17:29:57 roberto Exp $
** Some generic functions over Lua objects
** See Copyright Notice in lua.h
*/

#define lobject_c
#define LUA_CORE

#include "lprefix.h"


#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "lua.h"

#include "lctype.h"
#include "ldebug.h"
#include "ldo.h"
#include "lmem.h"
#include "lobject.h"
#include "lstate.h"
#include "lstring.h"
#include "lvm.h"



LUAI_DDEF const TValue luaO_nilobject_ = {NILCONSTANT};


/*
** converts an integer to a "floating point byte", represented as
** (eeeeexxx), where the real value is (1xxx) * 2^(eeeee - 1) if
** eeeee != 0 and (xxx) otherwise.
*/
int luaO_int2fb (unsigned int x) {
  int e = 0;  /* exponent */
  if (x < 8) return x;
  while (x >= (8 << 4)) {  /* coarse steps */
    x = (x + 0xf) >> 4;  /* x = ceil(x / 16) */
    e += 4;
  }
  while (x >= (8 << 1)) {  /* fine steps */
    x = (x + 1) >> 1;  /* x = ceil(x / 2) */
    e++;
  }
  return ((e+1) << 3) | (cast_int(x) - 8);
}


/* converts back */
int luaO_fb2int (int x) {
  return (x < 8) ? x : ((x & 7) + 8) << ((x >> 3) - 1);
}


/*
** Computes ceil(log2(x))
*/
int luaO_ceillog2 (unsigned int x) {
  static const lu_byte log_2[256] = {  /* log_2[i] = ceil(log2(i - 1)) */
    0,1,2,2,3,3,3,3,4,4,4,4,4,4,4,4,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
    6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,
    7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,
    7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,
    8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
    8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
    8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
    8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8
  };
  int l = 0;
  x--;
  while (x >= 256) { l += 8; x >>= 8; }
  return l + log_2[x];
}


int luaO_tofix (const TValue *o, lua_Fixed *out) {
  TValue v;
  if (ttisnumber(o)) {
    *out = fixvalue(o);
    return 1;
  }
  if (ttisstring(o) && luaO_str2num(svalue(o), &v) == vslen(o) + 1) {
    *out = fixvalue(&v);
    return 1;
  }
  return 0;
}


void luaO_arith (lua_State *L, int op, const TValue *p1, const TValue *p2,
                 TValue *res) {
  lua_Fixed a, b;
  if (luaO_tofix(p1, &a) && luaO_tofix(p2, &b)) {
    switch (op) {
      case LUA_OPADD: a = fix_add(a, b); break;
      case LUA_OPSUB: a = fix_sub(a, b); break;
      case LUA_OPMUL: a = fix_mul(a, b); break;
      case LUA_OPDIV: a = fix_div(a, b); break;
      case LUA_OPIDIV: a = fix_idiv(a, b); break;
      case LUA_OPMOD: a = fix_mod(a, b); break;
      case LUA_OPPOW: a = fix_pow(a, b); break;
      case LUA_OPUNM: a = fix_neg(a); break;
      case LUA_OPBAND: a = a & b; break;
      case LUA_OPBOR: a = a | b; break;
      case LUA_OPBXOR: a = a ^ b; break;
      case LUA_OPBNOT: a = ~a; break;
      case LUA_OPSHL: a = fix_shl(a, b); break;
      case LUA_OPSHR: a = fix_shr(a, b); break;
      case LUA_OPLSHR: a = fix_lshr(a, b); break;
      case LUA_OPROTL: a = fix_rotl(a, b); break;
      case LUA_OPROTR: a = fix_rotr(a, b); break;
      default: lua_assert(0);
    }
    setfixvalue(res, a);
    return;
  }
  /* could not perform raw operation; try metamethod */
  lua_assert(L != NULL);  /* should not fail when folding (compile time) */
  if (op == LUA_OPLSHR || op == LUA_OPROTL || op == LUA_OPROTR)
    luaG_opinterror(L, p1, p2, "perform arithmetic on");
  luaT_trybinTM(L, p1, p2, res, cast(TMS, (op - LUA_OPADD) + TM_ADD));
}


int luaO_hexavalue (int c) {
  if (lisdigit(c)) return c - '0';
  else return (ltolower(c) - 'a') + 10;
}


static const char *readdigits (const char *s, int base, unsigned int *bits) {
  unsigned int whole = 0;
  unsigned long long part = 0, scale = 1;
  int digits = 0;
  for (;; s++, digits++) {
    const int c = cast_uchar(*s);
    if (!lisxdigit(c) || luaO_hexavalue(c) >= base) break;
    whole = whole * base + luaO_hexavalue(c);
  }
  if (*s == '.')
    for (s++; ; s++, digits++) {
      const int c = cast_uchar(*s);
      if (!lisxdigit(c) || luaO_hexavalue(c) >= base) break;
      if (scale < 20000000000000ULL) {
        part = part * base + luaO_hexavalue(c);
        scale *= base;
      }
    }
  if (digits == 0) return NULL;
  *bits = (whole << 16) + cast(unsigned int, (part << 16) / scale);
  return s;
}


size_t luaO_str2num (const char *s, TValue *o) {
  const char *e = s;
  unsigned int bits;
  int neg = 0;
  while (lisspace(cast_uchar(*e))) e++;
  if (*e == '-') { e++; neg = 1; }
  else if (*e == '+') e++;
  if (e[0] == '0' && (e[1] == 'x' || e[1] == 'X'))
    e = readdigits(e + 2, 16, &bits);
  else if (e[0] == '0' && (e[1] == 'b' || e[1] == 'B'))
    e = readdigits(e + 2, 2, &bits);
  else {
    const char *digits = e;
    e = readdigits(e, 10, &bits);
    if (e != NULL && (*e == 'e' || *e == 'E')) {
      const char *exponent = e + 1 + (e[1] == '-' || e[1] == '+');
      if (!lisdigit(cast_uchar(*exponent))) return 0;
      bits = cast(unsigned int, fix_fromdouble(strtod(digits, NULL)));
      for (e = exponent; lisdigit(cast_uchar(*e)); e++) ;
    }
  }
  if (e == NULL) return 0;
  while (lisspace(cast_uchar(*e))) e++;
  if (*e != '\0') return 0;
  setfixvalue(o, cast(lua_Fixed, neg ? 0u - bits : bits));
  return (e - s) + 1;
}


int luaO_utf8esc (char *buff, unsigned long x) {
  int n = 1;  /* number of bytes put in buffer (backwards) */
  lua_assert(x <= 0x10FFFF);
  if (x < 0x80)  /* ascii? */
    buff[UTF8BUFFSZ - 1] = cast(char, x);
  else {  /* need continuation bytes */
    unsigned int mfb = 0x3f;  /* maximum that fits in first byte */
    do {  /* add continuation bytes */
      buff[UTF8BUFFSZ - (n++)] = cast(char, 0x80 | (x & 0x3f));
      x >>= 6;  /* remove added bits */
      mfb >>= 1;  /* now there is one less bit available in first byte */
    } while (x > mfb);  /* still needs continuation byte? */
    buff[UTF8BUFFSZ - n] = cast(char, (~mfb << 1) | x);  /* add first byte */
  }
  return n;
}


/* maximum length of the conversion of a number to a string */
#define MAXNUMBER2STR	16


void luaO_tostring (lua_State *L, StkId obj) {
  char buff[MAXNUMBER2STR];
  char *end = buff + sizeof(buff), *at = end;
  const lua_Fixed value = fixvalue(obj);
  const unsigned long long scaled = (unsigned long long)fix_size(value) * 10000;
  const unsigned int rest = cast(unsigned int, scaled & 0xffff);
  unsigned int number = cast(unsigned int, scaled >> 16);
  unsigned int whole, part;
  number += rest > 0x8000 || (rest == 0x8000 && (number & 1));
  if (((fix_size(value) + 6) & 0xffff) <= 12)
    number = ((fix_size(value) + 6) >> 16) * 10000;
  whole = number / 10000;
  part = number % 10000;
  if (part != 0) {
    int digits = 4;
    for (; part % 10 == 0; part /= 10) digits--;
    for (; digits > 0; digits--, part /= 10) *--at = cast(char, '0' + part % 10);
    *--at = '.';
  }
  do { *--at = cast(char, '0' + whole % 10); } while ((whole /= 10) != 0);
  if (value < 0) *--at = '-';
  setsvalue2s(L, obj, luaS_newlstr(L, at, end - at));
}


static void pushstr (lua_State *L, const char *str, size_t l) {
  setsvalue2s(L, L->top, luaS_newlstr(L, str, l));
  luaD_inctop(L);
}


/*
** this function handles only '%d', '%c', '%f', '%p', and '%s'
   conventional formats, plus Lua-specific '%I' and '%U'
*/
const char *luaO_pushvfstring (lua_State *L, const char *fmt, va_list argp) {
  int n = 0;
  for (;;) {
    const char *e = strchr(fmt, '%');
    if (e == NULL) break;
    pushstr(L, fmt, e - fmt);
    switch (*(e+1)) {
      case 's': {  /* zero-terminated string */
        const char *s = va_arg(argp, char *);
        if (s == NULL) s = "(null)";
        pushstr(L, s, strlen(s));
        break;
      }
      case 'c': {  /* an 'int' as a character */
        char buff = cast(char, va_arg(argp, int));
        if (lisprint(cast_uchar(buff)))
          pushstr(L, &buff, 1);
        else  /* non-printable character; print its code */
          luaO_pushfstring(L, "<\\%d>", cast_uchar(buff));
        break;
      }
      case 'd': {  /* an 'int' */
        setivalue(L->top, va_arg(argp, int));
        goto top2str;
      }
      case 'I': {  /* a 'lua_Integer' */
        setivalue(L->top, cast(lua_Integer, va_arg(argp, l_uacInt)));
        goto top2str;
      }
      case 'f': {  /* a 'lua_Number' */
        setfltvalue(L->top, cast_num(va_arg(argp, l_uacNumber)));
      top2str:  /* convert the top element to a string */
        luaD_inctop(L);
        luaO_tostring(L, L->top - 1);
        break;
      }
      case 'p': {  /* a pointer */
        char buff[4*sizeof(void *) + 8]; /* should be enough space for a '%p' */
        void *p = va_arg(argp, void *);
        int l = lua_pointer2str(buff, sizeof(buff), p);
        pushstr(L, buff, l);
        break;
      }
      case 'U': {  /* an 'int' as a UTF-8 sequence */
        char buff[UTF8BUFFSZ];
        int l = luaO_utf8esc(buff, cast(long, va_arg(argp, long)));
        pushstr(L, buff + UTF8BUFFSZ - l, l);
        break;
      }
      case '%': {
        pushstr(L, "%", 1);
        break;
      }
      default: {
        luaG_runerror(L, "invalid option '%%%c' to 'lua_pushfstring'",
                         *(e + 1));
      }
    }
    n += 2;
    fmt = e+2;
  }
  luaD_checkstack(L, 1);
  pushstr(L, fmt, strlen(fmt));
  if (n > 0) luaV_concat(L, n + 1);
  return svalue(L->top - 1);
}


const char *luaO_pushfstring (lua_State *L, const char *fmt, ...) {
  const char *msg;
  va_list argp;
  va_start(argp, fmt);
  msg = luaO_pushvfstring(L, fmt, argp);
  va_end(argp);
  return msg;
}


/* number of chars of a literal string without the ending \0 */
#define LL(x)	(sizeof(x)/sizeof(char) - 1)

#define RETS	"..."
#define PRE	"[string \""
#define POS	"\"]"

#define addstr(a,b,l)	( memcpy(a,b,(l) * sizeof(char)), a += (l) )

void luaO_chunkid (char *out, const char *source, size_t bufflen) {
  size_t l = strlen(source);
  if (*source == '=') {  /* 'literal' source */
    if (l <= bufflen)  /* small enough? */
      memcpy(out, source + 1, l * sizeof(char));
    else {  /* truncate it */
      addstr(out, source + 1, bufflen - 1);
      *out = '\0';
    }
  }
  else if (*source == '@') {  /* file name */
    if (l <= bufflen)  /* small enough? */
      memcpy(out, source + 1, l * sizeof(char));
    else {  /* add '...' before rest of name */
      addstr(out, RETS, LL(RETS));
      bufflen -= LL(RETS);
      memcpy(out, source + 1 + l - bufflen, bufflen * sizeof(char));
    }
  }
  else {  /* string; format as [string "source"] */
    const char *nl = strchr(source, '\n');  /* find first new line (if any) */
    addstr(out, PRE, LL(PRE));  /* add prefix */
    bufflen -= LL(PRE RETS POS) + 1;  /* save space for prefix+suffix+'\0' */
    if (l < bufflen && nl == NULL) {  /* small one-line source? */
      addstr(out, source, l);  /* keep it */
    }
    else {
      if (nl != NULL) l = nl - source;  /* stop at first newline */
      if (l > bufflen) l = bufflen;
      addstr(out, source, l);
      addstr(out, RETS, LL(RETS));
    }
    memcpy(out, POS, (LL(POS) + 1) * sizeof(char));
  }
}

