/* SPDX-License-Identifier: MIT */
#include "sug.h"

#include <unistd.h>
#include <xf86drm.h>

#include "drm-uapi/drm_fourcc.h"
#include "util/disk_cache.h"
#include "util/hash_table.h"
#include "util/libsync.h"
#include "util/os_time.h"
#include "util/ralloc.h"
#include "util/u_debug.h"
#include "util/u_memory.h"
#include "util/u_screen.h"

uint32_t sug_debug;
static const struct debug_named_value debug_options[] = {
   { "code", SUG_DEBUG_CODE, "print the finished programs" },
   { "sizes", SUG_DEBUG_SIZES, "print only how long the finished programs are" },
   { "wide", SUG_DEBUG_WIDE, "leave places empty after every instruction, to find timing errors" },
   { "nir", SUG_DEBUG_NIR, "print the programs before they are translated" },
   { "draws", SUG_DEBUG_DRAWS, "print each draw, and why one was left out" },
   { "sync", SUG_DEBUG_SYNC, "wait for each job" },
   { "lines", SUG_DEBUG_LINES, "shared pictures are always lines, to compare" },
   { "apart", SUG_DEBUG_APART, "give the kernel each job for itself, to compare" },
   { "translate", SUG_DEBUG_TRANSLATE, "do not take the finished programs that came with the driver, to compare" },
   DEBUG_NAMED_VALUE_END
};
DEBUG_GET_ONCE_FLAGS_OPTION(sug_debug, "SUG_DEBUG", debug_options, 0)

#define SWIZZLE(r, g, b, a) { PIPE_SWIZZLE_##r, PIPE_SWIZZLE_##g, PIPE_SWIZZLE_##b, PIPE_SWIZZLE_##a }

const struct sug_format *
sug_format(enum pipe_format format)
{
   static const struct sug_format rgba = { 0x19, 4, 5, SWIZZLE(X, Y, Z, W) }, rgbx = { 0x19, 4, 5, SWIZZLE(X, Y, Z, 1) },
      bgra = { 0x19, 4, 5, SWIZZLE(Z, Y, X, W) }, bgrx = { 0x19, 4, 5, SWIZZLE(Z, Y, X, 1) },
      rgb565 = { 3, 2, 0, SWIZZLE(X, Y, Z, 1) }, rgb5a1 = { 2, 2, 0, SWIZZLE(X, Y, Z, W) }, rgba4 = { 4, 2, 4, SWIZZLE(X, Y, Z, W) },
      la = { 5, 2, 0, SWIZZLE(X, X, X, W) }, rg = { 5, 2, 0, SWIZZLE(X, W, 0, 1) }, l = { 7, 1, 0, SWIZZLE(X, X, X, 1) },
      r = { 7, 1, 0, SWIZZLE(X, 0, 0, 1) }, i = { 7, 1, 0, SWIZZLE(X, X, X, X) }, a = { 8, 1, 0, SWIZZLE(0, 0, 0, W) },
      depth = { 0, 4, 5, SWIZZLE(X, X, X, 1) };

   switch (format) {
   case PIPE_FORMAT_R8G8B8A8_UNORM: return &rgba;
   case PIPE_FORMAT_R8G8B8X8_UNORM: return &rgbx;
   case PIPE_FORMAT_B8G8R8A8_UNORM: return &bgra;
   case PIPE_FORMAT_B8G8R8X8_UNORM: return &bgrx;
   case PIPE_FORMAT_B5G6R5_UNORM: return &rgb565;
   case PIPE_FORMAT_A1B5G5R5_UNORM: return &rgb5a1;
   case PIPE_FORMAT_A4B4G4R4_UNORM: return &rgba4;
   case PIPE_FORMAT_L8A8_UNORM: return &la;
   case PIPE_FORMAT_R8G8_UNORM: return &rg;
   case PIPE_FORMAT_L8_UNORM: return &l;
   case PIPE_FORMAT_R8_UNORM: return &r;
   case PIPE_FORMAT_I8_UNORM: return &i;
   case PIPE_FORMAT_A8_UNORM: return &a;
   case PIPE_FORMAT_S8_UINT_Z24_UNORM:
   case PIPE_FORMAT_X8Z24_UNORM: return &depth;
   default: return NULL;
   }
}

bool
sug_vertex_type(enum pipe_format format, unsigned *type, unsigned *components)
{
#define TYPE(prefix, suffix, number) \
   case PIPE_FORMAT_R##prefix##_##suffix: *type = number; *components = 1; return true; \
   case PIPE_FORMAT_R##prefix##G##prefix##_##suffix: *type = number; *components = 2; return true; \
   case PIPE_FORMAT_R##prefix##G##prefix##B##prefix##_##suffix: *type = number; *components = 3; return true; \
   case PIPE_FORMAT_R##prefix##G##prefix##B##prefix##A##prefix##_##suffix: *type = number; *components = 4; return true;
   switch (format) {
   TYPE(8, SSCALED, 0) TYPE(8, USCALED, 1) TYPE(16, SSCALED, 2) TYPE(32, FLOAT, 3) TYPE(16, USCALED, 7)
   TYPE(8, SNORM, 8) TYPE(8, UNORM, 9) TYPE(16, SNORM, 10) TYPE(16, UNORM, 11)
   default: return false;
   }
}

static bool
is_format_supported(struct pipe_screen *screen, enum pipe_format format, enum pipe_texture_target target, unsigned samples, unsigned storage_samples, unsigned usage)
{
   const struct sug_format *f = sug_format(format);
   unsigned type, components;

   if (MAX2(1, samples) != 1 || MAX2(1, storage_samples) != 1)
      return false;
   if (target == PIPE_BUFFER) {
      if (usage & PIPE_BIND_VERTEX_BUFFER)
         return sug_vertex_type(format, &type, &components);
      if (usage & PIPE_BIND_INDEX_BUFFER)
         return format == PIPE_FORMAT_R8_UINT || format == PIPE_FORMAT_R16_UINT;
      return false;
   }
   if (target != PIPE_TEXTURE_2D && target != PIPE_TEXTURE_RECT && target != PIPE_TEXTURE_CUBE)
      return false;
   if (!f)
      return false;
   if ((usage & PIPE_BIND_DEPTH_STENCIL) && f->texture)
      return false;
   if ((usage & (PIPE_BIND_RENDER_TARGET | PIPE_BIND_DISPLAY_TARGET | PIPE_BIND_SCANOUT | PIPE_BIND_BLENDABLE)) && (!f->texture || !f->target))
      return false;
   if ((usage & PIPE_BIND_SAMPLER_VIEW) && !f->texture)
      return false;
   return true;
}

static void
query_dmabuf_modifiers(struct pipe_screen *screen, enum pipe_format format, int max, uint64_t *modifiers, unsigned *external_only, int *count)
{
   *count = 1;
   if (max < 1)
      return;
   modifiers[0] = DRM_FORMAT_MOD_LINEAR;
   if (external_only)
      external_only[0] = false;
}

static bool
is_dmabuf_modifier_supported(struct pipe_screen *screen, uint64_t modifier, enum pipe_format format, bool *external_only)
{
   if (external_only)
      *external_only = false;
   return modifier == DRM_FORMAT_MOD_LINEAR;
}

static const char *get_name(struct pipe_screen *screen) { return "SUGILITE"; }
static const char *get_vendor(struct pipe_screen *screen) { return "Mesa"; }
static const char *get_device_vendor(struct pipe_screen *screen) { return "DMP"; }
static int get_screen_fd(struct pipe_screen *screen) { return sug_screen(screen)->fd; }

static bool
fence_finish(struct pipe_screen *screen, struct pipe_context *ctx, struct pipe_fence_handle *fence, uint64_t timeout)
{
   return fence->fd < 0 || !sync_wait(fence->fd, timeout == OS_TIMEOUT_INFINITE ? -1 : (int)(timeout / 1000000));
}

static int fence_get_fd(struct pipe_screen *screen, struct pipe_fence_handle *fence) { return fence->fd < 0 ? -1 : os_dupfd_cloexec(fence->fd); }

static void
destroy(struct pipe_screen *pscreen)
{
   struct sug_screen *screen = sug_screen(pscreen);

   sug_bo_empty(screen);
   _mesa_hash_table_destroy(screen->shared, NULL);
   simple_mtx_destroy(&screen->fence_lock);
   slab_destroy_parent(&screen->transfers);
   if (screen->cache) disk_cache_destroy(screen->cache);
   simple_mtx_destroy(&screen->lock);
   close(screen->fd);
   ralloc_free(screen);
}

static void
init_caps(struct sug_screen *screen)
{
   struct pipe_caps *caps = (struct pipe_caps *)&screen->base.caps;

   u_init_pipe_screen_caps(&screen->base, 1);
   for (int i = 0; i < 2; i++) {
      struct pipe_shader_caps *s = (struct pipe_shader_caps *)&screen->base.shader_caps[i ? MESA_SHADER_FRAGMENT : MESA_SHADER_VERTEX];
      s->max_instructions = s->max_alu_instructions = 512;
      s->max_tex_instructions = s->max_tex_indirections = i ? 64 : 0;
      s->max_control_flow_depth = 16;
      s->max_inputs = i ? 13 : SUG_IO;  /* the pixel program's first v register is the place */
      s->max_outputs = i ? 1 : 14;
      s->max_const_buffer0_size = 128 * 4 * sizeof(float); /* both programs share 256 constants */
      s->max_const_buffers = 1;
      s->max_temps = 64;
      s->max_texture_samplers = s->max_sampler_views = i ? SUG_UNITS : 0;
   }

   caps->npot_textures = true;
   caps->texture_swizzle = true;        /* done by the program */
   caps->blend_equation_separate = true;
   caps->uma = true;
   caps->native_fence_fd = true;
   caps->max_texture_2d_size = 4096;
   caps->max_texture_cube_levels = 11;
   caps->max_texture_3d_levels = 0;
   caps->max_render_targets = 1;
   caps->fs_coord_origin_upper_left = true;     /* where a picture's memory starts */
   caps->fs_coord_origin_lower_left = false;
   caps->fs_coord_pixel_center_half_integer = true;
   caps->fs_position_is_sysval = true;
   caps->fragment_shader_derivatives = false;
   caps->flatshade = false;
   caps->alpha_test = true;
   caps->two_sided_color = false;
   caps->clip_planes = 0;
   caps->point_size_fixed = false;
   caps->texture_transfer_modes = 0;
   caps->shareable_shaders = false;
   caps->user_vertex_buffers = false;
   caps->vertex_input_alignment = PIPE_VERTEX_INPUT_ALIGNMENT_4BYTE;
   caps->max_vertex_buffers = SUG_IO;
   caps->device_type = PIPE_DEVICE_TYPE_INTEGRATED_GPU;
   caps->video_memory = 0;
   caps->supported_prim_modes = BITFIELD_BIT(MESA_PRIM_TRIANGLES) | BITFIELD_BIT(MESA_PRIM_TRIANGLE_STRIP) | BITFIELD_BIT(MESA_PRIM_TRIANGLE_FAN);
   caps->supported_prim_modes_with_restart = 0;
   caps->primitive_restart = false;
   caps->min_line_width = caps->min_line_width_aa = caps->max_line_width = caps->max_line_width_aa = 1;
   caps->min_point_size = caps->min_point_size_aa = caps->max_point_size = caps->max_point_size_aa = 1;
   caps->max_texture_lod_bias = 0;
   caps->max_varyings = 13;
}

struct pipe_screen *
sug_screen_create(int fd, const struct pipe_screen_config *config)
{
   struct sug_screen *screen = rzalloc(NULL, struct sug_screen);

   sug_debug = debug_get_option_sug_debug();
   screen->fd = fd;
   drmVersionPtr version = drmGetVersion(fd);
   bool newer = version && (version->version_major > 1 || version->version_minor >= 1);
   screen->steps = newer && !(sug_debug & SUG_DEBUG_APART);
   screen->tiles = newer && !(sug_debug & SUG_DEBUG_LINES);
   drmFreeVersion(version);
   simple_mtx_init(&screen->lock, mtx_plain);
   list_inithead(&screen->unused);
   simple_mtx_init(&screen->fence_lock, mtx_plain);
   screen->shared = _mesa_hash_table_create(NULL, _mesa_hash_pointer, _mesa_key_pointer_equal);
   sug_cache_init(screen);
   slab_create_parent(&screen->transfers, sizeof(struct pipe_transfer) + 64, 16);

   for (unsigned i = 0; i <= MESA_SHADER_COMPUTE; i++)
      screen->base.nir_options[i] = sug_compiler_options();
   screen->base.destroy = destroy;
   screen->base.get_name = get_name;
   screen->base.get_vendor = get_vendor;
   screen->base.get_device_vendor = get_device_vendor;
   screen->base.get_screen_fd = get_screen_fd;
   screen->base.context_create = sug_context_create;
   screen->base.is_format_supported = is_format_supported;
   screen->base.query_dmabuf_modifiers = query_dmabuf_modifiers;
   screen->base.is_dmabuf_modifier_supported = is_dmabuf_modifier_supported;
   screen->base.fence_reference = sug_fence_reference;
   screen->base.fence_finish = fence_finish;
   screen->base.fence_get_fd = fence_get_fd;
   sug_resource_screen_init(screen);
   init_caps(screen);
   return &screen->base;
}
