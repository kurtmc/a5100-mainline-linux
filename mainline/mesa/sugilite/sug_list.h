/* SPDX-License-Identifier: MIT */
/* Writing a list. Its entries are pairs of 32 bit words. */
#ifndef SUG_LIST_H
#define SUG_LIST_H

#include "util/macros.h"
#include "util/u_dynarray.h"

static inline void
sug_reg(struct util_dynarray *l, unsigned number, uint32_t value)
{
   uint32_t *w = util_dynarray_grow(l, uint32_t, 2);
   w[0] = number << 16 | 0xf000;
   w[1] = value;
}

/* The first value goes to a register, the others all to the next one */
static inline void
sug_after(struct util_dynarray *l, unsigned number, uint32_t first, const void *values, unsigned count)
{
   const uint32_t *v = values;
   unsigned pairs = count / 2;
   uint32_t *w = util_dynarray_grow(l, uint32_t, 2 + 2 * pairs);
   assert(pairs < 256);
   w[0] = number << 16 | 0xf000 | pairs << 4 | 7;
   w[1] = first;
   memcpy(w + 2, v, pairs * 8);
   if (count & 1)
      sug_reg(l, number + 1, v[count - 1]);
}

static inline void
sug_constant(struct util_dynarray *l, unsigned number, const float *value)
{
   uint32_t *w = util_dynarray_grow(l, uint32_t, 6);
   w[0] = 0x450u << 16 | 0xf000 | 2 << 4 | 6;
   w[1] = number;
   memcpy(w + 2, value, 16);
}

/* Goes through another list first */
static inline void
sug_through(struct util_dynarray *l, uint32_t address, uint32_t entries)
{
   uint32_t *w = util_dynarray_grow(l, uint32_t, 2);
   w[0] = entries << 3 | 1;
   w[1] = address;
}

#endif
