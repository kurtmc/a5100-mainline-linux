/* SPDX-License-Identifier: MIT */
/* Compiled programs are kept from one start of an application to the next. On Android the application's own cache does that (EGL_ANDROID_blob_cache), elsewhere Mesa's files. */
#include "sug.h"

#include "compiler/nir/nir_serialize.h"
#include "util/blob.h"
#include "util/disk_cache.h"
#include "util/ralloc.h"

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
   screen->cache = disk_cache_create("sugilite", text, 0);
   screen->base.get_disk_shader_cache = get_cache;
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
   if (!b.out_of_memory)
      disk_cache_put(screen->cache, name, b.data, b.size, NULL);
   blob_finish(&b);
}
