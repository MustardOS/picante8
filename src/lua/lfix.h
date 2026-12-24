
#ifndef lfix_h
#define lfix_h

#include <limits.h>
#include <math.h>

typedef int lua_Fixed;

#define FIX_ONE		0x10000
#define FIX_MAX		INT_MAX

#define fix_whole(i)	((lua_Fixed)((unsigned int)(i) << 16))
#define fix_floor(x)	((x) >> 16)
#define fix_iswhole(x)	(((x) & 0xffff) == 0)
#define fix_add(a,b)	((lua_Fixed)((unsigned int)(a) + (unsigned int)(b)))
#define fix_sub(a,b)	((lua_Fixed)((unsigned int)(a) - (unsigned int)(b)))
#define fix_neg(a)	((lua_Fixed)(0u - (unsigned int)(a)))
#define fix_todouble(x)	((double)(x) * (1.0 / 65536.0))

static inline unsigned int fix_size (lua_Fixed x) {
  return x < 0 ? 0u - (unsigned int)x : (unsigned int)x;
}

static inline lua_Fixed fix_fromdouble (double n) {
  const double bits = floor(n * 65536.0);
  if (bits >= -9.0e18 && bits <= 9.0e18)
    return (lua_Fixed)(unsigned int)(long long)bits;
  return 0;
}

static inline lua_Fixed fix_mul (lua_Fixed a, lua_Fixed b) {
  return (lua_Fixed)(unsigned int)((unsigned long long)((long long)a * b) >> 16);
}

static inline lua_Fixed fix_div (lua_Fixed a, lua_Fixed b) {
  long long q;
  if (b == 0)
    return a < 0 ? -FIX_MAX : FIX_MAX;
  q = (long long)a * FIX_ONE / b;
  if (q > FIX_MAX) return FIX_MAX;
  if (q < INT_MIN) return -FIX_MAX;
  return (lua_Fixed)q;
}

static inline lua_Fixed fix_idiv (lua_Fixed a, lua_Fixed b) {
  return fix_div(a, b) & ~0xffff;
}

static inline lua_Fixed fix_mod (lua_Fixed a, lua_Fixed b) {
  const unsigned int size = fix_size(b);
  unsigned int rest;
  if (size == 0) return 0;
  if ((size & (size - 1)) == 0) return (lua_Fixed)((unsigned int)a & (size - 1));
  rest = fix_size(a) % size;
  return (lua_Fixed)(a < 0 && rest != 0 ? size - rest : rest);
}

static inline lua_Fixed fix_sqrt (lua_Fixed x) {
  return x <= 0 ? 0 : (lua_Fixed)sqrt((double)((long long)x * FIX_ONE));
}

static inline lua_Fixed fix_pow (lua_Fixed x, lua_Fixed y) {
  const unsigned int size = fix_size(y);
  unsigned int whole = size >> 16, part = size & 0xffff;
  lua_Fixed result = FIX_ONE, square, root;
  if (y < 0) x = fix_div(FIX_ONE, x);
  for (square = x; whole != 0; whole >>= 1) {
    if (whole & 1) result = fix_mul(result, square);
    square = fix_mul(square, square);
  }
  for (root = x; part != 0; part = (part << 1) & 0xffff) {
    root = fix_sqrt(root);
    if (part & 0x8000) result = fix_mul(result, root);
  }
  return result;
}

static inline lua_Fixed fix_shl (lua_Fixed x, lua_Fixed by) {
  const int n = fix_floor(by);
  if (n >= 32 || n <= -32) return 0;
  return (lua_Fixed)(n >= 0 ? (unsigned int)x << n : (unsigned int)x >> -n);
}

static inline lua_Fixed fix_shr (lua_Fixed x, lua_Fixed by) {
  const int n = fix_floor(by);
  if (n >= 32) return x < 0 ? -1 : 0;
  if (n <= -32) return 0;
  return n >= 0 ? x >> n : (lua_Fixed)((unsigned int)x << -n);
}

static inline lua_Fixed fix_lshr (lua_Fixed x, lua_Fixed by) {
  const int n = fix_floor(by);
  if (n >= 32 || n <= -32) return 0;
  return (lua_Fixed)(n >= 0 ? (unsigned int)x >> n : (unsigned int)x << -n);
}

static inline lua_Fixed fix_rotl (lua_Fixed x, lua_Fixed by) {
  const int n = fix_floor(by) & 31;
  return (lua_Fixed)(n ? ((unsigned int)x << n) | ((unsigned int)x >> (32 - n)) : (unsigned int)x);
}

static inline lua_Fixed fix_rotr (lua_Fixed x, lua_Fixed by) {
  return fix_rotl(x, fix_whole(-fix_floor(by)));
}

#endif
