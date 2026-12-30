/* SPDX-License-Identifier: MIT */
/* Shaders of the state tracker, their variants, and pairs of them as lists for the chip */
#include "sug.h"
#include "sug_list.h"

#include "compiler/nir/nir.h"
#include "nir/tgsi_to_nir.h"
#include "util/format/u_format.h"
#include "util/hash_table.h"
#include "util/ralloc.h"
#include "util/u_inlines.h"
#include "util/u_memory.h"

struct pair { const struct sug_program *vs, *fs; };

static uint32_t pair_hash(const void *key) { return _mesa_hash_data(key, sizeof(struct pair)); }
static bool pair_equal(const void *a, const void *b) { return !memcmp(a, b, sizeof(struct pair)); }

/* Programs for flat drawings write a position with w = 1. */
static bool
is_flat(nir_shader *nir)
{
   bool flat = true, found = false;

   nir_foreach_function_impl(impl, nir) nir_foreach_block(block, impl) nir_foreach_instr(instr, block) {
      nir_intrinsic_instr *in = instr->type == nir_instr_type_intrinsic ? nir_instr_as_intrinsic(instr) : NULL;
      bool output = in && in->intrinsic == nir_intrinsic_store_output, variable = in && in->intrinsic == nir_intrinsic_store_deref;
      unsigned first = output ? nir_intrinsic_component(in) : 0;
      nir_scalar w;

      if (variable && !nir_intrinsic_get_var(in, 0)) return false;
      if (!(output && nir_intrinsic_io_semantics(in).location == VARYING_SLOT_POS) &&
          !(variable && nir_deref_mode_is(nir_src_as_deref(in->src[0]), nir_var_shader_out) && nir_intrinsic_get_var(in, 0)->data.location == VARYING_SLOT_POS)) continue;
      if (!(nir_intrinsic_write_mask(in) << first & 8)) continue;
      w = nir_scalar_resolved(in->src[variable].ssa, 3 - first);
      flat &= nir_scalar_is_const(w) && nir_scalar_as_float(w) == 1;
      found = true;
   }
   return flat && found;
}

static void *
create(struct pipe_context *pctx, const struct pipe_shader_state *cso, bool pixel)
{
   struct sug_shader *s = rzalloc(NULL, struct sug_shader);
   s->pixel = pixel;
   s->nir = cso->type == PIPE_SHADER_IR_NIR ? cso->ir.nir : tgsi_to_nir(cso->tokens, pctx->screen, false);
   ralloc_steal(s, s->nir);
   list_inithead(&s->variants);
   s->flat = pixel ? BITSET_TEST(s->nir->info.system_values_read, SYSTEM_VALUE_FRAG_COORD) || s->nir->info.inputs_read & VARYING_BIT_POS : is_flat(s->nir);
   sug_cache_name(sug_screen(pctx->screen), s);
   return s;
}

static void *create_vs(struct pipe_context *pctx, const struct pipe_shader_state *cso) { return create(pctx, cso, false); }
static void *create_fs(struct pipe_context *pctx, const struct pipe_shader_state *cso) { return create(pctx, cso, true); }
static void bind_vs(struct pipe_context *pctx, void *s) { sug_context(pctx)->vs = s; sug_context(pctx)->dirty |= SUG_DIRTY_PROGRAM; }
static void bind_fs(struct pipe_context *pctx, void *s) { sug_context(pctx)->fs = s; sug_context(pctx)->dirty |= SUG_DIRTY_PROGRAM; }

static void
forget(struct sug_context *ctx, struct hash_entry *e)
{
   struct sug_linked *l = e->data;
   if (ctx->batch.linked == l)
      ctx->batch.linked = NULL;
   ctx->dirty |= SUG_DIRTY_PROGRAM;
   sug_bo_reference(&l->bo, NULL);
   _mesa_hash_table_remove(ctx->linked, e);
   ralloc_free(l);
}

static void
delete_shader(struct pipe_context *pctx, void *p)
{
   struct sug_context *ctx = sug_context(pctx);
   struct sug_shader *s = p;

   list_for_each_entry(struct sug_variant, v, &s->variants, link)
      hash_table_foreach(ctx->linked, e) if (((struct sug_linked *)e->data)->vs == v->program || ((struct sug_linked *)e->data)->fs == v->program) forget(ctx, e);
   ralloc_free(s);
}

static struct sug_program *
variant(struct sug_screen *screen, struct sug_shader *s, const void *key, unsigned size)
{
   struct sug_variant *v;

   list_for_each_entry(struct sug_variant, old, &s->variants, link)
      if (!memcmp(&old->key, key, size)) return old->program;
   v = rzalloc(s, struct sug_variant);
   memcpy(&v->key, key, size);
   v->program = sug_cache_get(screen, v, s, key, size);
   if (!v->program) {
      if (!s->prepared) sug_nir_prepare(s->nir);
      s->prepared = true;
      v->program = s->pixel ? sug_compile_fs(v, s->nir, &v->key.fs) : sug_compile_vs(v, s->nir, &v->key.vs);
      sug_cache_put(screen, s, key, size, v->program);
   }
   if (v->program->error)
      mesa_loge("sugilite: a %s program cannot be used: %s", s->pixel ? "pixel" : "vertex", v->program->error);
   list_add(&v->link, &s->variants);
   return v->program;
}

static bool has_table(uint32_t hi) { unsigned op = hi >> 20 & 255; return op && op != 0x0e && op != 0x24 && op != 0x3d && op != 0x2a; }
static bool has_second(uint32_t hi) { unsigned op = hi >> 20 & 255; return op == 0x01 || op == 0x03 || op == 0x0f || op == 0x1c || op == 0x1d || op == 0x1e; }

static struct sug_linked *
make(struct sug_context *ctx, struct sug_program *vs, struct sug_program *fs)
{
   struct sug_linked *l = rzalloc(NULL, struct sug_linked);
   struct util_dynarray list;
   uint32_t table[SUG_TABLE], care[SUG_TABLE], (*code)[2];
   uint8_t entry[SUG_TABLE];
   unsigned entries = vs->entries, length = vs->length + fs->length, in = MAX2(vs->inputs, 1), out = vs->outputs, n = 256 / (in + out + vs->kept + 4 * fs->kept);

   l->vs = vs;
   l->fs = fs;
   l->fs_constants = vs->constants;
   if (vs->error || fs->error)
      return l;
   if (vs->constants + fs->constants > SUG_CONSTANTS) { mesa_loge("sugilite: %u and %u constants are too many", vs->constants, fs->constants); return l; }
   memcpy(table, vs->table, sizeof table);
   memcpy(care, vs->care, sizeof care);
   for (unsigned i = 0; i < fs->entries; i++) {
      unsigned k = sug_table_entry(table, care, &entries, fs->table[i], fs->care[i]);
      if (k == SUG_TABLE) { mesa_loge("sugilite: too many kinds of operands: %u and %u, in %u and %u instructions", vs->entries, fs->entries, vs->length, fs->length); return l; }
      entry[i] = k;
   }
   code = ralloc_size(l, length * 8);
   memcpy(code, vs->code, vs->length * 8);
   for (unsigned i = 0; i < fs->length; i++) {
      uint32_t lo = fs->code[i][0], hi = fs->code[i][1];
      if (has_table(hi)) {
         lo = (lo & ~127u) | entry[lo & 127];
         if ((hi >> 5 & 7) == 4) { unsigned c = (lo >> 28 | (hi & 15) << 4) + vs->constants; lo = (lo & 0x0fffffff) | c << 28; hi = (hi & ~15u) | c >> 4; }
         if (has_second(hi) && (lo >> 20 & 15) == 8) lo += vs->constants << 12;
      }
      code[vs->length + i][0] = lo;
      code[vs->length + i][1] = hi;
   }

   util_dynarray_init(&list, l);
   if (!sug_room(&list, 4 * length + 2 * SUG_TABLE + 6 * SUG_CONSTANTS + 100))
      return l;
   for (unsigned at = 0; at < length; at += 255) sug_after(&list, 0x458, at, code[at], 2 * MIN2(length - at, 255));
   sug_after(&list, 0x460, 0, table, entries);
   for (unsigned s = 0; s < 2; s++) {
      const struct sug_program *p = s ? fs : vs;
      for (unsigned c = p->uniforms; c < p->constants; c++) if ((int)c != p->view && (int)c != p->window) sug_constant(&list, c + (s ? vs->constants : 0), p->fixed[c - p->uniforms]);
   }
   sug_reg(&list, 0x442, 0);
   sug_reg(&list, 0x443, vs->length);
   for (unsigned r = 0x470; r < 0x474; r++) sug_reg(&list, r, 0);
   sug_reg(&list, 0x400, 0x1000000);
   sug_reg(&list, 0x402, 0);
   sug_reg(&list, 0x403, 0xa0304);
   sug_reg(&list, 0x405, 0x10000 | (out - 1) << 4 | (in - 1));
   sug_reg(&list, 0x406, (fs->kept - 1) << 24 | (vs->kept - 1));
   sug_reg(&list, 0x407, 0);
   sug_reg(&list, 0x408, n << 16);
   sug_reg(&list, 0x409, n << 16 | n * in);
   for (unsigned r = 0x40a; r < 0x40d; r++) sug_reg(&list, r, 0);
   sug_reg(&list, 0x40d, n << 16 | n * (in + out));
   sug_reg(&list, 0x40e, 0);
   sug_reg(&list, 0x40f, 0);
   sug_reg(&list, 0x410, 4 * n << 16 | n * (in + out + vs->kept));

   l->entries = list.size / 8;
   l->bo = sug_bo_new(ctx->screen, list.size, false);
   if (l->bo && sug_bo_map(l->bo))
      memcpy(sug_bo_map(l->bo), list.data, list.size);
   else
      l->entries = 0;
   ralloc_free(code);
   return l;
}

/* The programs for the present state, or NULL if they cannot run */
struct sug_linked *
sug_link(struct sug_context *ctx)
{
   struct sug_fs_key fk = { 0 };
   struct sug_vs_key vk = { 0 };
   struct pair pair;
   struct hash_entry *e;
   struct sug_linked *l;

   if (!(ctx->dirty & SUG_DIRTY_PROGRAM))
      return ctx->now;
   ctx->now = NULL;
   if (!ctx->vs || !ctx->fs)
      return NULL;
   for (int u = 0; u < SUG_UNITS; u++) {
      const struct pipe_sampler_view *v = ctx->views[u];
      const struct sug_format *f = v ? sug_format(v->format) : NULL;
      const uint8_t same[4] = { 0, 1, 2, 3 }, view[4] = { v ? v->swizzle_r : 0, v ? v->swizzle_g : 1, v ? v->swizzle_b : 2, v ? v->swizzle_a : 3 };
      if (f && BITSET_TEST(ctx->fs->nir->info.textures_used, u)) util_format_compose_swizzles(f->swizzle, view, fk.swizzle[u]);
      else memcpy(fk.swizzle[u], same, 4);
   }
   if (ctx->fb.nr_cbufs && ctx->fb.cbufs[0].texture)
      fk.swap = ctx->fb.cbufs[0].format == PIPE_FORMAT_B8G8R8A8_UNORM || ctx->fb.cbufs[0].format == PIPE_FORMAT_B8G8R8X8_UNORM;
   fk.flat = ctx->vs->flat && ctx->fs->flat;
   pair.fs = variant(ctx->screen, ctx->fs, &fk, sizeof fk);
   vk.slots = pair.fs->inputs - 1;
   memcpy(vk.slot, pair.fs->slot + 1, vk.slots);
   pair.vs = variant(ctx->screen, ctx->vs, &vk, sizeof vk);

   e = _mesa_hash_table_search(ctx->linked, &pair);
   if (e)
      l = e->data;
   else {
      l = make(ctx, (struct sug_program *)pair.vs, (struct sug_program *)pair.fs);
      struct pair *key = ralloc(l, struct pair);
      *key = pair;
      _mesa_hash_table_insert(ctx->linked, key, l);
   }
   if (l->entries) {
      ctx->now = l;
      ctx->dirty &= ~SUG_DIRTY_PROGRAM;
   }
   return ctx->now;
}

void
sug_program_init(struct sug_context *ctx)
{
   ctx->linked = _mesa_hash_table_create(NULL, pair_hash, pair_equal);
   ctx->base.create_vs_state = create_vs;
   ctx->base.create_fs_state = create_fs;
   ctx->base.bind_vs_state = bind_vs;
   ctx->base.bind_fs_state = bind_fs;
   ctx->base.delete_vs_state = delete_shader;
   ctx->base.delete_fs_state = delete_shader;
}

void
sug_program_fini(struct sug_context *ctx)
{
   hash_table_foreach(ctx->linked, e) forget(ctx, e);
   _mesa_hash_table_destroy(ctx->linked, NULL);
}
