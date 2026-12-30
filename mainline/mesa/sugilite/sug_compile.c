/* SPDX-License-Identifier: MIT */
/*
 * From NIR to the instructions of the chip. All branches and loops are gone before this, so a program is one straight line:
 * NIR -> struct ins with "values" -> values joined -> registers -> words and the operand table.
 */
#include "sug.h"

#include <math.h>
#include <stdarg.h>

#include "compiler/nir/nir.h"
#include "compiler/nir/nir_builder.h"
#include "util/ralloc.h"

enum op { ADD = 0x01, SUM = 0x02, MUL = 0x03, RCP = 0x04, RSQ = 0x05, EXP = 0x07, LOG = 0x08, MOV = 0x0c, SELECT = 0x0f, MAX = 0x1c, MIN = 0x1d, CMP = 0x1e, TEX = 0x20, KILL = 0x2a };
enum { LT, LE, GT, GE, EQ, NE };
enum file { TEMP = 0, ADDRESS = 2, INOUT = 4, CONSTANT = 8 };
enum { TEMPS = 8, NEVER = 1 << 30 };

/* Where one component of an operand comes from */
struct part { enum { NOTHING, VALUE, CONST, NUMBER } kind; bool neg; uint8_t c; uint16_t n; float f; };
struct operand { struct part p[4]; };

/* What an instruction makes: up to four numbers that end up in one register */
struct value {
   bool inout;                  /* has to be a v register */
   bool input, output;          /* and it is this one */
   uint8_t reg, place[4], mask;
   int first, last;
};

struct ins {
   enum op op;
   uint8_t mask, kind, unit;
   int to;                      /* a value, or -1 */
   struct operand s[4];         /* SELECT: 0 where s[2] "kind" s[3] holds, 1 elsewhere. KILL: only 2 and 3 */
};

struct cmp { bool known; uint8_t kind; bool invert; struct operand a, b; };

struct compiler {
   void *mem;
   const nir_shader *nir;
   struct sug_program *p;
   bool pixel, scratch;
   bool flat;                   /* the vertex program has w = 1 everywhere */
   struct util_dynarray ins, values;
   struct part (*def)[4];
   struct cmp *cmp;             /* by value */
   int inputs[SUG_IO];          /* value for each input register, or -1 */
   struct part out[SUG_IO][4];
};

#define INS(c, i) util_dynarray_element(&(c)->ins, struct ins, i)
#define VAL(c, i) util_dynarray_element(&(c)->values, struct value, i)
#define COUNT(c) ((int)util_dynarray_num_elements(&(c)->ins, struct ins))
#define VALUES(c) ((int)util_dynarray_num_elements(&(c)->values, struct value))
#define EACH(i, mask) for (int i = 0; i < 4; i++) if ((mask) >> i & 1)

static void PRINTFLIKE(2, 3)
fail(struct compiler *c, const char *format, ...)
{
   va_list a;
   if (c->p->error)
      return;
   va_start(a, format);
   c->p->error = ralloc_vasprintf(c->p, format, a);
   va_end(a);
}

/* --- Operands --- */

static struct part number(float f) { return (struct part){ .kind = NUMBER, .f = f }; }
static struct part negative(struct part p) { if (p.kind == NUMBER) p.f = -p.f; else p.neg = !p.neg; return p; }
static struct operand all(struct part p) { return (struct operand){ { p, p, p, p } }; }

/* Numbers that an operand can have without a constant */
static int
built_in(struct part p)
{
   float f = fabsf(p.f);
   return p.kind != NUMBER ? -1 : f == 0 ? 0 : f == .5f ? 1 : f == 1 ? 2 : -1;
}

/* An operand names one register and one sign, and gets built-in numbers for xyz together or for w */
static bool
fits(const struct operand *o, unsigned care)
{
   const struct part *from = NULL;
   int sign = -1, known = -1;

   EACH(i, care) {
      const struct part *p = &o->p[i];
      int k = built_in(*p), s = -1;
      if (p->kind == NUMBER && k < 0)
         return false;
      if (i < 3) {
         if (known >= 0 && known != (k >= 0))
            return false;
         known = k >= 0;
      }
      if (k < 0) {
         if (from && (from->kind != p->kind || from->n != p->n))
            return false;
         from = p;
         s = p->neg;
      } else if (k > 0)
         s = p->f < 0;
      if (s >= 0 && sign >= 0 && s != sign)
         return false;
      if (s >= 0)
         sign = s;
   }
   return true;
}

static bool uses_const(const struct operand *o, unsigned care) { EACH(i, care) if (o->p[i].kind == CONST) return true; return false; }
static bool uses_inout(struct compiler *c, const struct operand *o, unsigned care) { EACH(i, care) if (o->p[i].kind == VALUE && VAL(c, o->p[i].n)->inout) return true; return false; }

/* Puts the numbers into the program's own constants, if one of them can hold them all */
static void
numbers_to_constant(struct compiler *c, struct operand *o, unsigned care)
{
   struct sug_program *p = c->p;
   unsigned todo = 0;
   int at[4];

   if (fits(o, care))
      return;
   EACH(i, care) if (o->p[i].kind == NUMBER) todo |= 1 << i;
   if (!todo)
      return;
   for (unsigned n = 0; n <= p->constants - p->uniforms; n++) {
      float room[4] = { NAN, NAN, NAN, NAN };
      bool ok = true;
      if (p->uniforms + n >= SUG_CONSTANTS) {
         fail(c, "too many constants");
         return;
      }
      if (n < p->constants - p->uniforms)
         memcpy(room, p->fixed[n], sizeof room);
      EACH(i, todo) {
         at[i] = -1;
         for (int k = 0; k < 4 && at[i] < 0; k++) if (room[k] == o->p[i].f) at[i] = k;
         for (int k = 0; k < 4 && at[i] < 0; k++) if (isnan(room[k])) { room[k] = o->p[i].f; at[i] = k; }
         ok &= at[i] >= 0;
      }
      if (!ok)
         continue;
      memcpy(p->fixed[n], room, sizeof room);
      p->constants = MAX2(p->constants, p->uniforms + n + 1);
      EACH(i, todo) o->p[i] = (struct part){ .kind = CONST, .n = p->uniforms + n, .c = at[i] };
      return;
   }
}

/* --- Making instructions --- */

static int
new_value(struct compiler *c, unsigned mask)
{
   struct value v = { .mask = mask };
   util_dynarray_append(&c->values, v);
   c->cmp = reralloc(c->mem, c->cmp, struct cmp, VALUES(c));
   c->cmp[VALUES(c) - 1].known = false;
   return VALUES(c) - 1;
}

static struct ins *
emit(struct compiler *c, enum op op, int to, unsigned mask)
{
   struct ins i = { .op = op, .to = to, .mask = mask };
   util_dynarray_append(&c->ins, i);
   return INS(c, COUNT(c) - 1);
}

/* Writes any four parts into a value, with as few instructions as they allow */
static void
gather(struct compiler *c, int to, const struct operand *from, unsigned care)
{
   struct operand o = *from;

   EACH(i, care) if (o.p[i].kind == NOTHING) care &= ~(1 << i);
   while (care) {
      unsigned mask = 0;
      struct operand now;
      EACH(i, care) {
         struct operand try = o;
         numbers_to_constant(c, &try, mask | 1 << i);
         if (c->p->error)
            return;
         if (fits(&try, mask | 1 << i)) {
            mask |= 1 << i;
            now = try;
         }
      }
      emit(c, MOV, to, mask)->s[0] = now;
      care &= ~mask;
   }
}

static struct operand
own_register(struct compiler *c, const struct operand *o, unsigned care)
{
   struct operand r = { 0 };
   int v = new_value(c, care);
   gather(c, v, o, care);
   EACH(i, care) r.p[i] = (struct part){ .kind = VALUE, .n = v, .c = i };
   return r;
}

static struct operand
make_fit(struct compiler *c, struct operand o, unsigned care)
{
   numbers_to_constant(c, &o, care);
   return fits(&o, care) ? o : own_register(c, &o, care);
}

/* An instruction reads one constant and one v register at most */
static void
make_pair(struct compiler *c, struct operand *a, struct operand *b, unsigned care)
{
   *a = make_fit(c, *a, care);
   *b = make_fit(c, *b, care);
   if ((uses_const(a, care) && uses_const(b, care)) || (uses_inout(c, a, care) && uses_inout(c, b, care)))
      *b = own_register(c, b, care);
}

static struct operand
result(int v, unsigned mask)
{
   struct operand r = { 0 };
   EACH(i, mask) r.p[i] = (struct part){ .kind = VALUE, .n = v, .c = i };
   return r;
}

static struct operand
calculate(struct compiler *c, enum op op, struct operand a, struct operand b, unsigned mask)
{
   int v = new_value(c, mask);
   struct ins *i;
   make_pair(c, &a, &b, mask);
   i = emit(c, op, v, mask);
   i->s[0] = a;
   i->s[1] = b;
   return result(v, mask);
}

/* One number from one operand, the same in all components */
static struct operand
scalar(struct compiler *c, enum op op, struct operand a)
{
   int v = new_value(c, 1);
   a = make_fit(c, a, 15);
   emit(c, op, v, 1)->s[0] = a;
   return result(v, 1);
}

static struct operand
choose(struct compiler *c, unsigned kind, struct operand a, struct operand b, struct operand yes, struct operand no, unsigned mask)
{
   int v = new_value(c, mask);
   struct ins *i;
   make_pair(c, &a, &b, mask);
   make_pair(c, &yes, &no, mask);
   i = emit(c, SELECT, v, mask);
   i->kind = kind;
   i->s[0] = yes;
   i->s[1] = no;
   i->s[2] = a;
   i->s[3] = b;
   return result(v, mask);
}

static struct operand
compare(struct compiler *c, unsigned kind, bool invert, struct operand a, struct operand b, unsigned mask)
{
   struct operand one = all(number(1)), zero = all(number(0)), r = choose(c, kind, a, b, invert ? zero : one, invert ? one : zero, mask);
   struct ins *i = INS(c, COUNT(c) - 1);
   c->cmp[i->to] = (struct cmp){ true, kind, invert, i->s[2], i->s[3] };
   return r;
}

/* The comparison that made a condition, if all its components come from one */
static bool
find_compare(struct compiler *c, const struct operand *cond, unsigned mask, struct cmp *found)
{
   int v = -1;
   EACH(i, mask) {
      if (cond->p[i].kind != VALUE || cond->p[i].neg || (v >= 0 && cond->p[i].n != v))
         return false;
      v = cond->p[i].n;
   }
   if (v < 0 || !c->cmp[v].known)
      return false;
   *found = c->cmp[v];
   EACH(i, mask) {
      found->a.p[i] = c->cmp[v].a.p[cond->p[i].c];
      found->b.p[i] = c->cmp[v].b.p[cond->p[i].c];
   }
   return fits(&found->a, mask) && fits(&found->b, mask);
}

/* --- NIR --- */

static struct operand
source(struct compiler *c, const nir_alu_instr *alu, unsigned n)
{
   struct operand o = { 0 };
   for (unsigned i = 0; i < MIN2(nir_ssa_alu_instr_src_components(alu, n), 4); i++)
      o.p[i] = c->def[alu->src[n].src.ssa->index][alu->src[n].swizzle[i]];
   return o;
}

static struct operand
dot(struct compiler *c, struct operand a, struct operand b, unsigned components)
{
   struct operand t;
   if (components == 2) {
      t = calculate(c, MUL, a, b, 3);
      return calculate(c, ADD, all(t.p[0]), all(t.p[1]), 1);
   }
   t = calculate(c, MUL, a, b, components == 3 ? 7 : 15);
   if (components == 3)
      t.p[3] = number(0);
   return scalar(c, SUM, t);
}

static void
do_alu(struct compiler *c, const nir_alu_instr *alu)
{
   unsigned n = alu->def.num_components, mask = BITFIELD_MASK(n);
   struct operand a = { 0 }, b = { 0 }, d = { 0 }, r = { 0 }, one = all(number(1)), zero = all(number(0));
   struct part *def = c->def[alu->def.index];
   unsigned inputs = nir_op_infos[alu->op].num_inputs;
   struct cmp cmp;

   if (inputs > 0) a = source(c, alu, 0);
   if (inputs > 1) b = source(c, alu, 1);
   if (inputs > 2) d = source(c, alu, 2);

   switch (alu->op) {
   case nir_op_mov: r = a; break;
   case nir_op_fneg: for (int i = 0; i < 4; i++) r.p[i] = negative(a.p[i]); break;
   case nir_op_vec2: case nir_op_vec3: case nir_op_vec4:
      for (unsigned i = 0; i < n; i++) r.p[i] = c->def[alu->src[i].src.ssa->index][alu->src[i].swizzle[0]];
      break;
   case nir_op_fadd: r = calculate(c, ADD, a, b, mask); break;
   case nir_op_fsub: for (int i = 0; i < 4; i++) b.p[i] = negative(b.p[i]); r = calculate(c, ADD, a, b, mask); break;
   case nir_op_fmul: r = calculate(c, MUL, a, b, mask); break;
   case nir_op_fmin: r = calculate(c, MIN, a, b, mask); break;
   case nir_op_fmax: r = calculate(c, MAX, a, b, mask); break;
   case nir_op_fabs: for (int i = 0; i < 4; i++) b.p[i] = negative(a.p[i]); r = calculate(c, MAX, a, b, mask); break;
   case nir_op_fsat: r = calculate(c, MIN, calculate(c, MAX, a, zero, mask), one, mask); break;
   case nir_op_fdot2: r = dot(c, a, b, 2); break;
   case nir_op_fdot3: r = dot(c, a, b, 3); break;
   case nir_op_fdot4: r = dot(c, a, b, 4); break;
   case nir_op_frcp: {
      /* 1 / (1 / root(x)) is x * (1 / root(x)), without waiting for the slow unit again. With x = 0 that is 0 * infinite, which is 0 on the chip. */
      const nir_alu_instr *root = nir_src_as_alu(alu->src[0].src);
      r = root && root->op == nir_op_frsq ? calculate(c, MUL, all(source(c, root, 0).p[0]), all(a.p[0]), 1) : scalar(c, RCP, all(a.p[0]));
      break;
   }
   case nir_op_frsq: r = scalar(c, RSQ, all(a.p[0])); break;
   case nir_op_fexp2: r = scalar(c, EXP, all(a.p[0])); break;
   case nir_op_flog2: r = scalar(c, LOG, all(a.p[0])); break;
   case nir_op_ffloor: {
      /* The chip's own rounding makes whole numbers for addresses only. The fraction of a number has 16 bits: 1.5 * 2^16 leaves no room for it. */
      struct operand large = all(number(98304)), t = calculate(c, ADD, a, large, mask);
      t = calculate(c, ADD, t, all(number(-98304)), mask);
      r = choose(c, LT, a, t, calculate(c, ADD, t, all(number(-1)), mask), t, mask);
      break;
   }
   case nir_op_slt: r = compare(c, LT, false, a, b, mask); break;
   case nir_op_sge: r = compare(c, GE, false, a, b, mask); break;
   case nir_op_seq: r = compare(c, EQ, false, a, b, mask); break;
   case nir_op_sne: r = compare(c, EQ, true, a, b, mask); break;
   case nir_op_fcsel:
      if (find_compare(c, &a, mask, &cmp))
         r = choose(c, cmp.kind, cmp.a, cmp.b, cmp.invert ? d : b, cmp.invert ? b : d, mask);
      else
         r = choose(c, EQ, a, zero, d, b, mask);
      break;
   default: fail(c, "no instruction for %s", nir_op_infos[alu->op].name); return;
   }
   memcpy(def, r.p, sizeof r.p);
}

static int
input(struct compiler *c, unsigned reg)
{
   if (c->inputs[reg] < 0) {
      int v = new_value(c, 15);
      *VAL(c, v) = (struct value){ .inout = true, .input = true, .reg = reg, .place = { 0, 1, 2, 3 }, .mask = 15 };
      c->inputs[reg] = v;
   }
   return c->inputs[reg];
}

static void
do_intrinsic(struct compiler *c, const nir_intrinsic_instr *in)
{
   struct part *def = nir_intrinsic_infos[in->intrinsic].has_dest ? c->def[in->def.index] : NULL;
   struct operand a = { 0 };
   struct cmp cmp;
   struct ins *i;

   switch (in->intrinsic) {
   case nir_intrinsic_load_barycentric_pixel: case nir_intrinsic_load_barycentric_centroid: break;   /* the chip has one way */
   case nir_intrinsic_load_input:
   case nir_intrinsic_load_interpolated_input:
   case nir_intrinsic_load_frag_coord: {
      bool place = in->intrinsic == nir_intrinsic_load_frag_coord;
      nir_src offset = in->src[in->intrinsic == nir_intrinsic_load_interpolated_input];
      unsigned reg, first = place ? 0 : nir_intrinsic_component(in);
      if (!place && !nir_src_is_const(offset)) { fail(c, "an input whose number is calculated"); return; }
      if (c->pixel) {
         unsigned slot = place ? VARYING_SLOT_POS : nir_intrinsic_io_semantics(in).location + nir_src_as_uint(offset);
         for (reg = 1; reg < c->p->inputs && c->p->slot[reg] != slot; reg++) {}
         if (reg < SUG_IO) c->p->slot[reg] = slot;
      } else
         reg = nir_intrinsic_base(in) + nir_src_as_uint(offset);
      if (reg >= SUG_IO) { fail(c, "too many inputs"); return; }
      c->p->inputs = MAX2(c->p->inputs, reg + 1);
      int v = input(c, reg);
      for (unsigned k = 0; k < in->def.num_components; k++) def[k] = (struct part){ .kind = VALUE, .n = v, .c = first + k };
      if (place) {
         /* The chip gives only the depth, in v0. The vertex program sends the place on the screen, times w. */
         struct operand at = result(v, 15), w = c->flat ? all(number(1)) : all(scalar(c, RCP, all(at.p[3])).p[0]);
         a = c->flat ? at : calculate(c, MUL, at, w, 3);
         def[0] = a.p[0];
         def[1] = a.p[1];
         def[2] = (struct part){ .kind = VALUE, .n = input(c, 0), .c = 2 };
         def[3] = w.p[0];
      }
      break;
   }
   case nir_intrinsic_load_front_face: def[0] = number(1); break;
   case nir_intrinsic_load_uniform: {
      unsigned base = nir_intrinsic_base(in);
      if (nir_src_is_const(in->src[0])) {
         base += (unsigned)nir_src_as_float(in->src[0]);
         if (base >= c->p->uniforms) { fail(c, "uniform %u of %u", base, c->p->uniforms); return; }
         for (unsigned k = 0; k < in->def.num_components; k++) def[k] = (struct part){ .kind = CONST, .n = base, .c = k };
         break;
      }
      /* The chip did not follow a calculated number in any way that was tried. So the number is compared with each possible one. */
      unsigned mask = BITFIELD_MASK(in->def.num_components), many = nir_intrinsic_range(in);
      struct operand which = all(c->def[in->src[0].ssa->index][0]);
      if (!many || many > 32 || base + many > c->p->uniforms) { fail(c, "one of %u uniforms from %u", many, base); return; }
      for (unsigned n = 0; n < many; n++) {
         struct operand one = { 0 };
         EACH(k, mask) one.p[k] = (struct part){ .kind = CONST, .n = base + n, .c = k };
         a = n ? choose(c, EQ, which, all(number(n)), one, a, mask) : one;
      }
      memcpy(def, a.p, sizeof a.p);
      break;
   }
   case nir_intrinsic_store_output: {
      struct nir_io_semantics io = nir_intrinsic_io_semantics(in);
      unsigned location = io.location + (nir_src_is_const(in->src[1]) ? nir_src_as_uint(in->src[1]) : 0), first = nir_intrinsic_component(in);
      int reg = -1;
      if (c->pixel) {
         if (location == FRAG_RESULT_COLOR || location == FRAG_RESULT_DATA0) reg = 1;
         else if (location == FRAG_RESULT_DEPTH) { reg = 0; first = 2; c->p->depth = true; }
      } else
         for (unsigned k = 0; k < c->p->outputs && reg < 0; k++) if (c->p->slot[k] == location) reg = k;
      if (reg < 0)
         break;
      for (unsigned k = 0; k < in->num_components; k++)
         if (nir_intrinsic_write_mask(in) >> k & 1) c->out[reg][first + k] = c->def[in->src[0].ssa->index][k];
      break;
   }
   case nir_intrinsic_terminate:
   case nir_intrinsic_demote:
      i = emit(c, KILL, -1, 1);
      i->kind = EQ;
      i->s[2] = i->s[3] = all(number(0));
      c->p->kills = true;
      break;
   case nir_intrinsic_terminate_if:
   case nir_intrinsic_demote_if:
      /* the pixel goes where the comparison holds */
      a = all(c->def[in->src[0].ssa->index][0]);
      if (!find_compare(c, &a, 1, &cmp)) {
         a = make_fit(c, a, 1);
         cmp = (struct cmp){ true, NE, false, a, all(number(0)) };
      } else if (cmp.invert)
         cmp.kind = cmp.kind == LT ? GE : cmp.kind == GE ? LT : NE;
      i = emit(c, KILL, -1, 1);
      i->kind = cmp.kind;
      i->s[2] = cmp.a;
      i->s[3] = cmp.b;
      c->p->kills = true;
      break;
   default: fail(c, "no instruction for %s", nir_intrinsic_infos[in->intrinsic].name);
   }
}

static void
do_texture(struct compiler *c, const nir_tex_instr *tex)
{
   int at = nir_tex_instr_src_index(tex, nir_tex_src_coord), v;
   struct operand a;
   struct part *from;
   struct ins *i;

   if (at < 0 || tex->sampler_dim == GLSL_SAMPLER_DIM_CUBE || tex->sampler_dim == GLSL_SAMPLER_DIM_3D || (tex->op != nir_texop_tex && tex->op != nir_texop_txb && tex->op != nir_texop_txl)) {
      fail(c, "texture access of kind %u, dimension %u", tex->op, tex->sampler_dim);
      return;
   }
   if (tex->texture_index >= SUG_UNITS) { fail(c, "texture unit %u", tex->texture_index); return; }
   from = c->def[tex->src[at].src.ssa->index];
   a = make_fit(c, (struct operand){ { from[0], from[1], from[1], from[1] } }, 15);
   v = new_value(c, 15);
   VAL(c, v)->inout = true;
   i = emit(c, TEX, v, 15);
   i->unit = tex->texture_index;
   i->s[0] = a;
   c->p->units |= 1 << tex->texture_index;
   a = result(v, 15);
   memcpy(c->def[tex->def.index], a.p, sizeof a.p);
}

/* --- Joining values --- */

static bool broadcasts(enum op op) { return op == SUM || op == RCP || op == RSQ || op == EXP || op == LOG; }
static bool is_slow(unsigned op) { return op == RCP || op == RSQ || op == EXP || op == LOG; }
static unsigned operands(enum op op) { return op == SELECT ? 15 : op == KILL ? 12 : op == ADD || op == MUL || op == MIN || op == MAX ? 3 : 1; }
/* The components of its operands that an instruction looks at. */
static unsigned care_of(const struct ins *i) { return broadcasts(i->op) || i->op == TEX ? 15 : i->mask; }

static bool
reads(const struct ins *i, int v)
{
   unsigned care = care_of(i);
   EACH(s, operands(i->op)) EACH(k, care) if (i->s[s].p[k].kind == VALUE && i->s[s].p[k].n == v) return true;
   return false;
}

static void
drop_unused(struct compiler *c)
{
   uint8_t *used = rzalloc_array(c->mem, uint8_t, VALUES(c));

   for (int n = COUNT(c) - 1; n >= 0; n--) {
      struct ins *i = INS(c, n);
      if (i->to >= 0 && !VAL(c, i->to)->output) {
         if (i->op != TEX) i->mask &= used[i->to];
         if (!used[i->to] || !i->mask) { i->op = 0; continue; }
      }
      unsigned care = care_of(i);
      EACH(s, operands(i->op)) EACH(k, care) if (i->s[s].p[k].kind == VALUE) used[i->s[s].p[k].n] |= 1 << i->s[s].p[k].c;
   }
   int to = 0;
   for (int n = 0; n < COUNT(c); n++) if (INS(c, n)->op) *INS(c, to++) = *INS(c, n);
   c->ins.size = to * sizeof(struct ins);
   for (int v = 0; v < VALUES(c); v++) if (!VAL(c, v)->input && !VAL(c, v)->output && !VAL(c, v)->inout) VAL(c, v)->mask = used[v];
}

/* "a = x + y, b.w = a.x" becomes "b.w = x + y" */
static void
join(struct compiler *c)
{
   for (int n = 0; n < COUNT(c); n++) {
      struct ins *mov = INS(c, n), *made = NULL, new;
      int v = -1, at = -1;
      bool ok = mov->op == MOV;

      EACH(k, mov->mask) {
         const struct part *p = &mov->s[0].p[k];
         ok &= p->kind == VALUE && !p->neg && (v < 0 || p->n == v);
         v = p->n;
      }
      if (!ok || v < 0 || VAL(c, v)->inout)
         continue;
      for (int m = 0; m < COUNT(c) && ok; m++) {
         struct ins *i = INS(c, m);
         if (i->to == v) { ok &= !made; made = i; at = m; }
         if (m != n && reads(i, v)) ok = false;
      }
      if (!ok || !made || at > n)
         continue;
      const struct value *d = VAL(c, mov->to);
      if (d->output && c->pixel) for (int m = at + 1; m < COUNT(c) && ok; m++) {
         /* the register may still hold an input */
         struct ins *i = INS(c, m);
         if (c->inputs[d->reg] >= 0 && m != n && reads(i, c->inputs[d->reg])) ok = false;
      }
      new = *made;
      new.to = mov->to;
      new.mask = mov->mask;
      if (!broadcasts(made->op)) {
         EACH(s, operands(made->op)) {
            memset(&new.s[s], 0, sizeof new.s[s]);
            EACH(k, mov->mask) new.s[s].p[k] = made->s[s].p[mov->s[0].p[k].c];
            ok &= fits(&new.s[s], mov->mask);
         }
      } else if (d->inout && is_slow(made->op))
         ok = false;
      if (!ok)
         continue;
      *made = new;
      mov->op = 0;
      mov->to = -1;
      mov->mask = 0;
   }
   drop_unused(c);
}

/* --- Registers --- */

static void
lives(struct compiler *c)
{
   for (int v = 0; v < VALUES(c); v++) { VAL(c, v)->first = VAL(c, v)->input ? -1 : NEVER; VAL(c, v)->last = VAL(c, v)->output ? NEVER : -1; }
   for (int n = 0; n < COUNT(c); n++) {
      struct ins *i = INS(c, n);
      unsigned care = care_of(i);
      EACH(s, operands(i->op)) EACH(k, care) if (i->s[s].p[k].kind == VALUE) VAL(c, i->s[s].p[k].n)->last = MAX2(VAL(c, i->s[s].p[k].n)->last, n);
      if (i->to >= 0) VAL(c, i->to)->first = MIN2(VAL(c, i->to)->first, n);
   }
}

/*
 * While a program waits for a texture, the chip runs others, and they use the same r registers. Only v registers belong to a pixel.
 * So what is made before such a wait and used after it goes there. The wait is at the first instruction that reads the texture's result.
 */
static void
keep_over_waits(struct compiler *c)
{
   lives(c);
   for (int n = 0; n < COUNT(c); n++) {
      const struct ins *i = INS(c, n);
      int wait = NEVER;
      if (i->op != TEX) continue;
      for (int m = n + 1; m < COUNT(c) && wait == NEVER; m++) if (reads(INS(c, m), i->to)) wait = m;
      if (wait == NEVER) continue;
      for (int v = 0; v < VALUES(c); v++) if (!VAL(c, v)->input && !VAL(c, v)->output && VAL(c, v)->first < wait && VAL(c, v)->last >= wait && VAL(c, v)->last != NEVER) VAL(c, v)->inout = true;
   }
}

static bool
give_registers(struct compiler *c)
{
   int busy[TEMPS][4], busy_v[SUG_IO];
   int temps = c->scratch ? TEMPS - 1 : TEMPS;

   for (int r = 0; r < TEMPS; r++) for (int k = 0; k < 4; k++) busy[r][k] = -1;
   for (int r = 0; r < SUG_IO; r++) busy_v[r] = -1;
   lives(c);
   for (int n = 0; n < COUNT(c); n++) {
      struct ins *i = INS(c, n);
      struct value *v = i->to >= 0 ? VAL(c, i->to) : NULL;
      if (!v || v->first != n || v->output)
         continue;
      if (!v->inout) {
         int best = -1, cost = NEVER, want = util_bitcount(v->mask);
         for (int r = 0; r < temps; r++) {
            unsigned room = 0;
            for (int k = 0; k < 4; k++) if (busy[r][k] <= n) room |= 1 << k;
            if ((int)util_bitcount(room) < want)
               continue;
            int now = util_bitcount(room) - want + ((room & v->mask) == v->mask ? 0 : 8);
            if (now < cost) { cost = now; best = r; }
         }
         if (best >= 0) {
            unsigned room = 0;
            for (int k = 0; k < 4; k++) if (busy[best][k] <= n) room |= 1 << k;
            v->reg = best;
            EACH(k, v->mask) {
               int to = (room & v->mask) == v->mask ? k : ffs(room) - 1;
               v->place[k] = to;
               room &= ~(1 << to);
            }
            EACH(k, v->mask) busy[best][v->place[k]] = MAX2(v->last, n + 1);
            continue;
         }
         if (!c->pixel) { fail(c, "too many registers"); return false; }
         v->inout = true;
      }
      /* A v register: the first is the place and the depth, the second gets the colour, and inputs stay until they were read */
      int r;
      for (r = 1; r < SUG_IO; r++) {
         bool ok = busy_v[r] <= n && (c->inputs[r] < 0 || VAL(c, c->inputs[r])->last <= n);
         for (int o = 0; o < VALUES(c) && ok; o++) { struct value *w = VAL(c, o); if (w->output && w->reg == r && w->first < v->last) ok = false; }
         if (ok) break;
      }
      if (r == SUG_IO) { fail(c, "too many registers"); return false; }
      v->reg = r;
      for (int k = 0; k < 4; k++) v->place[k] = k;
      busy_v[r] = MAX2(v->last, n + 1);
   }
   return true;
}

/* --- Words --- */

/*
 * A vertex program finds in v0 where its outputs (x) and its inputs (y) are and has to put that into a0. An operand A is relative to a0.x
 * with 1 in bits 24 to 27, to a0.y with 2. With bit 31 of the high word this is about the result instead.
 */
#define OUTPUT_LO (1u << 24)
#define OUTPUT_HI (1u << 31)

struct writer {
   struct compiler *c;
   int ready[3][SUG_IO + 1];    /* r, a, v: the first instruction that may read it */
   uint32_t loading;            /* v registers with a texture on its way */
   bool conflict;
};

static void
word(struct writer *w, uint32_t lo, uint32_t hi)
{
   struct sug_program *p = w->c->p;
   if (p->length >= SUG_CODE) { fail(w->c, "too long"); return; }
   p->code[p->length][0] = lo;
   p->code[p->length++][1] = hi;
}

unsigned
sug_table_entry(uint32_t *table, uint32_t *care, unsigned *entries, uint32_t value, uint32_t bits)
{
   unsigned i;

   for (i = 0; i < *entries; i++)
      if (!((table[i] ^ value) & bits & care[i])) {
         table[i] = (table[i] & ~bits) | (value & bits);
         care[i] |= bits;
         return i;
      }
   if (i == SUG_TABLE)
      return i;
   table[i] = value;
   care[i] = bits;
   return (*entries)++;
}

static uint32_t
table_entry(struct writer *w, uint32_t value, uint32_t care)
{
   struct sug_program *p = w->c->p;
   unsigned i = sug_table_entry(p->table, p->care, &p->entries, value, care);

   if (i < SUG_TABLE)
      return i;
   fail(w->c, "too many kinds of operands");
   return 0;
}

struct coded { enum file file; unsigned number; uint32_t sel, sel_care; unsigned known, known_care; bool neg, neg_care, wait; uint8_t relative; };

static struct coded
code_operand(struct writer *w, const struct operand *o, unsigned care)
{
   struct coded d = { .file = TEMP, .sel = 0xe4 };
   EACH(i, care) {
      const struct part *p = &o->p[i];
      int k = built_in(*p);
      d.known_care |= i == 3 ? 2 : 1;
      d.sel_care |= 3 << 2 * i;
      if (k >= 0) {
         d.known |= i == 3 ? 2 : 1;
         if (k > 0) { d.neg = p->f < 0; d.neg_care = true; }
      } else {
         d.neg = p->neg;
         d.neg_care = true;
         k = p->c;
         if (p->kind == CONST) { d.file = CONSTANT; d.number = p->n; }
         else { const struct value *v = VAL(w->c, p->n); d.file = v->inout ? INOUT : TEMP; d.number = v->reg; k = v->place[p->c]; }
      }
      d.sel = (d.sel & ~(3 << 2 * i)) | k << 2 * i;
   }
   if (d.file == INOUT && !w->c->pixel) d.relative = 2;
   if (d.file == INOUT) d.wait = w->loading >> d.number & 1;
   return d;
}

/*
 * May the next instruction not come yet? All measured on the chip:
 * - The slow unit takes a new operation only every fourth place.
 * - Its result arrives with that of the instruction three places later. If both go to r registers, the slow one is lost.
 * - An instruction that reads a v register and writes one of the registers it reads, r or v, gets something else if the second before
 *   it wrote any v register.
 * - An instruction that reads a v register gets something else if the two before it wrote v registers, and also if the one before it
 *   read and wrote v registers and the third before it wrote one. One that waits for a texture may come at once,
 *   and a texture's result does not count as written.
 */
static bool
too_early(const struct writer *w, enum op op, enum file file, bool reads_v, bool same)
{
   const struct sug_program *p = w->c->p;
   unsigned before[4] = { 0 };
   bool writes_v = op == TEX || (file == INOUT && op != CMP), read[4] = { false }, wrote[4] = { false };

   for (unsigned i = 1; i < 4 && i <= p->length; i++) {
      uint32_t lo = p->code[p->length - i][0], hi = p->code[p->length - i][1];
      before[i] = hi >> 20 & 63;
      wrote[i] = before[i] && before[i] != TEX && before[i] != CMP && before[i] != KILL && (hi >> 16 & 15) == 8;
      read[i] = before[i] && before[i] != KILL && ((hi >> 5 & 7) == INOUT >> 1 || ((operands(before[i]) & 2 || before[i] == CMP) && (lo >> 20 & 15) == INOUT));
   }
   if (is_slow(op) && (is_slow(before[1]) || is_slow(before[2]) || is_slow(before[3]))) return true;
   if (!is_slow(op) && !writes_v && is_slow(before[3])) return true;
   if (reads_v && same && wrote[2]) return true;
   return reads_v && wrote[1] && (wrote[2] || (read[1] && wrote[3]));
}

static void
instruction(struct writer *w, enum op op, enum file file, unsigned to, unsigned kind, unsigned mask, const struct coded *a, const struct coded *b, uint32_t lo, uint32_t hi)
{
   static const uint8_t index[] = { [TEMP] = 0, [ADDRESS] = 1, [INOUT] = 2 };
   uint32_t value, care = 15u << 26;
   int now = w->c->p->length, slow = is_slow(op) ? 4 : 1;     /* places until an r register may be read */
   bool reads_v = false, same = false;
   bool wait = a->wait || (b && b->wait);
   struct coded after[2];

   /* An instruction that waits for a texture must not write a v register. A move that writes nothing waits for it. */
   if (wait && file == INOUT) {
      after[0] = *a;
      if (b) after[1] = *b;
      for (int s = 0; s < (b ? 2 : 1); s++) {
         if (after[s].wait) instruction(w, MOV, TEMP, 0, 0, 0, &after[s], NULL, 0, 0);
         after[s].wait = false;
      }
      a = &after[0];
      b = b ? &after[1] : NULL;
      wait = false;
   }

   for (int s = 0; s < 2; s++) {
      const struct coded *o = s ? b : a;
      if (!o || o->file == CONSTANT || o->known == o->known_care) continue;
      now = MAX2(now, w->ready[index[o->file]][o->number]);
      reads_v |= o->file == INOUT;
      same |= o->file == file && op != CMP && o->number == to;
   }
   while ((int)w->c->p->length < now || too_early(w, op, file, reads_v && !wait, same)) word(w, 0, 0);
   if (wait) {
      if (a->wait) w->loading &= ~(1u << a->number);
      if (b && b->wait) w->loading &= ~(1u << b->number);
   }
   value = (uint32_t)mask << 26 | a->sel << 13 | a->known << 21 | (uint32_t)a->neg << 25 | (b ? b->sel | b->known << 8 | (uint32_t)b->neg << 12 : 0xe4);
   care |= a->sel_care << 13 | a->known_care << 21 | (uint32_t)a->neg_care << 25 | (b ? b->sel_care | b->known_care << 8 | (uint32_t)b->neg_care << 12 : 0);
   lo |= table_entry(w, value, care) | (uint32_t)a->relative << 24 | (a->number & 15) << 28 | (b ? b->number << 12 | b->file << 20 : 0);
   hi |= (uint32_t)op << 20 | kind << 16 | to << 8 | (a->file >> 1) << 5 | (a->file == CONSTANT ? a->number >> 4 : 0) | (uint32_t)wait << 29;
   word(w, lo, hi);
   if (sug_debug & SUG_DEBUG_WIDE) for (int n = 0; n < 5; n++) word(w, 0, 0);
   if (op != CMP && op != TEX) w->ready[index[file]][to] = MAX2(w->ready[index[file]][to], (int)w->c->p->length - 1 + (file == INOUT ? MAX2(slow, 2) : slow));
}

static bool from_register(const struct coded *o, enum file file) { return o->file == file && o->known != o->known_care; }

/* Both operands. They cannot both be v registers, and an input of a vertex program can only be the first one. Then one goes through the last r register. */
static bool
code_pair(struct writer *w, const struct operand *s, unsigned mask, struct coded *a, struct coded *b, bool swap)
{
   *a = code_operand(w, &s[0], mask);
   *b = code_operand(w, &s[1], mask);
   if (!from_register(b, INOUT) || (w->c->pixel && !from_register(a, INOUT)))
      return true;
   if (swap && !from_register(a, INOUT)) {
      struct coded t = *a;
      *a = *b;
      *b = t;
      return true;
   }
   if (!w->c->scratch) {
      w->conflict = true;
      return false;
   }
   instruction(w, MOV, TEMP, TEMPS - 1, 0, mask, b, NULL, 0, 0);
   *a = code_operand(w, &s[0], mask);
   *b = (struct coded){ .file = TEMP, .number = TEMPS - 1, .sel = 0xe4, .sel_care = b->sel_care, .known_care = b->known_care, .neg_care = true };
   return true;
}

/* Waits for textures that these operands need. A move that writes nothing does it. */
static void
settle(struct writer *w, const struct operand *s, unsigned which, unsigned care)
{
   EACH(n, which) {
      struct coded a = code_operand(w, &s[n], care);
      if (a.wait) instruction(w, MOV, TEMP, 0, 0, 0, &a, NULL, 0, 0);
   }
}

static void
copy_out(struct writer *w, unsigned to, unsigned mask)
{
   struct coded a = { .file = TEMP, .number = TEMPS - 1, .sel = 0xe4 };
   EACH(k, mask) { a.sel_care |= 3 << 2 * k; a.known_care |= k == 3 ? 2 : 1; }
   a.neg_care = true;
   instruction(w, MOV, INOUT, to, 8, mask, &a, NULL, w->c->pixel ? 0 : OUTPUT_LO, w->c->pixel ? 0 : OUTPUT_HI);
}

static void
write_code(struct compiler *c, struct writer *w)
{
   if (!c->pixel) {
      struct coded a = { .file = INOUT, .sel = 0xe4, .sel_care = 0xff, .known_care = 3, .neg_care = true };
      instruction(w, MOV, ADDRESS, 0, 4, 15, &a, NULL, 0, 0);
      word(w, 0, 0);
   }
   for (int n = 0; n < COUNT(c); n++) {
      struct ins i = *INS(c, n);
      const struct value *to = i.to >= 0 ? VAL(c, i.to) : NULL;
      enum file file = to && to->inout ? INOUT : TEMP;
      unsigned reg = to ? to->reg : 0, mask = 0, kind = file == INOUT ? 8 : 0;
      bool output = to && to->output && !c->pixel, through = false;

      /* An instruction works on the component where the result goes */
      if (to && !broadcasts(i.op) && i.op != TEX) {
         struct ins old = i;
         memset(i.s, 0, sizeof i.s);
         EACH(k, old.mask) {
            mask |= 1 << to->place[k];
            for (int s = 0; s < 4; s++) i.s[s].p[to->place[k]] = old.s[s].p[k];
         }
      } else if (to) {
         EACH(k, i.mask) mask |= 1 << to->place[k];
      } else {
         mask = i.mask;
      }

      /* A vertex program cannot go from an input to an output at once, and a slow result only goes to an r register */
      if (output) {
         unsigned care = broadcasts(i.op) ? 15 : mask;
         through = uses_inout(c, &i.s[0], care) || (operands(i.op) & 2 && uses_inout(c, &i.s[1], care));
      }
      through |= file == INOUT && is_slow(i.op);
      if (through && !c->scratch) { w->conflict = true; return; }
      if (through) { file = TEMP; reg = TEMPS - 1; kind = 0; }
      const uint32_t out_lo = output && !through ? OUTPUT_LO : 0, out_hi = output && !through ? OUTPUT_HI : 0;

      /* A wait forgets r registers and the result of a comparison */
      if (i.op == SELECT) settle(w, i.s, 15, mask);
      else if (i.op == TEX) settle(w, i.s, 1, 15);
      else if (operands(i.op) == 3 && w->loading) settle(w, i.s, 3, mask);
      else if (i.op == KILL) settle(w, i.s, 12, mask);

      if (i.op == SELECT || i.op == KILL) {
         struct coded a, b;
         if (!code_pair(w, &i.s[2], mask, &a, &b, false))
            return;
         instruction(w, CMP, TEMP, 0, i.kind, mask, &a, &b, 0, 0xff00);
         if (i.op == KILL) { word(w, 2, 0x02a7f000); word(w, 0, 0x5000); word(w, 0, 0xd000); continue; }
      }

      struct coded a, b;
      if (!(operands(i.op) & 2))
         a = code_operand(w, &i.s[0], broadcasts(i.op) || i.op == TEX ? 15 : mask);
      else if (!code_pair(w, &i.s[0], mask, &a, &b, i.op != SELECT))
         return;
      if (i.op == TEX) {
         instruction(w, TEX, INOUT, reg, 0, 15, &a, NULL, i.unit << 18, i.unit << 14);
         w->loading |= 1u << reg;
         w->ready[2][reg] = c->p->length;
         continue;
      }
      instruction(w, i.op, file, reg, kind, mask, &a, operands(i.op) & 2 ? &b : NULL, out_lo, out_hi);
      if (through) copy_out(w, to->reg, mask);
   }
}

/* --- The whole way --- */

static void
print(struct compiler *c)
{
   static const char *kinds[] = { "  where a<b:", "  where a<=b:", "  where a>b:", "  where a>=b:", "  where a==b:", "  where a!=b:" };
   static const char *names[0x40] = { [ADD] = "add", [SUM] = "sum", [MUL] = "mul", [RCP] = "rcp", [RSQ] = "rsq", [EXP] = "exp", [LOG] = "log", [MOV] = "mov", [SELECT] = "select", [MAX] = "max", [MIN] = "min", [TEX] = "tex", [KILL] = "kill" };
   for (int n = 0; n < COUNT(c); n++) {
      struct ins *i = INS(c, n);
      fprintf(stderr, "%3d %-6s", n, names[i->op]);
      if (i->to >= 0) { fprintf(stderr, " %d", i->to); fprintf(stderr, "(%s%u).", VAL(c, i->to)->inout ? "v" : "r", VAL(c, i->to)->reg); EACH(k, i->mask) fputc("xyzw"[k], stderr); }
      EACH(s, operands(i->op)) {
         fputs(s == 2 ? kinds[i->kind] : ",", stderr);
         EACH(k, care_of(i)) {
            const struct part *p = &i->s[s].p[k];
            if (p->kind == NUMBER) fprintf(stderr, " %g", p->f);
            else fprintf(stderr, " %s%s%u.%c", p->neg ? "-" : "", p->kind == CONST ? "c" : p->kind == VALUE ? "" : "?", p->n, "xyzw"[p->c]);
         }
      }
      fputc('\n', stderr);
   }
}

static struct sug_program *
compile(nir_shader *nir, struct sug_program *p, const struct sug_fs_key *key)
{
   const bool pixel = key != NULL, swap = pixel && key->swap;
   struct compiler c = { .mem = nir, .nir = nir, .p = p, .pixel = pixel, .flat = pixel && key->flat };
   nir_function_impl *impl = nir_shader_get_entrypoint(nir);
   struct writer w = { .c = &c };

   p->code = ralloc_size(p, SUG_CODE * 8);
   p->fixed = ralloc_size(p, SUG_CONSTANTS * 16);
   for (int i = 0; i < SUG_CONSTANTS * 4; i++) p->fixed[0][i] = NAN;
   p->uniforms = nir->num_uniforms;
   p->constants = p->uniforms;
   if (p->uniforms > SUG_CONSTANTS) { fail(&c, "%u uniforms", p->uniforms); return p; }
   if (!pixel) { p->view = p->constants++; for (int k = 0; k < 4; k++) p->fixed[0][k] = INFINITY; }
   util_dynarray_init(&c.ins, nir);
   util_dynarray_init(&c.values, nir);
   for (int i = 0; i < SUG_IO; i++) c.inputs[i] = -1;
   nir_index_ssa_defs(impl);
   c.def = rzalloc_size(nir, sizeof(*c.def) * impl->ssa_alloc);
   if (sug_debug & SUG_DEBUG_NIR)
      nir_print_shader(nir, stderr);

   if (exec_list_length(&impl->body) != 1) { fail(&c, "a branch or a loop that cannot be taken apart"); return p; }
   nir_foreach_instr(instr, nir_start_block(impl)) {
      switch (instr->type) {
      case nir_instr_type_alu: do_alu(&c, nir_instr_as_alu(instr)); break;
      case nir_instr_type_intrinsic: do_intrinsic(&c, nir_instr_as_intrinsic(instr)); break;
      case nir_instr_type_tex: do_texture(&c, nir_instr_as_tex(instr)); break;
      case nir_instr_type_load_const: {
         const nir_load_const_instr *l = nir_instr_as_load_const(instr);
         for (int k = 0; k < l->def.num_components; k++) c.def[l->def.index][k] = number(l->def.bit_size == 1 ? l->value[k].b : l->value[k].f32);
         break;
      }
      case nir_instr_type_undef: for (int k = 0; k < 4; k++) c.def[nir_instr_as_undef(instr)->def.index][k] = number(0); break;
      default: fail(&c, "an instruction of kind %u", instr->type);
      }
      if (p->error)
         return p;
   }

   /* The results */
   if (pixel) {
      for (int k = 0; k < 4; k++) if (c.out[1][k].kind == NOTHING) c.out[1][k] = number(k == 3);
      if (swap) { struct part red = c.out[1][0]; c.out[1][0] = c.out[1][2]; c.out[1][2] = red; }
   } else {
      struct operand view, position;
      EACH(k, 15) {
         if (c.out[0][k].kind == NOTHING) c.out[0][k] = number(k == 3);
         view.p[k] = (struct part){ .kind = CONST, .n = p->view, .c = k };
      }
      memcpy(position.p, c.out[0], sizeof position.p);
      for (unsigned o = 1; o < p->outputs; o++) if (p->slot[o] == VARYING_SLOT_POS) {
         /* (x * scale + w * middle, w), with scale and middle in the constant "window" */
         struct operand scale = view, middle = view, place;
         p->window = p->constants++;
         for (int k = 0; k < 4; k++) p->fixed[p->window - p->uniforms][k] = INFINITY;
         EACH(k, 3) { scale.p[k] = (struct part){ .kind = CONST, .n = p->window, .c = k }; middle.p[k] = (struct part){ .kind = CONST, .n = p->window, .c = 2 + k }; }
         place = calculate(&c, ADD, calculate(&c, MUL, position, scale, 3), calculate(&c, MUL, all(position.p[3]), middle, 3), 3);
         c.out[o][0] = place.p[0];
         c.out[o][1] = place.p[1];
         c.out[o][3] = position.p[3];
      }
      position = calculate(&c, MUL, position, view, 15);
      memcpy(c.out[0], position.p, sizeof position.p);
      for (unsigned o = 1; o < p->outputs; o++) for (int k = 0; k < 4; k++) if (c.out[o][k].kind == NOTHING) c.out[o][k] = number(k == 3);
   }
   /* An output may be the register of an input that another output still needs */
   for (int left = (1 << SUG_IO) - 1; left && !p->error;) {
      int take = -1;
      for (int o = 0; o < SUG_IO && take < 0; o++) {
         bool ok = left >> o & 1;
         if (ok && c.out[o][0].kind == NOTHING && c.out[o][1].kind == NOTHING && c.out[o][2].kind == NOTHING && c.out[o][3].kind == NOTHING) { left &= ~(1 << o); continue; }
         for (int q = 0; q < SUG_IO && ok; q++)
            if (q != o && left >> q & 1) for (int k = 0; k < 4; k++) if (c.out[q][k].kind == VALUE && pixel && c.inputs[o] >= 0 && c.out[q][k].n == c.inputs[o]) ok = false;
         if (ok) take = o;
      }
      if (!left)
         break;
      if (take < 0) {
         int o = ffs(left) - 1;
         struct operand all_of = result(c.inputs[o], 15), copy = own_register(&c, &all_of, 15);
         for (int q = 0; q < SUG_IO; q++) for (int k = 0; k < 4; k++) if (c.out[q][k].kind == VALUE && c.out[q][k].n == c.inputs[o]) { bool neg = c.out[q][k].neg; c.out[q][k] = copy.p[c.out[q][k].c]; c.out[q][k].neg = neg; }
         continue;
      }
      struct operand o;
      unsigned mask = 0;
      int v = new_value(&c, 15);
      memcpy(o.p, c.out[take], sizeof o.p);
      for (int k = 0; k < 4; k++) if (o.p[k].kind != NOTHING) mask |= 1 << k;
      *VAL(&c, v) = (struct value){ .inout = true, .output = true, .reg = take, .place = { 0, 1, 2, 3 }, .mask = mask };
      /* its own register: read and written at once, or copied first */
      struct operand t = o;
      numbers_to_constant(&c, &t, mask);
      if (!fits(&t, mask)) { bool own = false; EACH(k, mask) own |= pixel && o.p[k].kind == VALUE && o.p[k].n == c.inputs[take]; if (own) o = own_register(&c, &o, mask); }
      gather(&c, v, &o, mask);
      left &= ~(1 << take);
   }
   if (p->error)
      return p;

   drop_unused(&c);
   join(&c);
   join(&c);
   keep_over_waits(&c);
   for (int try = 0; try < 2; try++) {
      if (!give_registers(&c))
         break;
      p->length = p->entries = 0;
      w = (struct writer){ .c = &c };
      write_code(&c, &w);
      if (!w.conflict)
         break;
      c.scratch = true;
   }
   /* the end does not wait for results */
   for (int f = 0; f < 3; f++) for (int r = 0; r <= SUG_IO; r++) while (!p->error && (int)p->length < w.ready[f][r]) word(&w, 0, 0);
   word(&w, 0, 0x4000);
   p->kept = 1;
   if (pixel) {
      p->kept = MAX2(2, p->inputs);
      for (int v = 0; v < VALUES(&c); v++) if (VAL(&c, v)->inout && VAL(&c, v)->first != NEVER) p->kept = MAX2(p->kept, VAL(&c, v)->reg + 1u);
   }
   for (int i = 0; i < SUG_CONSTANTS * 4; i++) if (isnan(p->fixed[0][i])) p->fixed[0][i] = 0;
   if (sug_debug & (SUG_DEBUG_CODE | SUG_DEBUG_SIZES))
      mesa_logi("sugilite: %s program: %u instructions, %u operand entries, %u uniforms, %u constants, %u inputs, %u kept%s%s", pixel ? "pixel" : "vertex", p->length, p->entries, p->uniforms, p->constants, p->inputs, p->kept, p->error ? ": " : "", p->error ? p->error : "");
   if (sug_debug & SUG_DEBUG_CODE) {
      print(&c);
      for (unsigned i = 0; i < p->length; i++) fprintf(stderr, "code %08x_%08x %08x\n", p->code[i][0], p->code[i][1], p->table[p->code[i][0] & 127]);
   }
   return p;
}

/* --- Before that: NIR without anything the chip has no instruction for --- */

static const nir_shader_compiler_options options = {
   .lower_fpow = true, .lower_fdiv = true, .lower_fmod = true, .lower_fsqrt = true, .lower_flrp16 = true, .lower_flrp32 = true, .lower_flrp64 = true,
   .lower_ffract = true, .lower_fceil = true, .lower_ftrunc = true, .lower_fround_even = true, .lower_fsign = true, .lower_sincos = true, .lower_fdph = true,
   .lower_bitops = true, .lower_insert_byte = true, .lower_insert_word = true,
   .force_indirect_unrolling = nir_var_shader_in | nir_var_shader_out | nir_var_function_temp, .force_indirect_unrolling_sampler = true,
   .max_unroll_iterations = 256, .max_unroll_iterations_aggressive = 256, .no_integers = true, .max_varying_expression_cost = 2,
   .io_options = nir_io_has_intrinsics,     /* no way back to variables, and no second round of optimizing */
};

const nir_shader_compiler_options *sug_compiler_options(void) { return &options; }

static unsigned slots(const struct glsl_type *type, bool bindless) { return glsl_count_attribute_slots(type, false); }

static bool
one_at_a_time(const nir_instr *instr, const void *data)
{
   if (instr->type != nir_instr_type_alu)
      return false;
   switch (nir_instr_as_alu(instr)->op) {
   case nir_op_frcp: case nir_op_frsq: case nir_op_fexp2: case nir_op_flog2: case nir_op_fsqrt: case nir_op_fsin: case nir_op_fcos: case nir_op_fpow: case nir_op_fdiv: case nir_op_idiv:
   case nir_op_ball_fequal2: case nir_op_ball_fequal3: case nir_op_ball_fequal4: case nir_op_bany_fnequal2: case nir_op_bany_fnequal3: case nir_op_bany_fnequal4:
   case nir_op_ball_iequal2: case nir_op_ball_iequal3: case nir_op_ball_iequal4: case nir_op_bany_inequal2: case nir_op_bany_inequal3: case nir_op_bany_inequal4: return true;
   default: return false;
   }
}

static void
optimize(nir_shader *s)
{
   const nir_opt_peephole_select_options flat = { .limit = ~0u, .indirect_load_ok = true, .expensive_alu_ok = true, .discard_ok = true };
   bool progress;
   do {
      progress = false;
      NIR_PASS(_, s, nir_lower_vars_to_ssa);
      NIR_PASS(progress, s, nir_lower_alu_to_scalar, one_at_a_time, NULL);
      NIR_PASS(progress, s, nir_opt_copy_prop);
      NIR_PASS(progress, s, nir_opt_remove_phis);
      NIR_PASS(progress, s, nir_opt_dce);
      NIR_PASS(progress, s, nir_opt_dead_cf);
      NIR_PASS(progress, s, nir_opt_cse);
      NIR_PASS(progress, s, nir_opt_if, 0);
      NIR_PASS(progress, s, nir_opt_peephole_select, &flat);
      NIR_PASS(progress, s, nir_opt_algebraic);
      NIR_PASS(progress, s, nir_opt_constant_folding);
      NIR_PASS(progress, s, nir_opt_undef);
      NIR_PASS(progress, s, nir_opt_loop_unroll);
   } while (progress);
}

/* What does not depend on the state, once for each program */
void
sug_nir_prepare(nir_shader *s)
{
   NIR_PASS(_, s, nir_lower_io, nir_var_shader_in | nir_var_shader_out, slots, 0);
   NIR_PASS(_, s, nir_opt_constant_folding);
   optimize(s);
   nir_sweep(s);
}

static void
finish(nir_shader *s)
{
   bool progress;
   optimize(s);
   do {
      progress = false;
      NIR_PASS(progress, s, nir_opt_vectorize, NULL, NULL);
   } while (progress);
   optimize(s);
   NIR_PASS(_, s, nir_lower_int_to_float);
   NIR_PASS(_, s, nir_lower_bool_to_float, true);
   do {
      progress = false;
      NIR_PASS(progress, s, nir_opt_algebraic);
      NIR_PASS(progress, s, nir_opt_constant_folding);
      NIR_PASS(progress, s, nir_opt_copy_prop);
      NIR_PASS(progress, s, nir_opt_dce);
      NIR_PASS(progress, s, nir_opt_cse);
   } while (progress);
   NIR_PASS(_, s, nir_lower_bool_to_float, true);       /* the passes above make new ones */
   NIR_PASS(_, s, nir_opt_algebraic_late);
   NIR_PASS(_, s, nir_lower_alu_to_scalar, one_at_a_time, NULL);
   NIR_PASS(_, s, nir_opt_copy_prop);
   NIR_PASS(_, s, nir_opt_dce);
}

struct sug_program *
sug_compile_vs(void *mem, const nir_shader *nir, const struct sug_vs_key *key)
{
   struct sug_program *p = rzalloc(mem, struct sug_program);
   nir_shader *s = nir_shader_clone(p, nir);

   p->window = -1;
   p->outputs = key->slots + 1;
   p->slot[0] = VARYING_SLOT_POS;
   memcpy(p->slot + 1, key->slot, key->slots);
   finish(s);
   compile(s, p, NULL);
   ralloc_free(s);
   return p;
}

struct sug_program *
sug_compile_fs(void *mem, const nir_shader *nir, const struct sug_fs_key *key)
{
   struct sug_program *p = rzalloc(mem, struct sug_program);
   nir_shader *s = nir_shader_clone(p, nir);
   nir_lower_tex_options tex = { .lower_txp = ~0u, .lower_rect = true };

   for (int u = 0; u < SUG_UNITS; u++) {
      static const uint8_t same[4] = { 0, 1, 2, 3 };
      if (memcmp(key->swizzle[u], same, 4)) { tex.swizzle_result |= 1 << u; memcpy(tex.swizzles[u], key->swizzle[u], 4); }
   }
   p->inputs = 1;
   p->view = p->window = -1;
   NIR_PASS(_, s, nir_lower_tex, &tex);
   finish(s);
   compile(s, p, key);
   ralloc_free(s);
   return p;
}
