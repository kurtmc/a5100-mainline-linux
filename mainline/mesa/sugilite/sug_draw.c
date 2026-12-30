/* SPDX-License-Identifier: MIT */
/* The context: collects draws into one list, and hands lists, fills and copies to the kernel */
#include "sug.h"
#include "sug_list.h"

#include <errno.h>
#include <unistd.h>
#include <xf86drm.h>

#include "indices/u_primconvert.h"
#include "util/format/u_format.h"
#include "util/libsync.h"
#include "util/os_time.h"
#include "util/u_blitter.h"
#include "util/u_draw.h"
#include "util/u_framebuffer.h"
#include "util/u_helpers.h"
#include "util/u_inlines.h"
#include "util/u_memory.h"
#include "util/u_pack_color.h"
#include "util/u_surface.h"
#include "util/u_upload_mgr.h"

enum { STREAM = 256 << 10, ROOM = 6 * SUG_CONSTANTS + 500 };     /* words of the list for one draw and the end */

/* --- Jobs --- */

static uint32_t batches;

void
sug_use(struct sug_context *ctx, struct sug_bo *bo)
{
   bool found;

   if (bo->batch == ctx->batch.number)
      return;
   bo->batch = ctx->batch.number;
   _mesa_set_search_or_add(ctx->batch.bos, bo, &found);
   if (!found)
      p_atomic_inc(&bo->reference.count);
}

void *
sug_stream(struct sug_context *ctx, uint32_t size, uint32_t to, uint32_t *address)
{
   uint32_t at = align(ctx->stream.at, to);

   if (!ctx->stream.bo || at + size > ctx->stream.bo->size) {
      sug_bo_reference(&ctx->stream.bo, NULL);
      ctx->stream.bo = sug_bo_new(ctx->screen, MAX2(size, STREAM), false);
      at = 0;
      if (!ctx->stream.bo || !sug_bo_map(ctx->stream.bo)) {
         sug_bo_reference(&ctx->stream.bo, NULL);
         return NULL;
      }
   }
   ctx->stream.at = at + size;
   sug_use(ctx, ctx->stream.bo);
   *address = ctx->stream.bo->address + at;
   return sug_bo_map(ctx->stream.bo) + at;
}

static struct pipe_fence_handle *
send(struct sug_context *ctx, const struct drm_sugilite_step *steps, unsigned count)
{
   struct pipe_fence_handle *fence;
   uint32_t flags = SUGILITE_FENCE_OUT | (ctx->in_fence >= 0 ? SUGILITE_FENCE_IN : 0);
   int fd, error;

   if (ctx->screen->steps) {
      struct drm_sugilite_submit_steps job = { .steps = (uintptr_t)steps, .count = count, .flags = flags, .fence_fd = ctx->in_fence };
      error = drmIoctl(ctx->screen->fd, DRM_IOCTL_SUGILITE_SUBMIT_STEPS, &job);
      fd = job.fence_fd;
   } else {
      struct drm_sugilite_submit job = { .kind = steps->kind, .flags = flags, .fence_fd = ctx->in_fence, .copy = steps->copy };        /* the largest one */
      error = drmIoctl(ctx->screen->fd, DRM_IOCTL_SUGILITE_SUBMIT, &job);
      fd = job.fence_fd;
   }
   if (error) {
      mesa_loge("sugilite: the kernel does not take %u jobs, the first one of kind %u: %s", count, steps->kind, strerror(errno));
      return NULL;
   }
   if (ctx->in_fence >= 0) {
      close(ctx->in_fence);
      ctx->in_fence = -1;
   }
   fence = CALLOC_STRUCT(pipe_fence_handle);
   pipe_reference_init(&fence->reference, 1);
   fence->fd = fd;
   if (sug_debug & SUG_DEBUG_SYNC)
      sync_wait(fence->fd, -1);
   sug_fence_reference(&ctx->screen->base, &ctx->last, fence);
   return fence;
}

/* The draws that were collected become a step of their own. */
void
sug_end_list(struct sug_context *ctx)
{
   struct sug_batch *b = &ctx->batch;
   struct drm_sugilite_step step = { .kind = SUGILITE_DRAW };
   uint32_t place;
   void *list;

   if (b->draws && sug_stream(ctx, 64, 64, &place)) {
      sug_reg(&b->list, 0x116, place >> 4);
      sug_reg(&b->list, 0x117, 1);
      sug_reg(&b->list, 0x044, 0);
      sug_reg(&b->list, 0x010, 0x12345678);
      list = sug_stream(ctx, b->list.size, 16, &step.draw.address);
      if (list) {
         memcpy(list, b->list.data, b->list.size);
         step.draw.count = b->list.size / 8;
         util_dynarray_append(&b->steps, step);
      }
   }
   util_dynarray_clear(&b->list);
   b->draws = 0;
   b->linked = NULL;
   ctx->dirty |= SUG_DIRTY_LIST;
}

void
sug_add_step(struct sug_context *ctx, const struct drm_sugilite_step *step)
{
   if (ctx->batch.steps.size >= (SUGILITE_STEPS - 2) * sizeof *step)
      sug_flush(ctx);
   sug_end_list(ctx);
   util_dynarray_append(&ctx->batch.steps, *step);
}

void
sug_flush(struct sug_context *ctx)
{
   struct sug_batch *b = &ctx->batch;
   struct pipe_fence_handle *fence = NULL;

   sug_end_list(ctx);
   unsigned count = util_dynarray_num_elements(&b->steps, struct drm_sugilite_step), each = ctx->screen->steps ? count : 1;
   for (unsigned i = 0; i < count; i += each) {
      struct pipe_fence_handle *now = send(ctx, util_dynarray_element(&b->steps, struct drm_sugilite_step, i), each);
      if (!now) continue;
      if (fence) sug_fence_reference(&ctx->screen->base, &fence, NULL);
      fence = now;
   }
   set_foreach(b->bos, e) {
      struct sug_bo *bo = (struct sug_bo *)e->key;
      if (fence)
         sug_bo_used_by(bo, fence);
      sug_bo_reference(&bo, NULL);
   }
   _mesa_set_clear(b->bos, NULL);
   b->number = p_atomic_inc_return(&batches);
   util_dynarray_clear(&b->steps);
   if (fence)
      sug_fence_reference(&ctx->screen->base, &fence, NULL);
}

static void
flush(struct pipe_context *pctx, struct pipe_fence_handle **fence, unsigned flags)
{
   struct sug_context *ctx = sug_context(pctx);

   sug_resource_hand_over(ctx);
   sug_flush(ctx);
   if (!fence)
      return;
   if (!ctx->last) {
      ctx->last = CALLOC_STRUCT(pipe_fence_handle);
      pipe_reference_init(&ctx->last->reference, 1);
      ctx->last->fd = -1;
   }
   sug_fence_reference(pctx->screen, fence, ctx->last);
}

static void
create_fence_fd(struct pipe_context *pctx, struct pipe_fence_handle **fence, int fd, enum pipe_fd_type type)
{
   *fence = CALLOC_STRUCT(pipe_fence_handle);
   pipe_reference_init(&(*fence)->reference, 1);
   (*fence)->fd = os_dupfd_cloexec(fd);
}

static void
fence_server_sync(struct pipe_context *pctx, struct pipe_fence_handle *fence, uint64_t value)
{
   struct sug_context *ctx = sug_context(pctx);
   sug_flush(ctx);
   if (fence->fd >= 0)
      sync_accumulate("sugilite", &ctx->in_fence, fence->fd);
}

/* --- Registers for the state --- */

static const uint8_t compare[8] = { 0, 4, 2, 5, 6, 3, 7, 1 }, stencil_op[8] = { 0, 1, 2, 3, 4, 6, 7, 5 };

static unsigned
factor(unsigned f)
{
   switch (f) {
   case PIPE_BLENDFACTOR_ZERO: return 0;
   case PIPE_BLENDFACTOR_ONE: return 1;
   case PIPE_BLENDFACTOR_SRC_COLOR: return 2;
   case PIPE_BLENDFACTOR_INV_SRC_COLOR: return 3;
   case PIPE_BLENDFACTOR_DST_COLOR: return 4;
   case PIPE_BLENDFACTOR_INV_DST_COLOR: return 5;
   case PIPE_BLENDFACTOR_SRC_ALPHA: return 6;
   case PIPE_BLENDFACTOR_INV_SRC_ALPHA: return 7;
   case PIPE_BLENDFACTOR_DST_ALPHA: return 8;
   case PIPE_BLENDFACTOR_INV_DST_ALPHA: return 9;
   case PIPE_BLENDFACTOR_CONST_COLOR: return 10;
   case PIPE_BLENDFACTOR_INV_CONST_COLOR: return 11;
   case PIPE_BLENDFACTOR_CONST_ALPHA: return 12;
   case PIPE_BLENDFACTOR_INV_CONST_ALPHA: return 13;
   case PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE: return 14;
   default: return 1;
   }
}

static uint32_t place_of(const struct pipe_surface *s) { struct sug_resource *r = sug_resource(s->texture); return r->bo->address + r->level[s->level].offset + s->first_layer * r->level[s->level].layer; }

/* The part that is drawn to: within the buffers, the view and the scissors */
static bool
drawn_part(const struct sug_context *ctx, int *x0, int *y0, int *x1, int *y1)
{
   const struct pipe_viewport_state *v = &ctx->viewport;

   *x0 = MAX2(0, lrintf(v->translate[0] - fabsf(v->scale[0])));
   *y0 = MAX2(0, lrintf(v->translate[1] - fabsf(v->scale[1])));
   *x1 = MIN2((int)ctx->fb.width, lrintf(v->translate[0] + fabsf(v->scale[0])));
   *y1 = MIN2((int)ctx->fb.height, lrintf(v->translate[1] + fabsf(v->scale[1])));
   if (ctx->rast->scissor) {
      *x0 = MAX2(*x0, ctx->scissor.minx);
      *y0 = MAX2(*y0, ctx->scissor.miny);
      *x1 = MIN2(*x1, ctx->scissor.maxx);
      *y1 = MIN2(*y1, ctx->scissor.maxy);
   }
   return *x0 < *x1 && *y0 < *y1;
}

static void
write_textures(struct sug_context *ctx, struct util_dynarray *l, uint32_t units)
{
   static const uint8_t wrap[8] = { [PIPE_TEX_WRAP_REPEAT] = 2, [PIPE_TEX_WRAP_CLAMP_TO_EDGE] = 0, [PIPE_TEX_WRAP_CLAMP] = 0, [PIPE_TEX_WRAP_CLAMP_TO_BORDER] = 0, [PIPE_TEX_WRAP_MIRROR_REPEAT] = 3, [PIPE_TEX_WRAP_MIRROR_CLAMP] = 3, [PIPE_TEX_WRAP_MIRROR_CLAMP_TO_EDGE] = 3, [PIPE_TEX_WRAP_MIRROR_CLAMP_TO_BORDER] = 3 };
   uint32_t used = 0;

   if (!units) {
      sug_reg(l, 0x580, 0);
      return;
   }
   u_foreach_bit(u, units) used |= u << 4 * u;
   sug_reg(l, 0x580, 9);
   sug_reg(l, 0x584, 0x11);
   sug_reg(l, 0x581, used);     /* the settings that each unit uses */
   sug_reg(l, 0x582, used);
   sug_reg(l, 0x583, units | units << 16);
   u_foreach_bit(u, units) {
      const struct pipe_sampler_view *v = ctx->views[u];
      const struct pipe_sampler_state *s = ctx->samplers[u];
      struct sug_resource *r = sug_resource(v->texture);
      unsigned at = 0x581 + 11 * u, first = v->u.tex.first_level, last = MIN2(v->u.tex.last_level, v->texture->last_level), w = u_minify(v->texture->width0, first), h = u_minify(v->texture->height0, first), levels = 1;

      /* the smaller ones: only when all have 8 points at least and halve exactly */
      if (s->min_mip_filter != PIPE_TEX_MIPFILTER_NONE && util_is_power_of_two_nonzero(w) && util_is_power_of_two_nonzero(h))
         while (first + levels <= last && w >> levels >= 8 && h >> levels >= 8) levels++;
      sug_use(ctx, r->bo);
      sug_reg(l, 0x5dd + u, 1 | (s->mag_img_filter == PIPE_TEX_FILTER_LINEAR) << 1 | (s->min_img_filter == PIPE_TEX_FILTER_LINEAR) << 2 | wrap[s->wrap_t] << 8 | wrap[s->wrap_s] << 12 | (s->min_mip_filter == PIPE_TEX_MIPFILTER_LINEAR) << 24);
      sug_reg(l, at + 4, 0);
      sug_reg(l, at + 5, r->level[first].stride << 16 | align(h, 8));
      sug_reg(l, at + 6, w << 16 | h);
      sug_reg(l, at + 7, (levels - 1) << 16);
      sug_reg(l, at + 8, (r->bo->address + r->level[first].offset + v->u.tex.first_layer * r->level[first].layer) >> 3);
      sug_reg(l, at + 14, sug_format(v->format)->texture);
   }
   for (unsigned u = 0; u < SUG_UNITS; u++) if (!(units >> u & 1)) sug_reg(l, 0x58f + 11 * u, 0);
   sug_reg(l, 0x580, 1);
}

static void
write_constants(struct sug_context *ctx, struct util_dynarray *l, int s, const struct sug_program *p, unsigned first)
{
   const float *data = ctx->constants[s].data;
   unsigned have = ctx->constants[s].size / 16;

   for (unsigned i = 0; i < p->uniforms; i++) {
      static const float none[4];
      sug_constant(l, first + i, i < have ? data + 4 * i : none);
   }
   if (p->view >= 0) {
      const float view[4] = { ctx->viewport.scale[0] < 0 ? -1 : 1, ctx->viewport.scale[1] < 0 ? -1 : 1, 1, 1 };
      sug_constant(l, first + p->view, view);
   }
   if (p->window >= 0) {
      const float window[4] = { ctx->viewport.scale[0], ctx->viewport.scale[1], ctx->viewport.translate[0], ctx->viewport.translate[1] };
      sug_constant(l, first + p->window, window);
   }
}

static void
write_state(struct sug_context *ctx, const struct sug_linked *linked)
{
   struct util_dynarray *l = &ctx->batch.list;
   const struct pipe_surface *color = ctx->fb.nr_cbufs && ctx->fb.cbufs[0].texture ? &ctx->fb.cbufs[0] : NULL;
   const struct pipe_surface *depth = ctx->fb.zsbuf.texture && sug_resource(ctx->fb.zsbuf.texture)->bo ? &ctx->fb.zsbuf : NULL;     /* without memory it is not used */
   const struct pipe_depth_stencil_alpha_state *d = ctx->dsa;
   const struct pipe_rt_blend_state *b = &ctx->blend->rt[0];
   bool swap = color && (color->format == PIPE_FORMAT_B8G8R8A8_UNORM || color->format == PIPE_FORMAT_B8G8R8X8_UNORM);
   uint32_t dirty = ctx->dirty;

   if (dirty & SUG_DIRTY_FB) {
      const struct pipe_surface *any = color ? color : depth;
      unsigned level = any->level;
      const struct sug_resource *r = sug_resource(any->texture);
      sug_reg(l, 0x10a, 0xb);
      sug_reg(l, 0x10f, 3);
      sug_reg(l, 0x110, sug_format(any->format)->target << 16);
      sug_reg(l, 0x440, 0xf0004);
      sug_reg(l, 0x441, 0);
      sug_reg(l, 0x111, place_of(depth ? depth : any) >> 4);
      sug_reg(l, 0x112, place_of(any) >> 4);
      sug_reg(l, 0x113, align(u_minify(any->texture->height0, level), 8) << 16 | r->level[level].stride);
      if (color) sug_use(ctx, sug_resource(color->texture)->bo);
      if (depth) sug_use(ctx, sug_resource(depth->texture)->bo);
   }
   if (dirty & SUG_DIRTY_VIEW) {
      const struct pipe_viewport_state *v = &ctx->viewport;
      int x0, y0, x1, y1, mx = lrintf(2 * v->translate[0]), my = lrintf(2 * v->translate[1]);
      drawn_part(ctx, &x0, &y0, &x1, &y1);
      sug_reg(l, 0x042, fui(fabsf(v->scale[0])));
      sug_reg(l, 0x043, fui(fabsf(v->scale[1])));
      sug_reg(l, 0x047, ((2 * x0 - mx) & 0xffff) | (uint32_t)(2 * y0 - my) << 16);
      sug_reg(l, 0x048, ((2 * x1 - mx) & 0xffff) | (uint32_t)(2 * y1 - my) << 16);
      sug_reg(l, 0x049, (mx & 0xffff) | (uint32_t)my << 16);
      sug_reg(l, 0x04a, 0);
      sug_reg(l, 0x041, ctx->rast->cull_face == PIPE_FACE_NONE ? 0 : (ctx->rast->cull_face == PIPE_FACE_FRONT) != ctx->rast->front_ccw ? 1 : 2);
   }
   if (dirty & (SUG_DIRTY_FB | SUG_DIRTY_BLEND)) sug_reg(l, 0x115, !color || sug_format(color->format)->bytes == 4 || ctx->blend->dither);
   if (dirty & (SUG_DIRTY_BLEND | SUG_DIRTY_DSA)) {
      unsigned mask = color ? b->colormask : 0;
      const float *c = ctx->blend_color.color;
      uint32_t constant = 0;
      if (color && !util_format_has_alpha(color->format)) mask &= 7;
      if (swap) mask = (mask & 10) | (mask & 1) << 2 | (mask >> 2 & 1);
      for (int k = 0; k < 4; k++) constant |= (uint32_t)float_to_ubyte(c[swap && k < 3 ? 2 - k : k]) << 8 * k;
      sug_reg(l, 0x100, b->blend_enable ? 0x100 : 0);
      sug_reg(l, 0x101, b->blend_enable ? b->rgb_func | b->alpha_func << 8 | factor(b->rgb_src_factor) << 16 | factor(b->rgb_dst_factor) << 20 | factor(b->alpha_src_factor) << 24 | (uint32_t)factor(b->alpha_dst_factor) << 28 : 0x01010000);
      sug_reg(l, 0x102, 3);
      sug_reg(l, 0x103, constant);
      sug_reg(l, 0x10b, mask && (b->blend_enable || mask != 15) ? 15 : 0);
      sug_reg(l, 0x10c, mask ? 15 : 0);
      bool z = depth && d->depth_enabled, st = depth && d->stencil[0].enabled && util_format_has_stencil(util_format_description(depth->format));
      sug_reg(l, 0x104, d->alpha_enabled ? 1 | compare[d->alpha_func] << 4 | float_to_ubyte(d->alpha_ref_value) << 8 : 0);
      sug_reg(l, 0x105, st ? 1 | compare[d->stencil[0].func] << 4 | d->stencil[0].writemask << 8 | ctx->stencil_ref.ref_value[0] << 16 | (uint32_t)d->stencil[0].valuemask << 24 : 0);
      sug_reg(l, 0x106, st ? stencil_op[d->stencil[0].fail_op] | stencil_op[d->stencil[0].zfail_op] << 4 | stencil_op[d->stencil[0].zpass_op] << 8 : 0);
      sug_reg(l, 0x107, (z ? 1 | compare[d->depth_func] << 4 | d->depth_writemask << 12 : 0) | mask << 8);
      sug_reg(l, 0x10d, (z ? 2 : 0) | (st ? 1 : 0));
      sug_reg(l, 0x10e, (z && d->depth_writemask ? 2 : 0) | (st ? 1 : 0));
   }
   if (ctx->batch.linked != linked) {
      sug_through(l, linked->bo->address, linked->entries);
      sug_use(ctx, linked->bo);
      ctx->batch.linked = linked;
      dirty |= SUG_DIRTY_VS_CONST | SUG_DIRTY_FS_CONST | SUG_DIRTY_TEX;
   }
   if (dirty & SUG_DIRTY_VS_CONST) write_constants(ctx, l, 0, linked->vs, 0);
   if (dirty & SUG_DIRTY_FS_CONST) write_constants(ctx, l, 1, linked->fs, linked->fs_constants);
   if (dirty & SUG_DIRTY_TEX) write_textures(ctx, l, linked->fs->units);
   ctx->dirty &= ~SUG_DIRTY_LIST;
}

/* --- Vertices --- */

struct stream { uint32_t address; unsigned stride, count, element[SUG_IO], offset[SUG_IO]; };

/* The usual case: all inputs come from buffers, at the same distances as for the draw before */
static bool
same_streams(struct sug_context *ctx, const struct sug_vertex_elements *e, unsigned inputs, int first)
{
   struct util_dynarray *l = &ctx->batch.list;
   uint32_t at[SUG_IO];

   if (e->layout.inputs != inputs)
      return false;
   for (unsigned i = 0; i < inputs; i++) {
      const struct pipe_vertex_buffer *vb = &ctx->vb[e->e[i].vertex_buffer_index];
      if (!vb->buffer.resource) return false;
      at[i] = sug_resource(vb->buffer.resource)->bo->address + vb->buffer_offset + e->e[i].src_offset + first * (int)e->e[i].src_stride;
      if (at[i] - at[0] != e->layout.away[i]) return false;
   }
   for (unsigned i = 0; i < inputs; i++) sug_use(ctx, sug_resource(ctx->vb[e->e[i].vertex_buffer_index].buffer.resource)->bo);
   memcpy(sug_words(l, ARRAY_SIZE(e->layout.words)), e->layout.words, sizeof e->layout.words);
   for (unsigned k = 0; k < e->layout.streams; k++) sug_reg(l, 0x216 + k, at[e->layout.first[k]]);
   return true;
}

static bool
vertex_streams(struct sug_context *ctx, const struct sug_linked *linked, int first, unsigned min, unsigned max)
{
   struct util_dynarray *l = &ctx->batch.list;
   struct sug_vertex_elements *e = ctx->elements;
   struct stream s[SUG_IO + 1];
   unsigned streams = 0, inputs = MAX2(linked->vs->inputs, 1), number = 0, same = 0;
   uint32_t to[2] = { 0 }, type[2] = { 0 }, size = 0, offset[4] = { 0 }, many[2] = { 0 }, start[2] = { 0 }, stride[4] = { 0 };
   uint8_t fixed[SUG_IO * 16];
   bool usual = linked->vs->inputs == inputs && inputs <= e->count;     /* all inputs come from buffers */
   uint32_t from[SUG_IO];

   if (same_streams(ctx, e, inputs, first))
      return true;
   for (unsigned i = 0; i < inputs; i++) {
      static const struct pipe_vertex_element nothing = { .src_format = PIPE_FORMAT_R32G32B32A32_FLOAT };
      const struct pipe_vertex_element *x = i < linked->vs->inputs && i < e->count ? &e->e[i] : &nothing;
      const struct pipe_vertex_buffer *vb = x == &nothing ? NULL : &ctx->vb[x->vertex_buffer_index];
      struct sug_resource *r = vb ? sug_resource(vb->buffer.resource) : NULL;
      unsigned bytes = util_format_get_blocksize(x->src_format), step = x->src_stride, k;
      uint32_t at;

      if (r && step) {
         at = r->bo->address + vb->buffer_offset + x->src_offset + first * (int)step;
         sug_use(ctx, r->bo);
         if (step > 256) {
            /* farther apart than the chip can go */
            uint32_t address;
            uint8_t *copy = sug_stream(ctx, (max - min + 1) * align(bytes, 4), 16, &address);
            const uint8_t *there = sug_bo_map(r->bo) + vb->buffer_offset + x->src_offset;
            if (!copy || !there) return false;
            for (unsigned v = min; v <= max; v++) memcpy(copy + (v - min) * align(bytes, 4), there + (first + (int)v) * (int64_t)step, bytes);
            step = align(bytes, 4);
            at = address - min * step;
            usual = false;
         }
         from[i] = at;
         for (k = 0; k < streams; k++)
            if (s[k].stride == step && at >= s[k].address && at + bytes <= s[k].address + step) break;
         if (k == streams) s[streams++] = (struct stream){ .address = at, .stride = step };
         s[k].element[s[k].count] = i;
         s[k].offset[s[k].count++] = at - s[k].address;
         continue;
      }
      /* one value for all vertices */
      usual = false;
      memset(fixed + same, 0, 16);
      if (!same) s[SUG_IO] = (struct stream){ 0 };
      if (r) memcpy(fixed + same, sug_bo_map(r->bo) + vb->buffer_offset + x->src_offset, bytes);
      s[SUG_IO].element[s[SUG_IO].count] = i;
      s[SUG_IO].offset[s[SUG_IO].count++] = same;
      same += align(bytes, 4);
      s[SUG_IO].stride = same;
   }
   if (same) {
      /* The chip has a bit for this, but with it a vertex in the middle got something else. So every vertex gets a copy. */
      uint8_t *copy = sug_stream(ctx, (max - min + 1) * same, 16, &s[SUG_IO].address);
      if (streams == SUG_IO || !copy) return false;
      for (unsigned v = min; v <= max; v++) memcpy(copy + (v - min) * same, fixed, same);
      s[SUG_IO].address -= min * same;
      s[streams++] = s[SUG_IO];
   }

   for (unsigned k = 0; k < streams; k++) {
      start[k / 8] |= number << k % 8 * 4;
      many[k / 8] |= (s[k].count - 1) << k % 8 * 4;
      stride[k / 4] |= (s[k].stride - 1) << k % 4 * 8;
      for (unsigned j = 0; j < s[k].count; j++, number++) {
         unsigned i = s[k].element[j], t = 3, n = 4;
         if (i < e->count) sug_vertex_type(e->e[i].src_format, &t, &n);
         to[number / 8] |= i << number % 8 * 4;
         type[number / 8] |= t << number % 8 * 4;
         size |= (n - 1) << 2 * number;
         offset[number / 4] |= s[k].offset[j] << number % 4 * 8;
      }
   }
   e->layout.inputs = usual ? inputs : 0;
   for (int k = 0; k < 2; k++) sug_reg(l, 0x204 + k, to[k]);
   for (int k = 0; k < 2; k++) sug_reg(l, 0x206 + k, type[k]);
   sug_reg(l, 0x208, size);
   for (int k = 0; k < 4; k++) sug_reg(l, 0x209 + k, offset[k]);
   sug_reg(l, 0x20d, streams - 1);
   for (int k = 0; k < 2; k++) sug_reg(l, 0x20e + k, many[k]);
   for (int k = 0; k < 2; k++) sug_reg(l, 0x210 + k, start[k]);
   for (int k = 0; k < 4; k++) sug_reg(l, 0x212 + k, stride[k]);
   if (usual) {
      e->layout.streams = streams;
      for (unsigned i = 0; i < inputs; i++) e->layout.away[i] = from[i] - from[0];
      for (unsigned k = 0; k < streams; k++) e->layout.first[k] = s[k].element[0];
      memcpy(e->layout.words, (const uint32_t *)util_dynarray_end(l) - ARRAY_SIZE(e->layout.words), sizeof e->layout.words);
   }
   for (unsigned k = 0; k < streams; k++) sug_reg(l, 0x216 + k, s[k].address);
   return true;
}

/* The chip knows numbers of 8 and of 16 bits. Larger ones start at the smallest one. */
static bool
indices(struct sug_context *ctx, const struct pipe_draw_info *info, const struct pipe_draw_start_count_bias *draw, bool bounds, uint32_t *address, bool *wide, unsigned *min, unsigned *max)
{
   struct sug_resource *r = info->has_user_indices ? NULL : sug_resource(info->index.resource);
   const uint8_t *from = info->has_user_indices ? info->index.user : NULL;
   uint32_t size = draw->count * info->index_size;

   *min = 0;
   *max = 0;
   *wide = info->index_size > 1;
   if (r && info->index_size <= 2 && !bounds) {
      sug_use(ctx, r->bo);
      *address = r->bo->address + draw->start * info->index_size;
      return true;
   }
   if (r) {
      if (_mesa_set_search(ctx->batch.bos, r->bo) == NULL) sug_bo_wait(r->bo, OS_TIMEOUT_INFINITE);
      from = sug_bo_map(r->bo);
   }
   from += draw->start * info->index_size;
   *min = ~0u;
   for (unsigned i = 0; i < draw->count; i++) {
      unsigned v = info->index_size == 4 ? ((const uint32_t *)from)[i] : info->index_size == 2 ? ((const uint16_t *)from)[i] : from[i];
      *min = MIN2(*min, v);
      *max = MAX2(*max, v);
   }
   if (info->index_size == 4) {
      uint16_t *to = sug_stream(ctx, draw->count * 2, 16, address);
      if (!to || *max - *min > 0xffff) return false;
      for (unsigned i = 0; i < draw->count; i++) to[i] = ((const uint32_t *)from)[i] - *min;
   } else if (r) {
      sug_use(ctx, r->bo);
      *address = r->bo->address + draw->start * info->index_size;
   } else {
      void *to = sug_stream(ctx, size, 16, address);
      if (!to) return false;
      memcpy(to, from, size);
   }
   return true;
}

static void
skip(struct sug_context *ctx, const char *why)
{
   if ((sug_debug & SUG_DEBUG_DRAWS) || !ctx->skipped)
      mesa_logw("sugilite: a draw is left out: %s", why);
   ctx->skipped++;
}

static void
draw_one(struct sug_context *ctx, const struct pipe_draw_info *info, const struct pipe_draw_start_count_bias *draw)
{
   struct util_dynarray *l = &ctx->batch.list;
   struct sug_linked *linked;
   unsigned min = 0, max = 0;
   uint32_t numbers = 0;
   bool wide = true, bounds = false, use_depth = ctx->fb.zsbuf.texture && (ctx->dsa->depth_enabled || ctx->dsa->stencil[0].enabled);
   int x0, y0, x1, y1, first = info->index_size ? draw->index_bias : (int)draw->start;

   if (draw->count < 3 || !drawn_part(ctx, &x0, &y0, &x1, &y1))
      return;
   if (!(ctx->fb.nr_cbufs && ctx->fb.cbufs[0].texture) && !ctx->fb.zsbuf.texture)
      return;
   if (!(linked = sug_link(ctx))) { skip(ctx, "no program"); return; }
   u_foreach_bit(u, linked->fs->units) {
      if (!ctx->views[u] || !ctx->samplers[u] || !sug_format(ctx->views[u]->format) || !sug_format(ctx->views[u]->format)->texture) { skip(ctx, "no texture"); return; }
      if (!sug_resource_tiles(ctx, sug_resource(ctx->views[u]->texture), 0, ~0, false)) { skip(ctx, "no memory"); return; }
   }
   if (ctx->fb.nr_cbufs && ctx->fb.cbufs[0].texture ? !sug_resource_tiles(ctx, sug_resource(ctx->fb.cbufs[0].texture), y0, y1, true) : !use_depth) return;
   if (use_depth && !sug_resource_tiles(ctx, sug_resource(ctx->fb.zsbuf.texture), 0, ~0, true)) { skip(ctx, "no memory"); return; }

   if (!sug_room(l, ROOM)) { skip(ctx, "no memory"); return; }
   write_state(ctx, linked);
   for (unsigned i = 0; i < ctx->elements->count; i++) bounds |= ctx->elements->e[i].src_stride > 256;
   if (info->index_size) {
      if (!indices(ctx, info, draw, bounds, &numbers, &wide, &min, &max)) { skip(ctx, "vertex numbers"); return; }
      if (info->index_size == 4) { first += min; max -= min; min = 0; }
   } else
      max = draw->count - 1;
   if (!vertex_streams(ctx, linked, first, min, max)) { skip(ctx, "vertices"); return; }
   sug_reg(l, 0x203, numbers);
   sug_reg(l, 0x401, info->mode == MESA_PRIM_TRIANGLES ? 0x3020 : 0x20);
   sug_reg(l, 0x404, info->mode == MESA_PRIM_TRIANGLES ? 0x20 : info->mode == MESA_PRIM_TRIANGLE_STRIP ? 0x21 : 0x22);
   sug_reg(l, 0x202, draw->count | (info->index_size ? 1u << 31 : 0) | (wide ? 1u << 28 : 0));
   ctx->batch.draws++;
   if (sug_debug & SUG_DEBUG_DRAWS)
      mesa_logi("sugilite: %u vertices, mode %u, numbers of %u bytes, part %d,%d to %d,%d", draw->count, info->mode, info->index_size, x0, y0, x1, y1);
}

static void
draw_vbo(struct pipe_context *pctx, const struct pipe_draw_info *info, unsigned drawid_offset, const struct pipe_draw_indirect_info *indirect, const struct pipe_draw_start_count_bias *draws, unsigned num_draws)
{
   struct sug_context *ctx = sug_context(pctx);

   if (indirect || info->instance_count > 1) { skip(ctx, "indirect or with instances"); return; }
   if (info->mode != MESA_PRIM_TRIANGLES && info->mode != MESA_PRIM_TRIANGLE_STRIP && info->mode != MESA_PRIM_TRIANGLE_FAN) { skip(ctx, "points or lines"); return; }
   for (unsigned i = 0; i < num_draws; i++) {
      struct pipe_draw_start_count_bias d = draws[i];
      if (info->mode == MESA_PRIM_TRIANGLES) d.count -= d.count % 3;
      draw_one(ctx, info, &d);
      if (ctx->batch.list.size > 512 << 10) sug_flush(ctx);
   }
}

/* --- Clearing --- */

static void
fill(struct sug_context *ctx, const struct pipe_surface *s, uint32_t value, unsigned bytes)
{
   struct sug_resource *r = sug_resource(s->texture);
   uint32_t start = place_of(s);
   struct drm_sugilite_step step = { .kind = SUGILITE_FILL, .fill = { start, start + r->level[s->level].layer, value, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(bytes) } };
   sug_add_step(ctx, &step);
   sug_use(ctx, r->bo);
}

static void
clear(struct pipe_context *pctx, unsigned buffers, uint32_t color_mask, uint8_t stencil_mask, const struct pipe_scissor_state *scissor, const union pipe_color_union *color, double depth, unsigned stencil)
{
   struct sug_context *ctx = sug_context(pctx);
   const struct pipe_surface *c = &ctx->fb.cbufs[0], *z = &ctx->fb.zsbuf;

   if ((buffers & PIPE_CLEAR_COLOR0) && ctx->fb.nr_cbufs && c->texture) {
      struct sug_resource *r = sug_resource(c->texture);
      union util_color v;
      unsigned bytes = color_mask & 15;
      util_pack_color(color->f, c->format, &v);
      if (!util_format_has_alpha(c->format)) { v.ui[0] |= 0xff000000; bytes |= 8; }
      if (sug_format(c->format)->swizzle[0] == PIPE_SWIZZLE_Z) bytes = (bytes & 10) | (bytes & 1) << 2 | (bytes >> 2 & 1);
      if (sug_format(c->format)->bytes == 2) v.ui[0] = v.us | (uint32_t)v.us << 16;    /* always all four colours, see clear_masked */
      if (bytes == 15) r->good = (struct sug_rows){ 0, ~0 };      /* what the lines have is not needed */
      if (!sug_resource_tiles(ctx, r, 0, ~0, true)) return;
      fill(ctx, c, v.ui[0], bytes);
   }
   if ((buffers & PIPE_CLEAR_DEPTHSTENCIL) && z->texture && sug_resource_tiles(ctx, sug_resource(z->texture), 0, ~0, true))
      fill(ctx, z, (uint32_t)(CLAMP(depth, 0, 1) * 0xffffff) << 8 | (stencil & 255), (buffers & PIPE_CLEAR_DEPTH ? 14 : 0) | (buffers & PIPE_CLEAR_STENCIL ? 1 : 0));
}

static void
clear_render_target(struct pipe_context *pctx, struct pipe_surface *dst, const union pipe_color_union *color, unsigned x, unsigned y, unsigned w, unsigned h, bool condition)
{
   util_clear_render_target(pctx, dst, color, x, y, w, h);
}

static void
clear_depth_stencil(struct pipe_context *pctx, struct pipe_surface *dst, unsigned flags, double depth, unsigned stencil, unsigned x, unsigned y, unsigned w, unsigned h, bool condition)
{
   util_clear_depth_stencil(pctx, dst, flags, depth, stencil, x, y, w, h);
}

/* --- Context --- */

static void
destroy(struct pipe_context *pctx)
{
   struct sug_context *ctx = sug_context(pctx);

   sug_resource_hand_over(ctx);
   sug_flush(ctx);
   if (ctx->blitter) util_blitter_destroy(ctx->blitter);
   if (pctx->stream_uploader) u_upload_destroy(pctx->stream_uploader);
   sug_program_fini(ctx);
   util_unreference_framebuffer_state(&ctx->fb);
   for (int i = 0; i < SUG_UNITS; i++) pipe_sampler_view_reference(&ctx->views[i], NULL);
   util_set_vertex_buffers_mask(ctx->vb, &ctx->vb_mask, NULL, 0);
   sug_bo_reference(&ctx->stream.bo, NULL);
   sug_fence_reference(pctx->screen, &ctx->last, NULL);
   if (ctx->in_fence >= 0) close(ctx->in_fence);
   FREE(ctx->constants[0].data);
   FREE(ctx->constants[1].data);
   util_dynarray_fini(&ctx->batch.steps);
   util_dynarray_fini(&ctx->batch.list);
   _mesa_set_destroy(ctx->batch.bos, NULL);
   _mesa_set_destroy(ctx->seen_by_others, NULL);
   slab_destroy_child(&ctx->transfers);
   if (ctx->skipped > 1) mesa_logw("sugilite: %u draws were left out", ctx->skipped);
   FREE(ctx);
}

struct pipe_context *
sug_context_create(struct pipe_screen *screen, void *priv, unsigned flags)
{
   struct sug_context *ctx = CALLOC_STRUCT(sug_context);
   struct pipe_context *p = &ctx->base;

   ctx->screen = sug_screen(screen);
   ctx->in_fence = -1;
   ctx->dirty = SUG_DIRTY_LIST | SUG_DIRTY_PROGRAM;
   p->screen = screen;
   p->priv = priv;
   p->destroy = destroy;
   p->draw_vbo = draw_vbo;
   p->clear = clear;
   p->clear_render_target = clear_render_target;
   p->clear_depth_stencil = clear_depth_stencil;
   p->flush = flush;
   p->create_fence_fd = create_fence_fd;
   p->fence_server_sync = fence_server_sync;
   util_dynarray_init(&ctx->batch.steps, NULL);
   util_dynarray_init(&ctx->batch.list, NULL);
   ctx->batch.bos = _mesa_pointer_set_create(NULL);
   ctx->batch.number = p_atomic_inc_return(&batches);
   ctx->seen_by_others = _mesa_pointer_set_create(NULL);
   slab_create_child(&ctx->transfers, &ctx->screen->transfers);
   sug_state_init(ctx);
   sug_program_init(ctx);
   sug_resource_context_init(ctx);
   p->stream_uploader = u_upload_create_default(p);
   p->const_uploader = p->stream_uploader;
   ctx->blitter = util_blitter_create(p);
   if (p->stream_uploader && ctx->blitter)
      return p;
   destroy(p);
   return NULL;
}
