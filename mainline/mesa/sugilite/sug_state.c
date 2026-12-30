/* SPDX-License-Identifier: MIT */
#include "sug.h"

#include "util/u_blitter.h"
#include "util/u_framebuffer.h"
#include "util/u_helpers.h"
#include "util/u_inlines.h"
#include "util/u_memory.h"
#include "util/u_transfer.h"

/* States that are kept as they are, and translated when a list is written */
#define KEEP(name, type, member, flag) \
   static void *create_##name(struct pipe_context *pctx, const struct type *s) { return mem_dup(s, sizeof *s); } \
   static void bind_##name(struct pipe_context *pctx, void *s) { struct sug_context *ctx = sug_context(pctx); ctx->member = s; ctx->dirty |= flag; } \
   static void delete_##name(struct pipe_context *pctx, void *s) { FREE(s); }
KEEP(blend, pipe_blend_state, blend, SUG_DIRTY_BLEND)
KEEP(rast, pipe_rasterizer_state, rast, SUG_DIRTY_RAST | SUG_DIRTY_VIEW)
KEEP(dsa, pipe_depth_stencil_alpha_state, dsa, SUG_DIRTY_DSA)

static void
set_framebuffer(struct pipe_context *pctx, const struct pipe_framebuffer_state *fb)
{
   struct sug_context *ctx = sug_context(pctx);
   if (util_framebuffer_state_equal(&ctx->fb, fb))
      return;
   sug_end_list(ctx);
   util_copy_framebuffer_state(&ctx->fb, fb);
   ctx->dirty |= SUG_DIRTY_FB | SUG_DIRTY_VIEW | SUG_DIRTY_BLEND | SUG_DIRTY_DSA | SUG_DIRTY_PROGRAM;
}

static void
set_viewport(struct pipe_context *pctx, unsigned start, unsigned count, const struct pipe_viewport_state *v)
{
   struct sug_context *ctx = sug_context(pctx);
   ctx->viewport = *v;
   ctx->dirty |= SUG_DIRTY_VIEW | SUG_DIRTY_VS_CONST;
}

static void
set_scissor(struct pipe_context *pctx, unsigned start, unsigned count, const struct pipe_scissor_state *s)
{
   struct sug_context *ctx = sug_context(pctx);
   ctx->scissor = *s;
   ctx->dirty |= SUG_DIRTY_VIEW;
}

static void set_blend_color(struct pipe_context *pctx, const struct pipe_blend_color *c) { sug_context(pctx)->blend_color = *c; sug_context(pctx)->dirty |= SUG_DIRTY_BLEND; }
static void set_stencil_ref(struct pipe_context *pctx, const struct pipe_stencil_ref r) { sug_context(pctx)->stencil_ref = r; sug_context(pctx)->dirty |= SUG_DIRTY_DSA; }
static void set_sample_mask(struct pipe_context *pctx, unsigned mask) {}
static void set_active_query_state(struct pipe_context *pctx, bool on) {}
static void set_polygon_stipple(struct pipe_context *pctx, const struct pipe_poly_stipple *s) {}

static void
set_vertex_buffers(struct pipe_context *pctx, unsigned count, const struct pipe_vertex_buffer *vb)
{
   struct sug_context *ctx = sug_context(pctx);
   util_set_vertex_buffers_mask(ctx->vb, &ctx->vb_mask, vb, count);
}

static void
set_constant_buffer(struct pipe_context *pctx, mesa_shader_stage stage, unsigned index, const struct pipe_constant_buffer *cb)
{
   struct sug_context *ctx = sug_context(pctx);
   int s = stage == MESA_SHADER_FRAGMENT;

   if (index || (stage != MESA_SHADER_FRAGMENT && stage != MESA_SHADER_VERTEX))
      return;
   ctx->dirty |= s ? SUG_DIRTY_FS_CONST : SUG_DIRTY_VS_CONST;
   ctx->constants[s].size = 0;
   if (!cb || (!cb->buffer && !cb->user_buffer))
      return;
   if (cb->buffer_size > ctx->constants[s].room) {
      ctx->constants[s].room = align(cb->buffer_size, 256);
      ctx->constants[s].data = REALLOC(ctx->constants[s].data, 0, ctx->constants[s].room);
   }
   ctx->constants[s].size = cb->buffer_size;
   if (cb->user_buffer)
      memcpy(ctx->constants[s].data, (const uint8_t *)cb->user_buffer + cb->buffer_offset, cb->buffer_size);
   else
      pipe_buffer_read(pctx, cb->buffer, cb->buffer_offset, cb->buffer_size, ctx->constants[s].data);
}

static void *
create_elements(struct pipe_context *pctx, unsigned count, const struct pipe_vertex_element *e)
{
   struct sug_vertex_elements *s = CALLOC_STRUCT(sug_vertex_elements);
   s->count = MIN2(count, SUG_IO);
   memcpy(s->e, e, s->count * sizeof *e);
   return s;
}

static void bind_elements(struct pipe_context *pctx, void *s) { sug_context(pctx)->elements = s; }
static void delete_elements(struct pipe_context *pctx, void *s) { FREE(s); }

static void *create_sampler(struct pipe_context *pctx, const struct pipe_sampler_state *s) { return mem_dup(s, sizeof *s); }
static void delete_sampler(struct pipe_context *pctx, void *s) { FREE(s); }

static void
bind_samplers(struct pipe_context *pctx, mesa_shader_stage stage, unsigned start, unsigned count, void **s)
{
   struct sug_context *ctx = sug_context(pctx);
   if (stage != MESA_SHADER_FRAGMENT)
      return;
   for (unsigned i = 0; i < count && start + i < SUG_UNITS; i++) ctx->samplers[start + i] = s ? s[i] : NULL;
   ctx->num_samplers = 0;
   for (unsigned i = 0; i < SUG_UNITS; i++) if (ctx->samplers[i]) ctx->num_samplers = i + 1;
   ctx->dirty |= SUG_DIRTY_TEX;
}

static struct pipe_sampler_view *
create_view(struct pipe_context *pctx, struct pipe_resource *p, const struct pipe_sampler_view *template)
{
   struct pipe_sampler_view *v = MALLOC_STRUCT(pipe_sampler_view);
   *v = *template;
   v->reference.count = 1;
   v->texture = NULL;
   pipe_resource_reference(&v->texture, p);
   v->context = pctx;
   return v;
}

static void
destroy_view(struct pipe_context *pctx, struct pipe_sampler_view *v)
{
   pipe_resource_reference(&v->texture, NULL);
   FREE(v);
}

static void
set_views(struct pipe_context *pctx, mesa_shader_stage stage, unsigned start, unsigned count, unsigned unbind, struct pipe_sampler_view **v)
{
   struct sug_context *ctx = sug_context(pctx);
   if (stage != MESA_SHADER_FRAGMENT)
      return;
   for (unsigned i = 0; i < count + unbind && start + i < SUG_UNITS; i++) {
      struct pipe_sampler_view **old = &ctx->views[start + i], *new = v && i < count ? v[i] : NULL;
      if (*old == new) continue;
      /* a program is made for the order of the colours in the picture */
      if (!*old || !new || (*old)->format != new->format || (*old)->swizzle_r != new->swizzle_r || (*old)->swizzle_g != new->swizzle_g || (*old)->swizzle_b != new->swizzle_b || (*old)->swizzle_a != new->swizzle_a)
         ctx->dirty |= SUG_DIRTY_PROGRAM;
      pipe_sampler_view_reference(old, new);
      ctx->dirty |= SUG_DIRTY_TEX;
   }
   ctx->num_views = 0;
   for (unsigned i = 0; i < SUG_UNITS; i++) if (ctx->views[i]) ctx->num_views = i + 1;
}

void
sug_save_state(struct sug_context *ctx)
{
   util_blitter_save_blend(ctx->blitter, ctx->blend);
   util_blitter_save_depth_stencil_alpha(ctx->blitter, ctx->dsa);
   util_blitter_save_stencil_ref(ctx->blitter, &ctx->stencil_ref);
   util_blitter_save_rasterizer(ctx->blitter, ctx->rast);
   util_blitter_save_fragment_shader(ctx->blitter, ctx->fs);
   util_blitter_save_vertex_shader(ctx->blitter, ctx->vs);
   util_blitter_save_viewport(ctx->blitter, &ctx->viewport);
   util_blitter_save_scissor(ctx->blitter, &ctx->scissor);
   util_blitter_save_vertex_elements(ctx->blitter, ctx->elements);
   util_blitter_save_vertex_buffers(ctx->blitter, ctx->vb, util_last_bit(ctx->vb_mask));
   util_blitter_save_framebuffer(ctx->blitter, &ctx->fb);
   util_blitter_save_fragment_sampler_states(ctx->blitter, ctx->num_samplers, (void **)ctx->samplers);
   util_blitter_save_fragment_sampler_views(ctx->blitter, ctx->num_views, ctx->views);
}

void
sug_state_init(struct sug_context *ctx)
{
   struct pipe_context *p = &ctx->base;
#define THREE(name, long_name) p->create_##long_name##_state = create_##name; p->bind_##long_name##_state = bind_##name; p->delete_##long_name##_state = delete_##name;
   THREE(blend, blend)
   THREE(rast, rasterizer)
   THREE(dsa, depth_stencil_alpha)
   THREE(elements, vertex_elements)
   p->create_sampler_state = create_sampler;
   p->bind_sampler_states = bind_samplers;
   p->delete_sampler_state = delete_sampler;
   p->create_sampler_view = create_view;
   p->sampler_view_destroy = destroy_view;
   p->sampler_view_release = u_default_sampler_view_release;
   p->resource_release = u_default_resource_release;
   p->set_sampler_views = set_views;
   p->set_framebuffer_state = set_framebuffer;
   p->set_viewport_states = set_viewport;
   p->set_scissor_states = set_scissor;
   p->set_blend_color = set_blend_color;
   p->set_stencil_ref = set_stencil_ref;
   p->set_sample_mask = set_sample_mask;
   p->set_active_query_state = set_active_query_state;
   p->set_polygon_stipple = set_polygon_stipple;
   p->set_vertex_buffers = set_vertex_buffers;
   p->set_constant_buffer = set_constant_buffer;
}
