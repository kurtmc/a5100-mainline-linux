/* SPDX-License-Identifier: MIT */
/*
 * The kernel's side of the driver, pretended with LD_PRELOAD, and the chip as a program (chip.c) behind it. It runs every job at once.
 * The chip is strict: a mistake in a list ends the program with SUG_SHIM=strict, and is printed otherwise. With SUG_SHIM=idle it does nothing, to measure the driver alone.
 * SUG_SHIM_RECORD=file keeps all jobs with what the processor wrote before each and what the chip made of it, for tools/gpu/replay.py.
 * SUG_SHIM_VERSION=0 behaves like the first version of the kernel driver, which has one job at a time and no tiles in shared pictures.
 * SUG_SHIM_BASE=address is where the memory starts then.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "drm-shim/drm_shim.h"
#include "chip.h"
#include "sugilite_drm.h"
#include "util/hash_table.h"
#include "util/u_math.h"

bool drm_shim_driver_prefers_new_render_node = true;

struct place { uint32_t start, size, tiles, bytes; bool cached; };
static struct place *places;
static unsigned count, room, jobs, errors;
static uint8_t *memory;
static struct chip *chip;
static bool idle;
static mtx_t lock;
static struct { ino_t file; struct shim_bo *bo; } files[1024];

/* Only what is in a buffer */
static void *
look(void *data, uint32_t at, uint32_t size)
{
   for (unsigned i = 0; i < count; i++)
      if (at >= places[i].start && (uint64_t)at + size <= (uint64_t)places[i].start + places[i].size) return memory + at;
   return NULL;
}

static void
forget(struct shim_bo *bo)
{
   mtx_lock(&lock);
   for (unsigned i = 0; i < count; i++) if (places[i].start == bo->mem_addr) { places[i] = places[--count]; break; }
   for (unsigned i = 0; i < ARRAY_SIZE(files); i++) if (files[i].bo == bo) files[i].bo = NULL;
   mtx_unlock(&lock);
}

static int
gem_new(int fd, unsigned long request, void *arg)
{
   struct shim_fd *f = drm_shim_fd_lookup(fd);
   struct drm_sugilite_gem_new *a = arg;
   struct shim_bo *bo = calloc(1, sizeof *bo);
   int r;

   a->size = align(a->size, 4096);
   if ((r = drm_shim_bo_init(bo, a->size))) return r;
   mtx_lock(&lock);
   if (count == room) places = realloc(places, (room = room * 2 + 64) * sizeof *places);
   places[count++] = (struct place){ bo->mem_addr, a->size, SUGILITE_BLANK, 0, a->flags & SUGILITE_BO_CACHED };
   mtx_unlock(&lock);
   memset(memory + bo->mem_addr, 0, a->size);
   a->handle = drm_shim_bo_get_handle(f, bo);
   a->address = bo->mem_addr;
   a->offset = drm_shim_bo_get_mmap_offset(f, bo);
   drm_shim_bo_put(bo);
   return 0;
}

static struct place *
place_of(uint32_t address)
{
   for (unsigned i = 0; i < count; i++) if (places[i].start == address) return &places[i];
   return NULL;
}

static int
gem_info(int fd, unsigned long request, void *arg)
{
   struct shim_fd *f = drm_shim_fd_lookup(fd);
   struct drm_sugilite_gem_info *a = arg;
   struct shim_bo *bo = drm_shim_bo_lookup(f, a->handle);

   if (!bo) return -ENOENT;
   a->address = bo->mem_addr;
   a->size = bo->size;
   struct place *p = place_of(bo->mem_addr);
   a->tiles = p && p->cached && shim_device.version_minor ? p->tiles : 0;
   a->offset = drm_shim_bo_get_mmap_offset(f, bo);
   drm_shim_bo_put(bo);
   return 0;
}

static int
gem_tiles(int fd, unsigned long request, void *arg)
{
   struct drm_sugilite_gem_tiles *a = arg;
   struct shim_bo *bo = drm_shim_bo_lookup(drm_shim_fd_lookup(fd), a->handle);
   struct place *p = bo ? place_of(bo->mem_addr) : NULL;
   uint32_t w = a->tiles & 0xffff, h = a->tiles >> 16;

   if (bo) drm_shim_bo_put(bo);
   if (!p || !p->cached || !shim_device.version_minor || !w || !h || (w | h) & 7 || (uint64_t)w * h * a->bytes > p->size) return -EINVAL;
   p->tiles = a->tiles;
   p->bytes = a->bytes;
   return 0;
}

/* The processor wants lines */
static int
gem_sync(int fd, unsigned long request, void *arg)
{
   struct drm_sugilite_gem_sync *a = arg;
   struct shim_bo *bo = drm_shim_bo_lookup(drm_shim_fd_lookup(fd), a->handle);
   struct place *p = bo ? place_of(bo->mem_addr) : NULL;

   if (bo) drm_shim_bo_put(bo);
   if (!p) return -ENOENT;
   if (a->to > (shim_device.version_minor ? SUGILITE_SYNC_FOR_CHIP | SUGILITE_SYNC_AS_IT_IS : SUGILITE_SYNC_FOR_CHIP) || a->offset > p->size || a->size > p->size - a->offset) {
      fprintf(stderr, "chip: error: a sync that the kernel refuses: %u\n", a->to);
      return -EINVAL;
   }
   if (a->to & SUGILITE_SYNC_AS_IT_IS) return 0;
   if (p->tiles && p->tiles != SUGILITE_BLANK && a->to == SUGILITE_SYNC_FOR_CPU) {
      uint32_t w = p->tiles & 0xffff, h = p->tiles >> 16, b = p->bytes;
      uint8_t *all = malloc(w * h * b), *from = memory + p->start;
      for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
         uint32_t z = (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
         memcpy(all + (y * w + x) * b, from + ((y & ~7) * w + (x & ~7) * 8 + z) * b, b);
      }
      memcpy(from, all, w * h * b);
      free(all);
      p->tiles = 0;
   }
   if (a->to == SUGILITE_SYNC_FOR_CHIP) p->tiles = 0;
   return 0;
}

/* --- The record --- */

enum { ROOM = 24 << 20, WRITE = 1, JOB = 2, RESULT = 3 };
static FILE *record;
static uint32_t base;
static uint8_t *before;

static void
note(uint32_t kind, uint32_t at, uint32_t size, const void *data)
{
   uint32_t head[3] = { kind, at, size };
   fwrite(head, 4, 3, record);
   fwrite(data, 1, size, record);
}

/* What the processor has changed since the last job */
static void
note_writes(void)
{
   for (unsigned i = 0; i < count; i++) {
      uint32_t first = places[i].start - base, end = first + places[i].size;
      for (uint32_t at = first; at < end; at += 64) {
         uint32_t from = at;
         while (at < end && memcmp(before + at, memory + base + at, 64)) at += 64;
         if (at == from) continue;
         memcpy(before + from, memory + base + from, at - from);
         note(WRITE, from, at - from, before + from);
      }
   }
}

static void
note_result(uint32_t from, uint32_t size)
{
   if (from < base || from - base + (uint64_t)size > ROOM) return;
   note(RESULT, from - base, size, memory + from);
}

static void
note_results(const struct drm_sugilite_submit *a)
{
   static const uint8_t bytes[] = { 4, 3, 2, 2, 2 };
   uint32_t size;

   switch (a->kind) {
   case SUGILITE_FILL: note_result(a->fill.start, a->fill.end - a->fill.start); break;
   case SUGILITE_COPY: note_result(a->copy.to, a->copy.config & SUGILITE_COPY_PLAIN ? a->copy.length : (a->copy.size_to >> 16) * (a->copy.size_to & 0xffff) * bytes[a->copy.config >> 12 & 7]); break;
   case SUGILITE_DRAW:
      size = (chip_register(chip, 0x113) >> 16) * (chip_register(chip, 0x113) & 0xffff) * 4;
      if (chip_register(chip, 0x10c)) note_result(chip_register(chip, 0x112) << 4, size);
      if (chip_register(chip, 0x10e)) note_result(chip_register(chip, 0x111) << 4, size);
      break;
   }
   for (unsigned i = 0; i < count; i++) memcpy(before + places[i].start - base, memory + places[i].start, places[i].size);
   fflush(record);
}

static int
run(const struct drm_sugilite_submit *a)
{
   int bad;

   mtx_lock(&lock);
   jobs++;
   if (record) {
      note_writes();
      note(JOB, a->kind, sizeof a->copy, &a->copy);
   }
   if (idle) bad = 0;
   else switch (a->kind) {
   case SUGILITE_FILL: bad = chip_fill(chip, a->fill.start, a->fill.end, a->fill.value, a->fill.control); break;
   case SUGILITE_COPY: bad = chip_copy(chip, a->copy.from, a->copy.to, a->copy.size_to, a->copy.size_from, a->copy.config, a->copy.length, a->copy.gap_from, a->copy.gap_to); break;
   case SUGILITE_DRAW: bad = chip_draw(chip, a->draw.address, a->draw.count); break;
   default: mtx_unlock(&lock); return -EINVAL;
   }
   errors += bad;
   if (record) note_results(a);
   mtx_unlock(&lock);
   if (bad) {
      fprintf(stderr, "shim: job %u of kind %u had %d errors\n", jobs, a->kind, bad);
      if (getenv("SUG_SHIM") && !strcmp(getenv("SUG_SHIM"), "strict")) _exit(3);
   }
   return 0;
}

static int
submit(int fd, unsigned long request, void *arg)
{
   struct drm_sugilite_submit *a = arg;
   int r = run(a);

   if (r) return r;
   if (a->flags & SUGILITE_FENCE_OUT) a->fence_fd = eventfd(1, EFD_CLOEXEC);      /* can be read at once, like a fence that is done */
   return 0;
}

static int
submit_steps(int fd, unsigned long request, void *arg)
{
   struct drm_sugilite_submit_steps *a = arg;
   const struct drm_sugilite_step *steps = (const void *)(uintptr_t)a->steps;

   if (!shim_device.version_minor || !a->count || a->count > SUGILITE_STEPS) return -EINVAL;
   for (uint32_t i = 0; i < a->count; i++) {
      struct drm_sugilite_submit one = { .kind = steps[i].kind, .copy = steps[i].copy };
      int r = run(&one);
      if (r) return r;
   }
   if (a->flags & SUGILITE_FENCE_OUT) a->fence_fd = eventfd(1, EFD_CLOEXEC);
   return 0;
}

/* Files for shared pictures. drm-shim has none. Such a file does not keep its buffer: the program has to keep the handle. */
extern ioctl_fn_t core_ioctls[];

static int
to_file(int fd, unsigned long request, void *arg)
{
   struct drm_prime_handle *a = arg;
   struct shim_bo *bo = drm_shim_bo_lookup(drm_shim_fd_lookup(fd), a->handle);
   struct stat s;
   unsigned i = 0;

   if (!bo) return -ENOENT;
   drm_shim_bo_put(bo);
   if ((a->fd = memfd_create("picture", MFD_CLOEXEC)) < 0 || ftruncate(a->fd, bo->size) || fstat(a->fd, &s)) return -errno;
   mtx_lock(&lock);
   while (i < ARRAY_SIZE(files) - 1 && files[i].bo) i++;
   files[i].file = s.st_ino;
   files[i].bo = bo;
   mtx_unlock(&lock);
   return 0;
}

/* The same handle each time, as in the kernel */
static int
from_file(int fd, unsigned long request, void *arg)
{
   struct drm_prime_handle *a = arg;
   struct shim_fd *f = drm_shim_fd_lookup(fd);
   struct shim_bo *bo = NULL;
   struct stat s;

   if (fstat(a->fd, &s)) return -errno;
   mtx_lock(&lock);
   for (unsigned i = 0; i < ARRAY_SIZE(files); i++) if (files[i].bo && files[i].file == s.st_ino) bo = files[i].bo;
   mtx_unlock(&lock);
   if (!bo) return -EINVAL;
   a->handle = 0;
   mtx_lock(&f->handle_lock);
   hash_table_foreach(f->handles, e) if (e->data == bo) a->handle = (uintptr_t)e->key;
   mtx_unlock(&f->handle_lock);
   if (!a->handle) a->handle = drm_shim_bo_get_handle(f, bo);
   return 0;
}

static ioctl_fn_t ioctls[] = {
   [DRM_SUGILITE_GEM_NEW] = gem_new, [DRM_SUGILITE_GEM_INFO] = gem_info, [DRM_SUGILITE_GEM_SYNC] = gem_sync, [DRM_SUGILITE_SUBMIT] = submit,
   [DRM_SUGILITE_GEM_TILES] = gem_tiles, [DRM_SUGILITE_SUBMIT_STEPS] = submit_steps,
};

void
drm_shim_driver_init(void)
{
   mtx_init(&lock, mtx_plain);
   shim_device.driver_ioctls = ioctls;
   shim_device.driver_ioctl_count = ARRAY_SIZE(ioctls);
   shim_device.driver_bo_free = forget;
   core_ioctls[_IOC_NR(DRM_IOCTL_PRIME_HANDLE_TO_FD)] = to_file;
   core_ioctls[_IOC_NR(DRM_IOCTL_PRIME_FD_TO_HANDLE)] = from_file;
   shim_device.version_major = 1;
   shim_device.version_minor = !(getenv("SUG_SHIM_VERSION") && !strcmp(getenv("SUG_SHIM_VERSION"), "0"));
   drm_shim_platform_device_setup("sugilite", "/soc/gpu@f1000000", "sony,cxd90014-sugilite");
   memory = mmap(NULL, 4ull << 30, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_NORESERVE, shim_device.mem_fd, 0);
   if (getenv("SUG_SHIM_RECORD")) {
      record = fopen(getenv("SUG_SHIM_RECORD"), "wb");
      base = strtoul(getenv("SUG_SHIM_BASE"), NULL, 0);
      before = calloc(1, ROOM);
   }
   /* not the last page: the end of a buffer has an address too */
   util_vma_heap_finish(&shim_device.mem_heap);
   util_vma_heap_init(&shim_device.mem_heap, record ? base : 4096, record ? ROOM : (4ull << 30) - 8192);
   if (memory == MAP_FAILED) { perror("shim: memory"); exit(1); }
   chip = chip_new(look, NULL);
   idle = getenv("SUG_SHIM") && !strcmp(getenv("SUG_SHIM"), "idle");
}
