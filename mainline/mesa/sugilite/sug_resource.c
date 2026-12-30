/* SPDX-License-Identifier: MIT */
/*
 * Pictures are tiles of 8x8 points for the chip. The processor always gets lines of points: a copy that is put in order on the way.
 * A picture that others see (a window) has tiles in shared memory if the kernel agrees. Otherwise it has lines there, and the chip's copy engine goes between them and tiles of our own.
 * Memory for these is only taken when something is drawn or read, and given back at every flush, because all programs together have little.
 */
#include "sug.h"

#include <errno.h>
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

static unsigned height_of(const struct sug_resource *res) { return align(res->base.height0, 8); }
static bool in_place(const struct sug_resource *res) { return res->lines && res->bo == res->lines; }

/* Some lines of a shared picture go from the lines to the tiles or back */
static void
convert(struct sug_context *ctx, struct sug_resource *res, struct sug_rows rows, bool to_tiles)
{
   unsigned bytes = util_format_get_blocksize(res->base.format), first = rows.from * res->lines_stride * bytes;
   uint32_t size = (uint32_t)(rows.to - rows.from) << 16 | res->lines_stride, tiles = res->bo->address + res->level[0].offset + first, lines = res->lines->address + res->lines_offset + first;
   uint32_t format = bytes == 2 ? SUGILITE_RGBA4 : SUGILITE_RGBA8;
   struct drm_sugilite_step step = { .kind = SUGILITE_COPY, .copy = {
      .from = to_tiles ? lines : tiles, .to = to_tiles ? tiles : lines, .size_from = size, .size_to = size,
      .config = SUGILITE_COPY_FROM(format) | SUGILITE_COPY_TO(format) | (to_tiles ? SUGILITE_COPY_TO_TILES : 0) } };

   sug_add_step(ctx, &step);
   sug_use(ctx, res->bo);
   sug_use(ctx, res->lines);
}

/* Lets others see what was drawn */
static void
write_lines(struct sug_context *ctx, struct sug_resource *res)
{
   if (res->bo && !in_place(res) && res->drawn.from < res->drawn.to)
      convert(ctx, res, res->drawn, false);
   res->drawn = (struct sug_rows){ 0 };
}

static void
let_go(struct sug_context *ctx, struct sug_resource *res)
{
   struct pipe_resource *p = &res->base;

   write_lines(ctx, res);
   sug_bo_reference(&res->bo, NULL);
   res->good = (struct sug_rows){ 0 };
   ctx->dirty |= SUG_DIRTY_FB | SUG_DIRTY_TEX;
   pipe_resource_reference(&p, NULL);
}

/* What does the shared memory hold? Asked again after each flush, because others may have changed it. */
static void
look(struct sug_context *ctx, struct sug_resource *res)
{
   struct drm_sugilite_gem_info info = { .handle = res->lines->handle };
   uint32_t size = height_of(res) << 16 | res->lines_stride;

   if (res->lines_offset || res->level[0].stride != res->lines_stride || drmIoctl(ctx->screen->fd, DRM_IOCTL_SUGILITE_GEM_INFO, &info) || !info.tiles)
      return;
   if (info.tiles != size && info.tiles != SUGILITE_BLANK) {     /* tiles of another shape: then the kernel has to make lines */
      struct drm_sugilite_gem_sync sync = { .handle = res->lines->handle, .to = SUGILITE_SYNC_FOR_CPU, .size = res->lines->size };
      drmIoctl(ctx->screen->fd, DRM_IOCTL_SUGILITE_GEM_SYNC, &sync);
      return;
   }
   if (info.tiles == SUGILITE_BLANK && !ctx->screen->tiles)
      return;
   sug_bo_reference(&res->bo, res->lines);
   res->bo->cached = true;
   res->good = (struct sug_rows){ 0, ~0 };
   res->told = info.tiles == size;
   ctx->dirty |= SUG_DIRTY_FB | SUG_DIRTY_TEX;
}

bool
sug_shared_tiles(struct sug_context *ctx, struct sug_resource *res, unsigned from, unsigned to, bool change)
{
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
      look(ctx, res);
   }
   if (!take_memory(ctx, res))
      return false;
   if (!res->lines)
      return true;

   struct sug_rows rows = { from & ~7, MIN2(align(MIN2(to, 0xfff8), 8), height_of(res)) }, *good = &res->good;
   if (rows.from < good->from || rows.to > good->to) {
      if (good->from >= good->to) {
         convert(ctx, res, rows, true);
         *good = rows;
      } else {
         if (rows.from < good->from) convert(ctx, res, (struct sug_rows){ rows.from, good->from }, true);
         if (rows.to > good->to) convert(ctx, res, (struct sug_rows){ good->to, rows.to }, true);
         *good = (struct sug_rows){ MIN2(rows.from, good->from), MAX2(rows.to, good->to) };
      }
   }
   if (!change)
      return true;
   if (in_place(res) && !res->told) {
      struct drm_sugilite_gem_tiles tell = { .handle = res->lines->handle, .tiles = height_of(res) << 16 | res->lines_stride, .bytes = util_format_get_blocksize(res->base.format) };
      if (drmIoctl(ctx->screen->fd, DRM_IOCTL_SUGILITE_GEM_TILES, &tell))
         mesa_loge("sugilite: the kernel does not take tiles: %s", strerror(errno));
      res->told = true;
   }
   if (res->drawn.from >= res->drawn.to)
      res->drawn = rows;
   else
      res->drawn = (struct sug_rows){ MIN2(rows.from, res->drawn.from), MAX2(rows.to, res->drawn.to) };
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
      res->good = (struct sug_rows){ 0, ~0 };   /* no need to bring the tiles up to date */
      return;
   }
   sug_bo_reference(&res->bo, NULL);
   sug_context(pctx)->dirty |= SUG_DIRTY_FB | SUG_DIRTY_TEX;
}

static void flush_resource(struct pipe_context *pctx, struct pipe_resource *p) { write_lines(sug_context(pctx), sug_resource(p)); }

/* --- For the processor --- */

static const uint8_t z_order[8] = { 0, 1, 4, 5, 16, 17, 20, 21 };

/*
 * Tile by tile. A whole tile is put together in the processor's cache and goes
 * to or from the memory from its first byte to its last, several words at a
 * time: that memory is not cached, and single points in the order of the lines
 * would each go their own way to the memory chip.
 */
#define TILES(type) \
   for (unsigned ty = box->y, end = box->y + box->height; ty < end; ty = (ty | 7) + 1) { \
      unsigned rows = MIN2(8 - (ty & 7), end - ty); \
      for (unsigned tx = box->x, right = box->x + box->width; tx < right; tx = (tx | 7) + 1) { \
         unsigned columns = MIN2(8 - (tx & 7), right - tx); \
         type *line = (type *)(lines + (size_t)(ty - box->y) * lines_stride) + (tx - box->x), *there = (type *)tiles + (size_t)(ty & ~7u) * stride + (tx & ~7u) * 8; \
         bool whole = rows == 8 && columns == 8; \
         struct burst burst[2 * sizeof(type)]; \
         type *t = whole ? (type *)burst : there; \
         if (whole && !to_tiles) for (unsigned i = 0; i < ARRAY_SIZE(burst); i++) burst[i] = ((struct burst *)there)[i]; \
         for (unsigned y = 0; y < rows; y++, line = (type *)((uint8_t *)line + lines_stride)) { \
            type *row = t + 2 * z_order[(ty & 7) + y]; \
            if (whole && to_tiles) row[0] = line[0], row[1] = line[1], row[4] = line[2], row[5] = line[3], row[16] = line[4], row[17] = line[5], row[20] = line[6], row[21] = line[7]; \
            else if (whole) line[0] = row[0], line[1] = row[1], line[2] = row[4], line[3] = row[5], line[4] = row[16], line[5] = row[17], line[6] = row[20], line[7] = row[21]; \
            else if (to_tiles) for (unsigned x = 0; x < columns; x++) row[z_order[(tx & 7) + x]] = line[x]; \
            else for (unsigned x = 0; x < columns; x++) line[x] = row[z_order[(tx & 7) + x]]; \
         } \
         if (whole && to_tiles) for (unsigned i = 0; i < ARRAY_SIZE(burst); i++) ((struct burst *)there)[i] = burst[i]; \
      } \
   }

struct burst { uint32_t words[8]; };

static void
tile(uint8_t *tiles, unsigned stride, uint8_t *lines, unsigned lines_stride, const struct pipe_box *box, unsigned bytes, bool to_tiles)
{
   switch (bytes) {
   case 1: TILES(uint8_t) break;
   case 2: TILES(uint16_t) break;
   default: TILES(uint32_t) break;
   }
}

/* The bytes of the tiles that a box touches */
static void
sync_box(struct sug_resource *res, unsigned level, const struct pipe_box *box, bool for_chip)
{
   unsigned row = res->level[level].stride * 8 * util_format_get_blocksize(res->base.format), from = box->y / 8 * row, to = DIV_ROUND_UP(box->y + box->height, 8) * row;
   if (res->bo->cached)
      sug_bo_sync(res->bo, for_chip, res->level[level].offset + box->z * res->level[level].layer + from, to - from);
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
      if (!sug_resource_tiles(ctx, res, 0, ~0, usage & PIPE_MAP_WRITE))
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
   sync_box(res, level, box, false);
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
      bool had = res->bo != NULL, there = p->usage & PIPE_MAP_WRITE && sug_resource_tiles(ctx, res, 0, ~0, true) && (had || get_ready(ctx, res, PIPE_MAP_WRITE));
      uint8_t *m = there ? sug_bo_map(res->bo) : NULL;
      if (m) {
         for (int z = 0; z < p->box.depth; z++)
            tile(m + res->level[p->level].offset + (p->box.z + z) * res->level[p->level].layer, res->level[p->level].stride, t->lines + z * p->layer_stride, p->stride, &p->box, util_format_get_blocksize(res->base.format), true);
         sync_box(res, p->level, &p->box, true);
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
      usage |= PIPE_MAP_DISCARD_WHOLE_RESOURCE, res->good = (struct sug_rows){ 0, ~0 };
   if (!sug_resource_tiles(ctx, res, box->y, box->y + box->height, true) || !get_ready(ctx, res, usage | PIPE_MAP_WRITE) || !(m = sug_bo_map(res->bo)))
      return;
   sync_box(res, level, box, false);
   for (int z = 0; z < box->depth; z++)
      tile(m + res->level[level].offset + (box->z + z) * res->level[level].layer, res->level[level].stride, (uint8_t *)data + z * layer_stride, stride, box, util_format_get_blocksize(p->format), true);
   sync_box(res, level, box, true);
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
