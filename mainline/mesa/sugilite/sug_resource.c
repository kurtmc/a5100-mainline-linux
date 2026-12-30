/* SPDX-License-Identifier: MIT */
/*
 * Pictures are tiles of 8x8 points for the chip. The processor always gets lines of points: a copy that is put in order on the way.
 * A picture that others see (a window) has lines in shared memory, and the chip's copy engine goes between them and the tiles.
 * Memory for tiles is only taken when something is drawn or read. A picture that others see gives it back at every flush, because all programs together have little.
 */
#include "sug.h"

#include <unistd.h>
#include <xf86drm.h>

#include "drm-uapi/drm_fourcc.h"
#include "frontend/winsys_handle.h"
#include "util/format/u_format.h"
#include "util/os_time.h"
#include "util/u_blitter.h"
#include "util/u_inlines.h"
#include "util/u_memory.h"
#include "util/u_surface.h"
#include "util/u_transfer.h"

struct sug_transfer {
   struct pipe_transfer base;
   uint8_t *lines;
};
static_assert(sizeof(struct sug_transfer) <= sizeof(struct pipe_transfer) + 64, "the pool's items are large enough");

static bool
lay_out(struct sug_resource *res)
{
   struct pipe_resource *p = &res->base;
   unsigned bytes = util_format_get_blocksize(p->format), layers = MAX2(p->array_size, 1);
   uint32_t at = 0;

   for (unsigned l = 0; l <= p->last_level; l++) {
      unsigned w = align(u_minify(p->width0, l), 8), h = align(u_minify(p->height0, l), 8);
      if (l >= SUG_LEVELS)
         return false;
      if (!l && res->lines)
         w = MAX2(w, res->lines_stride);
      res->level[l].offset = at;
      res->level[l].stride = w;
      res->level[l].layer = w * h * bytes;
      at += w * h * bytes * layers;
   }
   res->size = at;
   return true;
}

static bool
take_memory(struct sug_context *ctx, struct sug_resource *res)
{
   if (res->bo)
      return true;
   res->bo = sug_bo_new(ctx->screen, res->size, true);
   ctx->dirty |= SUG_DIRTY_FB | SUG_DIRTY_TEX;
   return res->bo != NULL;
}

static void
destroy(struct pipe_screen *screen, struct pipe_resource *p)
{
   struct sug_resource *res = sug_resource(p);
   sug_bo_reference(&res->bo, NULL);
   sug_bo_reference(&res->lines, NULL);
   FREE(res);
}

static struct sug_resource *
new_resource(struct pipe_screen *screen, const struct pipe_resource *template)
{
   struct sug_resource *res = CALLOC_STRUCT(sug_resource);
   res->base = *template;
   res->base.screen = screen;
   pipe_reference_init(&res->base.reference, 1);
   return res;
}

/* The chip copies between tiles and lines only right if the width is a multiple of this. After one of 8 points the next copies go wrong too. */
#define LINE_POINTS 16

static bool
can_be_shared(enum pipe_format format)
{
   const struct sug_format *f = sug_format(format);
   return f && f->texture && (f->target || f->bytes == 2);   /* the chip cannot draw RGB565, but read it: the pictures of a video in Android. convert() copies all with two bytes alike */
}

static bool
make_lines(struct sug_resource *res)
{
   struct pipe_resource *p = &res->base;
   if (res->lines)
      return true;
   if (p->last_level || p->array_size > 1 || p->target == PIPE_BUFFER || !can_be_shared(p->format))
      return false;
   res->lines_stride = align(p->width0, LINE_POINTS);
   res->lines_offset = 0;
   res->lines = sug_bo_new(sug_screen(p->screen), res->lines_stride * align(p->height0, 8) * util_format_get_blocksize(p->format), false);
   res->lines_old = true;
   return res->lines != NULL;
}

static struct pipe_resource *
create(struct pipe_screen *screen, const struct pipe_resource *template)
{
   struct sug_resource *res = new_resource(screen, template);
   bool ok;

   if (template->target == PIPE_BUFFER) {
      res->bo = sug_bo_new(sug_screen(screen), align(template->width0, 16) + 16, false);
      ok = res->bo != NULL;
   } else {
      ok = !(template->bind & (PIPE_BIND_SHARED | PIPE_BIND_SCANOUT | PIPE_BIND_DISPLAY_TARGET)) || make_lines(res);
      ok = ok && lay_out(res);
   }
   if (ok)
      return &res->base;
   destroy(screen, &res->base);
   return NULL;
}

static struct pipe_resource *
create_with_modifiers(struct pipe_screen *screen, const struct pipe_resource *template, const uint64_t *modifiers, int count)
{
   struct pipe_resource t = *template;
   for (int i = 0; i < count; i++)
      if (modifiers[i] == DRM_FORMAT_MOD_LINEAR || modifiers[i] == DRM_FORMAT_MOD_INVALID) {
         t.bind |= PIPE_BIND_SHARED;
         return create(screen, &t);
      }
   return NULL;
}

static struct pipe_resource *
from_handle(struct pipe_screen *screen, const struct pipe_resource *template, struct winsys_handle *handle, unsigned usage)
{
   struct sug_resource *res;
   unsigned bytes = util_format_get_blocksize(template->format);

   if (handle->type != WINSYS_HANDLE_TYPE_FD || template->last_level || template->array_size > 1 || !can_be_shared(template->format) || (handle->modifier != DRM_FORMAT_MOD_LINEAR && handle->modifier != DRM_FORMAT_MOD_INVALID))
      return NULL;
   res = new_resource(screen, template);
   res->lines = sug_bo_import(sug_screen(screen), handle->handle);
   res->lines_offset = handle->offset;
   res->lines_stride = handle->stride / bytes;
   res->tiles_old = true;
   if (res->lines && handle->stride % (LINE_POINTS * bytes) == 0 && handle->offset % 8 == 0 && res->lines_stride >= template->width0 &&
       (uint64_t)handle->offset + handle->stride * align(template->height0, 8) <= res->lines->size && lay_out(res))
      return &res->base;
   mesa_loge("sugilite: a shared picture of %ux%u with %u bytes a line does not fit", template->width0, template->height0, handle->stride);
   destroy(screen, &res->base);
   return NULL;
}

static bool
get_handle(struct pipe_screen *screen, struct pipe_context *ctx, struct pipe_resource *p, struct winsys_handle *handle, unsigned usage)
{
   struct sug_resource *res = sug_resource(p);
   int fd;

   if (!make_lines(res))
      return false;
   handle->stride = res->lines_stride * util_format_get_blocksize(p->format);
   handle->offset = res->lines_offset;
   handle->modifier = DRM_FORMAT_MOD_LINEAR;
   sug_bo_share(res->lines);
   switch (handle->type) {
   case WINSYS_HANDLE_TYPE_KMS: handle->handle = res->lines->handle; return true;
   case WINSYS_HANDLE_TYPE_FD:
      if (drmPrimeHandleToFD(sug_screen(screen)->fd, res->lines->handle, DRM_CLOEXEC | DRM_RDWR, &fd))
         return false;
      handle->handle = fd;
      return true;
   default: return false;
   }
}

static bool
get_param(struct pipe_screen *screen, struct pipe_context *ctx, struct pipe_resource *p, unsigned plane, unsigned layer, unsigned level, enum pipe_resource_param param, unsigned usage, uint64_t *value)
{
   struct sug_resource *res = sug_resource(p);
   switch (param) {
   case PIPE_RESOURCE_PARAM_NPLANES: *value = 1; return true;
   case PIPE_RESOURCE_PARAM_STRIDE: if (!make_lines(res)) return false; *value = res->lines_stride * util_format_get_blocksize(p->format); return true;
   case PIPE_RESOURCE_PARAM_OFFSET: *value = res->lines_offset; return true;
   case PIPE_RESOURCE_PARAM_MODIFIER: *value = DRM_FORMAT_MOD_LINEAR; return true;
   default: return false;
   }
}

void
sug_resource_screen_init(struct sug_screen *screen)
{
   screen->base.resource_create = create;
   screen->base.resource_create_with_modifiers = create_with_modifiers;
   screen->base.resource_from_handle = from_handle;
   screen->base.resource_get_handle = get_handle;
   screen->base.resource_get_param = get_param;
   screen->base.resource_destroy = destroy;
}

/* --- Lines and tiles --- */

static void
convert(struct sug_context *ctx, struct sug_resource *res, bool to_tiles)
{
   uint32_t size = align(res->base.height0, 8) << 16 | res->lines_stride, tiles = res->bo->address + res->level[0].offset, lines = res->lines->address + res->lines_offset;
   uint32_t format = util_format_get_blocksize(res->base.format) == 2 ? SUGILITE_RGBA4 : SUGILITE_RGBA8;
   struct drm_sugilite_submit job = { .kind = SUGILITE_COPY, .copy = {
      .from = to_tiles ? lines : tiles, .to = to_tiles ? tiles : lines, .size_from = size, .size_to = size,
      .config = SUGILITE_COPY_FROM(format) | SUGILITE_COPY_TO(format) | (to_tiles ? SUGILITE_COPY_TO_TILES : 0) } };
   struct sug_bo *bos[2] = { res->bo, res->lines };

   sug_submit(ctx, &job, bos, 2);
}

static void
let_go(struct sug_context *ctx, struct sug_resource *res)
{
   struct pipe_resource *p = &res->base;

   ctx->base.flush_resource(&ctx->base, p);
   sug_bo_reference(&res->bo, NULL);
   res->tiles_old = true;
   ctx->dirty |= SUG_DIRTY_FB | SUG_DIRTY_TEX;
   pipe_resource_reference(&p, NULL);
}

bool
sug_resource_tiles(struct sug_context *ctx, struct sug_resource *res)
{
   if (!take_memory(ctx, res))
      return false;
   if (res->lines && !_mesa_set_search(ctx->seen_by_others, res)) {
      /* The program may have deleted some of the others already, and never flush. Android's system process does that with its previews of the apps. */
      set_foreach(ctx->seen_by_others, e) {
         struct sug_resource *old = (struct sug_resource *)e->key;
         if (p_atomic_read(&old->base.reference.count) == 1) {
            _mesa_set_remove(ctx->seen_by_others, e);
            let_go(ctx, old);
         }
      }
      _mesa_set_add(ctx->seen_by_others, res);
      p_atomic_inc(&res->base.reference.count);
   }
   if (res->tiles_old)
      convert(ctx, res, true);
   res->tiles_old = false;
   return true;
}

/* Others may read their pictures now, or write new ones. Mesa does not say when a picture that came as an EGL image is finished. */
void
sug_resource_hand_over(struct sug_context *ctx)
{
   set_foreach_remove(ctx->seen_by_others, e) let_go(ctx, (struct sug_resource *)e->key);
}

static void
invalidate_resource(struct pipe_context *pctx, struct pipe_resource *p)
{
   struct sug_resource *res = sug_resource(p);

   if (p->target == PIPE_BUFFER || p->last_level || p->array_size > 1)
      return;
   if (res->lines) {
      res->tiles_old = false;   /* no need to bring them up to date */
      return;
   }
   sug_bo_reference(&res->bo, NULL);
   sug_context(pctx)->dirty |= SUG_DIRTY_FB | SUG_DIRTY_TEX;
}

void
sug_resource_drawn(struct sug_resource *res)
{
   if (res->lines)
      res->lines_old = true;
}

static void
flush_resource(struct pipe_context *pctx, struct pipe_resource *p)
{
   struct sug_context *ctx = sug_context(pctx);
   struct sug_resource *res = sug_resource(p);

   if (!res->lines || !res->lines_old || !res->bo)
      return;
   res->lines_old = false;
   sug_flush(ctx);
   convert(ctx, res, false);
}

/* --- For the processor --- */

static const uint8_t z_order[8] = { 0, 1, 4, 5, 16, 17, 20, 21 };

#define TILES(type) \
   for (int y = 0; y < box->height; y++) { \
      type *line = (type *)(lines + (size_t)y * lines_stride); \
      unsigned ty = box->y + y; \
      type *row = (type *)tiles + (size_t)(ty & ~7u) * stride + 2 * z_order[ty & 7]; \
      if (to_tiles) for (int x = 0; x < box->width; x++) { unsigned tx = box->x + x; row[(tx & ~7u) * 8 + z_order[tx & 7]] = line[x]; } \
      else for (int x = 0; x < box->width; x++) { unsigned tx = box->x + x; line[x] = row[(tx & ~7u) * 8 + z_order[tx & 7]]; } \
   }

static void
tile(uint8_t *tiles, unsigned stride, uint8_t *lines, unsigned lines_stride, const struct pipe_box *box, unsigned bytes, bool to_tiles)
{
   switch (bytes) {
   case 1: TILES(uint8_t) break;
   case 2: TILES(uint16_t) break;
   default: TILES(uint32_t) break;
   }
}

static bool
in_batch(struct sug_context *ctx, struct sug_bo *bo) { return _mesa_set_search(ctx->batch.bos, bo) != NULL; }

/* Waits until the processor may touch it, or takes new memory when the old contents do not matter */
static bool
get_ready(struct sug_context *ctx, struct sug_resource *res, unsigned usage)
{
   if (usage & PIPE_MAP_UNSYNCHRONIZED)
      return true;
   if (usage & PIPE_MAP_DISCARD_WHOLE_RESOURCE && !res->lines && (in_batch(ctx, res->bo) || !sug_bo_wait(res->bo, 0))) {
      struct sug_bo *bo = sug_bo_new(ctx->screen, res->bo->size, false);
      if (bo) {
         sug_bo_reference(&res->bo, NULL);
         res->bo = bo;
         ctx->dirty |= SUG_DIRTY_TEX;
         return true;
      }
   }
   if (in_batch(ctx, res->bo))
      sug_flush(ctx);
   if (usage & PIPE_MAP_DONTBLOCK)
      return sug_bo_wait(res->bo, 0);
   return sug_bo_wait(res->bo, OS_TIMEOUT_INFINITE);
}

static void *
map(struct pipe_context *pctx, struct pipe_resource *p, unsigned level, unsigned usage, const struct pipe_box *box, struct pipe_transfer **out)
{
   struct sug_context *ctx = sug_context(pctx);
   struct sug_resource *res = sug_resource(p);
   struct sug_transfer *t;
   unsigned bytes = util_format_get_blocksize(p->format);
   uint8_t *m;

   if (p->target != PIPE_BUFFER) {
      if (usage & (PIPE_MAP_DIRECTLY | PIPE_MAP_PERSISTENT))
         return NULL;
      if (!sug_resource_tiles(ctx, res))
         return NULL;
   }
   if (!get_ready(ctx, res, usage) || !(m = sug_bo_map(res->bo)))
      return NULL;

   t = slab_zalloc(&ctx->transfers);
   pipe_resource_reference(&t->base.resource, p);
   t->base.level = level;
   t->base.usage = usage;
   t->base.box = *box;
   *out = &t->base;
   if (p->target == PIPE_BUFFER)
      return m + box->x;

   t->base.stride = align(box->width * bytes, 4);
   t->base.layer_stride = (uintptr_t)t->base.stride * box->height;
   t->lines = MALLOC(t->base.layer_stride * box->depth);
   if ((usage & PIPE_MAP_READ) || !(usage & (PIPE_MAP_DISCARD_RANGE | PIPE_MAP_DISCARD_WHOLE_RESOURCE)))
      for (int z = 0; z < box->depth; z++)
         tile(m + res->level[level].offset + (box->z + z) * res->level[level].layer, res->level[level].stride, t->lines + z * t->base.layer_stride, t->base.stride, box, bytes, false);
   if (!(usage & PIPE_MAP_WRITE))
      sug_resource_hand_over(ctx);   /* perhaps this program only reads pictures and never flushes */
   return t->lines;
}

static void
unmap(struct pipe_context *pctx, struct pipe_transfer *p)
{
   struct sug_context *ctx = sug_context(pctx);
   struct sug_transfer *t = (struct sug_transfer *)p;
   struct sug_resource *res = sug_resource(p->resource);

   if (t->lines) {
      /* The tiles may have been given back since map() */
      bool there = !(p->usage & PIPE_MAP_WRITE) || res->bo || (sug_resource_tiles(ctx, res) && get_ready(ctx, res, PIPE_MAP_WRITE));
      uint8_t *m = there && p->usage & PIPE_MAP_WRITE ? sug_bo_map(res->bo) : NULL;
      if (m) {
         for (int z = 0; z < p->box.depth; z++)
            tile(m + res->level[p->level].offset + (p->box.z + z) * res->level[p->level].layer, res->level[p->level].stride, t->lines + z * p->layer_stride, p->stride, &p->box, util_format_get_blocksize(res->base.format), true);
         sug_resource_drawn(res);
      }
      FREE(t->lines);
   }
   pipe_resource_reference(&p->resource, NULL);
   slab_free(&ctx->transfers, t);
}

static void flush_region(struct pipe_context *pctx, struct pipe_transfer *p, const struct pipe_box *box) {}

static void
texture_subdata(struct pipe_context *pctx, struct pipe_resource *p, unsigned level, unsigned usage, const struct pipe_box *box, const void *data, unsigned stride, uintptr_t layer_stride)
{
   struct sug_context *ctx = sug_context(pctx);
   struct sug_resource *res = sug_resource(p);
   uint8_t *m;

   if (box->width == p->width0 && box->height == p->height0 && !p->last_level && p->array_size <= 1)
      usage |= PIPE_MAP_DISCARD_WHOLE_RESOURCE, res->tiles_old = false;
   if (!sug_resource_tiles(ctx, res) || !get_ready(ctx, res, usage | PIPE_MAP_WRITE) || !(m = sug_bo_map(res->bo)))
      return;
   for (int z = 0; z < box->depth; z++)
      tile(m + res->level[level].offset + (box->z + z) * res->level[level].layer, res->level[level].stride, (uint8_t *)data + z * layer_stride, stride, box, util_format_get_blocksize(p->format), true);
   sug_resource_drawn(res);
}

/* --- Copies with the 3D part --- */

static void
blit(struct pipe_context *pctx, const struct pipe_blit_info *info)
{
   struct sug_context *ctx = sug_context(pctx);

   if (util_try_blit_via_copy_region(pctx, info, false))
      return;
   if (!util_blitter_is_blit_supported(ctx->blitter, info)) {
      mesa_logw("sugilite: no blit from %s to %s", util_format_short_name(info->src.format), util_format_short_name(info->dst.format));
      return;
   }
   sug_save_state(ctx);
   util_blitter_blit(ctx->blitter, info, NULL);
}

static void
copy_region(struct pipe_context *pctx, struct pipe_resource *dst, unsigned dst_level, unsigned x, unsigned y, unsigned z, struct pipe_resource *src, unsigned src_level, const struct pipe_box *box)
{
   struct sug_context *ctx = sug_context(pctx);
   const struct sug_format *f = sug_format(src->format);

   if (dst->target != PIPE_BUFFER && dst != src && f && f->texture && f->target && util_blitter_is_copy_supported(ctx->blitter, dst, src)) {
      sug_save_state(ctx);
      util_blitter_copy_texture(ctx->blitter, dst, dst_level, x, y, z, src, src_level, box);
      return;
   }
   util_resource_copy_region(pctx, dst, dst_level, x, y, z, src, src_level, box);
}

void
sug_resource_context_init(struct sug_context *ctx)
{
   ctx->base.buffer_map = map;
   ctx->base.texture_map = map;
   ctx->base.buffer_unmap = unmap;
   ctx->base.texture_unmap = unmap;
   ctx->base.transfer_flush_region = flush_region;
   ctx->base.buffer_subdata = u_default_buffer_subdata;
   ctx->base.texture_subdata = texture_subdata;
   ctx->base.resource_copy_region = copy_region;
   ctx->base.blit = blit;
   ctx->base.flush_resource = flush_resource;
   ctx->base.invalidate_resource = invalidate_resource;
}
