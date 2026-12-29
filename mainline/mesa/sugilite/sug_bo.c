/* SPDX-License-Identifier: MIT */
#include "sug.h"

#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>

#include "util/libsync.h"
#include "util/os_mman.h"
#include "util/os_time.h"
#include "util/u_inlines.h"
#include "util/u_memory.h"

enum { KEEP_BYTES = 3 << 20 };   /* for each program: all of them share 64 MB */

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
   if (!bo->fence)
      return true;
   if (bo->fence->fd >= 0 && sync_wait(bo->fence->fd, timeout_ns == OS_TIMEOUT_INFINITE ? -1 : (int)(timeout_ns / 1000000)))
      return false;
   sug_fence_reference(&bo->screen->base, &bo->fence, NULL);
   return true;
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

/* Memory in one piece is slow to get, so what was used last is kept for a while */
void
sug_bo_free(struct sug_bo *bo)
{
   struct sug_screen *screen = bo->screen;

   if (bo->shared) {
      really_free(bo);
      return;
   }
   simple_mtx_lock(&screen->lock);
   list_addtail(&bo->link, &screen->unused);
   screen->unused_bytes += bo->size;
   while (screen->unused_bytes > KEEP_BYTES) {
      struct sug_bo *old = list_first_entry(&screen->unused, struct sug_bo, link);
      list_del(&old->link);
      screen->unused_bytes -= old->size;
      really_free(old);
   }
   simple_mtx_unlock(&screen->lock);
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
      simple_mtx_lock(&screen->lock);
      list_for_each_entry_safe(struct sug_bo, old, &screen->unused, link) {
         list_del(&old->link);
         really_free(old);
      }
      screen->unused_bytes = 0;
      simple_mtx_unlock(&screen->lock);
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

struct sug_bo *
sug_bo_import(struct sug_screen *screen, int fd)
{
   struct drm_sugilite_gem_info info = { 0 };
   struct sug_bo *bo;

   if (drmPrimeFDToHandle(screen->fd, fd, &info.handle) || drmIoctl(screen->fd, DRM_IOCTL_SUGILITE_GEM_INFO, &info))
      return NULL;
   bo = CALLOC_STRUCT(sug_bo);
   pipe_reference_init(&bo->reference, 1);
   bo->screen = screen;
   bo->handle = info.handle;
   bo->address = info.address;
   bo->size = info.size;
   bo->offset = info.offset;
   bo->shared = true;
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
