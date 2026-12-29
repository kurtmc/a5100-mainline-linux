/* SPDX-License-Identifier: MIT */
/*
 * The kernel's side of the driver, pretended with LD_PRELOAD, and the chip as a program (chip.c) behind it. It runs every job at once.
 * The chip is strict: a mistake in a list ends the program with SUG_SHIM=strict, and is printed otherwise.
 * SUG_SHIM_RECORD=file keeps all jobs with what the processor wrote before each and what the chip made of it, for tools/gpu/replay.py.
 * SUG_SHIM_BASE=address is where the memory starts then.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "drm-shim/drm_shim.h"
#include "chip.h"
#include "sugilite_drm.h"
#include "util/u_math.h"

bool drm_shim_driver_prefers_new_render_node = true;

struct place { uint32_t start, size; };
static struct place *places;
static unsigned count, room, jobs, errors;
static uint8_t *memory;
static struct chip *chip;
static mtx_t lock;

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
   places[count++] = (struct place){ bo->mem_addr, a->size };
   mtx_unlock(&lock);
   memset(memory + bo->mem_addr, 0, a->size);
   a->handle = drm_shim_bo_get_handle(f, bo);
   a->address = bo->mem_addr;
   a->offset = drm_shim_bo_get_mmap_offset(f, bo);
   drm_shim_bo_put(bo);
   return 0;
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
   a->offset = drm_shim_bo_get_mmap_offset(f, bo);
   drm_shim_bo_put(bo);
   return 0;
}

static int gem_sync(int fd, unsigned long request, void *arg) { return 0; }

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
submit(int fd, unsigned long request, void *arg)
{
   struct drm_sugilite_submit *a = arg;
   int bad;

   mtx_lock(&lock);
   jobs++;
   if (record) {
      note_writes();
      note(JOB, a->kind, sizeof a->copy, &a->copy);
   }
   switch (a->kind) {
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
   if (a->flags & SUGILITE_FENCE_OUT) a->fence_fd = eventfd(1, EFD_CLOEXEC);      /* can be read at once, like a fence that is done */
   return 0;
}

static ioctl_fn_t ioctls[] = {
   [DRM_SUGILITE_GEM_NEW] = gem_new, [DRM_SUGILITE_GEM_INFO] = gem_info, [DRM_SUGILITE_GEM_SYNC] = gem_sync, [DRM_SUGILITE_SUBMIT] = submit,
};

void
drm_shim_driver_init(void)
{
   mtx_init(&lock, mtx_plain);
   shim_device.driver_ioctls = ioctls;
   shim_device.driver_ioctl_count = ARRAY_SIZE(ioctls);
   shim_device.driver_bo_free = forget;
   shim_device.version_major = 1;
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
}
