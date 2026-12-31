/* SPDX-License-Identifier: MIT */
/* Compiled programs are kept from one start of an application to the next. On Android the application's own cache does that (EGL_ANDROID_blob_cache), elsewhere Mesa's files. */
#include "sug.h"

#include "compiler/nir/nir_serialize.h"
#include "util/blob.h"
#include "util/disk_cache.h"
#include "util/log.h"
#include "util/ralloc.h"
#include "util/u_call_once.h"
#include "util/u_debug.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

/*
 * Programs that came with the driver, behind the end of its own file: the items, a table of them sorted by name, and this end. tools/gpu/ready.py puts them there. All processes share the memory.
 * The names are made with Mesa's build number, so what another build translated is never found.
 */
struct ready_end { char is[8]; uint32_t count, size; };	/* size: of all, with this */
struct ready_item { cache_key name; uint32_t at, size; };

static struct { const uint8_t *all; const struct ready_item *items; uint32_t count, room; } ready;
static util_once_flag ready_once = UTIL_ONCE_FLAG_INIT;

static void
find_ready(void)
{
   struct ready_end end;
   const uint8_t *map;
   struct stat s;
   Dl_info own;
   off_t start;
   int fd;

   if (!dladdr(find_ready, &own) || !own.dli_fname || (fd = open(own.dli_fname, O_RDONLY | O_CLOEXEC)) < 0)
      return;
   if (!fstat(fd, &s) && s.st_size > sizeof end && pread(fd, &end, sizeof end, s.st_size - sizeof end) == sizeof end && !memcmp(end.is, "SUGREADY", 8) &&
       end.size >= sizeof end && end.size <= s.st_size && end.size % 8 == 0 && end.count <= (end.size - sizeof end) / sizeof(struct ready_item)) {
      start = (s.st_size - end.size) & ~(off_t)(getpagesize() - 1);
      map = mmap(NULL, s.st_size - start, PROT_READ, MAP_SHARED, fd, start);
      if (map != MAP_FAILED) {
         ready.all = map + (s.st_size - end.size - start);
         ready.room = end.size - sizeof end - end.count * sizeof(struct ready_item);
         ready.items = (const void *)(ready.all + ready.room);
         ready.count = end.count;
      }
   }
   close(fd);
}

/* SUG_KEEP=FILE (on Android the property debug.mesa.sug.keep) collects what is translated, and what was found ready, for tools/gpu/ready.py. The file has to exist, and every process has to be allowed to write to it. */
enum { KEPT_KNOWN, KEPT_PROGRAM, KEPT_CODE, KEPT_USED };	/* a shader that was seen, a linked program, code for the chip, something that was ready */
struct kept { cache_key name; uint32_t size, kind; char who[24]; };

static int keep_file = -1;
static char keep_who[24];	/* the application */
static __thread bool keep_code;

static void
keep_open(void)
{
   char all[128] = "", *name = all;
   int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);

   if (fd >= 0) {
      if (read(fd, all, sizeof all - 1) < 0)
         *all = 0;
      close(fd);
   }
   if (strlen(name) >= sizeof keep_who)
      name += strlen(name) - sizeof keep_who + 1;
   strcpy(keep_who, name);
   keep_file = open(debug_get_option("SUG_KEEP", ""), O_WRONLY | O_APPEND | O_CLOEXEC);
}

static void
write_kept(const cache_key name, const void *data, size_t size, uint32_t kind)
{
   struct kept k = { .size = size, .kind = kind };
   const struct iovec all[] = { { &k, sizeof k }, { (void *)data, size } };

   memcpy(k.name, name, sizeof k.name);
   memcpy(k.who, keep_who, sizeof k.who);
   if (writev(keep_file, all, size ? 2 : 1) < 0)	/* in one piece, because many processes do it */
      mesa_loge("SUG_KEEP: %s", strerror(errno));
}

static void keep(const cache_key name, const void *data, size_t size) { write_kept(name, data, size, !data ? KEPT_KNOWN : keep_code ? KEPT_CODE : KEPT_PROGRAM); }

static const void *
get_ready(const cache_key name, size_t *size)
{
   uint32_t from = 0, to = ready.count;

   while (from < to) {
      uint32_t middle = (from + to) / 2;
      const struct ready_item *i = &ready.items[middle];
      int order = memcmp(name, i->name, sizeof i->name);

      if (!order) {
         if (i->at > ready.room || i->size > ready.room - i->at)
            return NULL;
         if (keep_file >= 0)
            write_kept(name, NULL, 0, KEPT_USED);
         *size = i->size;
         return ready.all + i->at;
      }
      if (order < 0) to = middle; else from = middle + 1;
   }
   return NULL;
}

static struct disk_cache *get_cache(struct pipe_screen *screen) { return sug_screen(screen)->cache; }

/* With a cache Mesa also lets applications save whole programs (GL_OES_get_program_binary). */
void
sug_cache_init(struct sug_screen *screen)
{
   blake3_hasher hash;
   blake3_hash id;
   char text[BLAKE3_HEX_LEN];

   _mesa_blake3_init(&hash);
   if (!disk_cache_get_function_identifier(sug_cache_init, &hash))
      return;
   _mesa_blake3_final(&hash, id);
   _mesa_blake3_format(text, id);
   screen->cache = disk_cache_create("sugilite", text, sug_debug & SUG_DEBUG_WIDE);	/* that makes other programs */
   screen->base.get_disk_shader_cache = get_cache;
   if (!screen->cache)
      return;
   if (!(sug_debug & SUG_DEBUG_TRANSLATE))
      util_call_once(&ready_once, find_ready);
   if (keep_file < 0 && debug_get_option("SUG_KEEP", NULL))
      keep_open();
   disk_cache_set_ready(screen->cache, ready.count ? get_ready : NULL, keep_file >= 0 ? keep : NULL);
}

/* What a shader is called in the cache */
void
sug_cache_name(struct sug_screen *screen, struct sug_shader *s)
{
   struct blob b;

   if (!screen->cache)
      return;
   blob_init(&b);
   nir_serialize(&b, s->nir, true);
   if (!b.out_of_memory) {
      _mesa_blake3_compute(b.data, b.size, s->name);
      s->named = true;
   }
   blob_finish(&b);
}

static void
name_of(struct sug_screen *screen, const struct sug_shader *s, const void *key, unsigned size, cache_key out)
{
   uint8_t all[sizeof s->name + sizeof(struct sug_vs_key) + sizeof(struct sug_fs_key)];

   memcpy(all, s->name, sizeof s->name);
   memcpy(all + sizeof s->name, key, size);
   disk_cache_compute_key(screen->cache, all, sizeof s->name + size, out);
}

struct sug_program *
sug_cache_get(struct sug_screen *screen, void *mem, const struct sug_shader *s, const void *key, unsigned size)
{
   struct sug_program *p;
   struct blob_reader b;
   cache_key name;
   size_t length;
   void *data;

   if (!s->named)
      return NULL;
   name_of(screen, s, key, size, name);
   data = disk_cache_get(screen->cache, name, &length);
   if (!data)
      return NULL;
   p = rzalloc(mem, struct sug_program);
   blob_reader_init(&b, data, length);
   blob_copy_bytes(&b, p, sizeof *p);
   if (!b.overrun && p->length <= length / 8 && p->constants <= SUG_CONSTANTS && p->uniforms <= p->constants) {
      p->code = rzalloc_size(p, 8 * MAX2(p->length, 1));
      p->fixed = rzalloc_size(p, 16 * MAX2(p->constants - p->uniforms, 1));
      blob_copy_bytes(&b, p->code, 8 * p->length);
      blob_copy_bytes(&b, p->fixed, 16 * (p->constants - p->uniforms));
   } else
      b.overrun = true;
   free(data);
   if (!b.overrun && b.current == b.end)
      return p;
   ralloc_free(p);
   return NULL;
}

void
sug_cache_put(struct sug_screen *screen, const struct sug_shader *s, const void *key, unsigned size, const struct sug_program *p)
{
   struct sug_program plain = *p;
   cache_key name;
   struct blob b;

   if (!s->named || p->error)
      return;
   plain.code = NULL;
   plain.fixed = NULL;
   blob_init(&b);
   blob_write_bytes(&b, &plain, sizeof plain);
   blob_write_bytes(&b, p->code, 8 * p->length);
   blob_write_bytes(&b, p->fixed, 16 * (p->constants - p->uniforms));
   name_of(screen, s, key, size, name);
   if (!b.out_of_memory) {
      keep_code = true;
      disk_cache_put(screen->cache, name, b.data, b.size, NULL);
      keep_code = false;
   }
   blob_finish(&b);
}
