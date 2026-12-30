/* SPDX-License-Identifier: MIT */
#include "sug.h"

#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>

#include "util/hash_table.h"
#include "util/libsync.h"
#include "util/os_mman.h"
#include "util/os_time.h"
#include "util/u_inlines.h"
#include "util/u_memory.h"

enum { KEEP_BYTES = 5 << 18 };   /* for each program: enough for a window of 640x360. All programs share 40 MB */

void
sug_fence_reference(struct pipe_screen *screen, struct pipe_fence_handle **to, struct pipe_fence_handle *from)
{
   struct pipe_fence_handle *old = *to;
   if (pipe_reference(old ? &old->reference : NULL, from ? &from->reference : NULL)) {
      if (old->fd >= 0)
         close(old->fd);
      FREE(old);
   }
   *to = from;
}

bool
sug_bo_wait(struct sug_bo *bo, uint64_t timeout_ns)
{
   struct sug_screen *screen = bo->screen;
   struct pipe_fence_handle *fence = NULL;
   bool done;

   simple_mtx_lock(&screen->fence_lock);
   sug_fence_reference(&screen->base, &fence, bo->fence);
   simple_mtx_unlock(&screen->fence_lock);
   if (!fence)
      return true;
   done = fence->fd < 0 || !sync_wait(fence->fd, timeout_ns == OS_TIMEOUT_INFINITE ? -1 : (int)(timeout_ns / 1000000));
   simple_mtx_lock(&screen->fence_lock);
   if (done && bo->fence == fence)
      sug_fence_reference(&screen->base, &bo->fence, NULL);
   sug_fence_reference(&screen->base, &fence, NULL);
   simple_mtx_unlock(&screen->fence_lock);
   return done;
}

/* Programs with several threads share buffers between them */
void
sug_bo_used_by(struct sug_bo *bo, struct pipe_fence_handle *fence)
{
   simple_mtx_lock(&bo->screen->fence_lock);
   sug_fence_reference(&bo->screen->base, &bo->fence, fence);
   simple_mtx_unlock(&bo->screen->fence_lock);
}

static void
really_free(struct sug_bo *bo)
{
   if (bo->map)
      os_munmap(bo->map, bo->size);
   sug_fence_reference(&bo->screen->base, &bo->fence, NULL);
   drmCloseBufferHandle(bo->screen->fd, bo->handle);
   FREE(bo);
}

/* Before the processor reads or writes a part of a cached buffer, and after it has written it. Tiles stay tiles. */
void
sug_bo_sync(struct sug_bo *bo, bool for_chip, uint32_t offset, uint32_t size)
{
   struct drm_sugilite_gem_sync a = { .handle = bo->handle, .to = (for_chip ? SUGILITE_SYNC_FOR_CHIP : SUGILITE_SYNC_FOR_CPU) | SUGILITE_SYNC_AS_IT_IS, .offset = offset, .size = size };
   if (bo->cached)
      drmIoctl(bo->screen->fd, DRM_IOCTL_SUGILITE_GEM_SYNC, &a);
}

/* The kernel clears new memory, so what was used last is kept for a while */
static void
keep(struct sug_screen *screen, struct sug_bo *bo)
{
   list_addtail(&bo->link, &screen->unused);
   screen->unused_bytes += bo->size;
   while (screen->unused_bytes > KEEP_BYTES) {
      struct sug_bo *old = list_first_entry(&screen->unused, struct sug_bo, link);
      list_del(&old->link);
      screen->unused_bytes -= old->size;
      really_free(old);
   }
}

void
sug_bo_release(struct sug_bo *bo)
{
   struct sug_screen *screen = bo->screen;

   for (int count = p_atomic_read(&bo->reference.count), was; count > 1; count = was)
      if ((was = p_atomic_cmpxchg(&bo->reference.count, count, count - 1)) == count)
         return;
   /* The last one: another thread must not share it now, and sug_bo_import() must not find it */
   simple_mtx_lock(&screen->lock);
   if (p_atomic_dec_zero(&bo->reference.count)) {
      if (bo->shared) {
         _mesa_hash_table_remove_key(screen->shared, (void *)(uintptr_t)bo->handle);
         really_free(bo);
      } else {
         keep(screen, bo);
      }
   }
   simple_mtx_unlock(&screen->lock);
}

/* From now on others know this one, and it may come back through sug_bo_import() */
void
sug_bo_share(struct sug_bo *bo)
{
   simple_mtx_lock(&bo->screen->lock);
   if (!bo->shared)
      _mesa_hash_table_insert(bo->screen->shared, (void *)(uintptr_t)bo->handle, bo);
   p_atomic_set(&bo->shared, true);
   simple_mtx_unlock(&bo->screen->lock);
}

static struct sug_bo *
take_unused(struct sug_screen *screen, uint32_t size, bool busy)
{
   list_for_each_entry(struct sug_bo, bo, &screen->unused, link)
      if (bo->size >= size && bo->size <= size + size / 4 && (sug_bo_wait(bo, 0) || busy)) {
         list_del(&bo->link);
         screen->unused_bytes -= bo->size;
         return bo;
      }
   return NULL;
}

/* Gives back all the memory that is only kept */
void
sug_bo_empty(struct sug_screen *screen)
{
   simple_mtx_lock(&screen->lock);
   list_for_each_entry_safe(struct sug_bo, bo, &screen->unused, link) {
      list_del(&bo->link);
      really_free(bo);
   }
   screen->unused_bytes = 0;
   simple_mtx_unlock(&screen->lock);
}

/* With busy, the chip may still use the memory for something older. For new jobs that does not matter, because the chip does all jobs in order. The processor has to wait for bo->fence. */
struct sug_bo *
sug_bo_new(struct sug_screen *screen, uint32_t size, bool busy)
{
   struct drm_sugilite_gem_new args = { .size = align(MAX2(size, 1), 4096) };
   struct sug_bo *bo = NULL;

   simple_mtx_lock(&screen->lock);
   bo = take_unused(screen, args.size, false);
   if (!bo && busy)
      bo = take_unused(screen, args.size, true);
   simple_mtx_unlock(&screen->lock);
   if (bo) {
      pipe_reference_init(&bo->reference, 1);
      return bo;
   }

   if (drmIoctl(screen->fd, DRM_IOCTL_SUGILITE_GEM_NEW, &args)) {
      /* perhaps the kept ones are in the way */
      sug_bo_empty(screen);
      if (drmIoctl(screen->fd, DRM_IOCTL_SUGILITE_GEM_NEW, &args)) {
         mesa_loge("sugilite: no %u bytes: %s", args.size, strerror(errno));
         return NULL;
      }
   }
   bo = CALLOC_STRUCT(sug_bo);
   pipe_reference_init(&bo->reference, 1);
   bo->screen = screen;
   bo->handle = args.handle;
   bo->address = args.address;
   bo->size = args.size;
   bo->offset = args.offset;
   return bo;
}

/* The kernel gives the same handle each time, and one close ends it for all. So there is only one sug_bo for a handle. */
struct sug_bo *
sug_bo_import(struct sug_screen *screen, int fd)
{
   struct drm_sugilite_gem_info info = { 0 };
   struct hash_entry *known;
   struct sug_bo *bo = NULL;

   simple_mtx_lock(&screen->lock);
   if (drmPrimeFDToHandle(screen->fd, fd, &info.handle))
      goto out;
   known = _mesa_hash_table_search(screen->shared, (void *)(uintptr_t)info.handle);
   if (known) {
      bo = known->data;
      p_atomic_inc(&bo->reference.count);
      goto out;
   }
   if (drmIoctl(screen->fd, DRM_IOCTL_SUGILITE_GEM_INFO, &info)) {
      drmCloseBufferHandle(screen->fd, info.handle);
      goto out;
   }
   bo = CALLOC_STRUCT(sug_bo);
   pipe_reference_init(&bo->reference, 1);
   bo->screen = screen;
   bo->handle = info.handle;
   bo->address = info.address;
   bo->size = info.size;
   bo->offset = info.offset;
   bo->shared = true;
   _mesa_hash_table_insert(screen->shared, (void *)(uintptr_t)info.handle, bo);
out:
   simple_mtx_unlock(&screen->lock);
   return bo;
}

uint8_t *
sug_bo_map(struct sug_bo *bo)
{
   if (!bo->map) {
      void *p = os_mmap(NULL, bo->size, PROT_READ | PROT_WRITE, MAP_SHARED, bo->screen->fd, bo->offset);
      if (p == MAP_FAILED) {
         mesa_loge("sugilite: cannot map %u bytes: %s", bo->size, strerror(errno));
         return NULL;
      }
      bo->map = p;
   }
   return bo->map;
}
