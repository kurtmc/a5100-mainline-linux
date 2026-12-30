/* SPDX-License-Identifier: MIT */
/* A Gallium driver for SUGILITE, the OpenGL ES 2.0 chip by DMP in Sony CXD90014 cameras. docs/graphics-chip.md describes the chip. */
#ifndef SUG_H
#define SUG_H

#include "pipe/p_context.h"
#include "pipe/p_screen.h"
#include "pipe/p_state.h"
#include "util/list.h"
#include "util/log.h"
#include "util/set.h"
#include "util/simple_mtx.h"
#include "util/slab.h"
#include "util/u_dynarray.h"
#include "util/u_inlines.h"
#include <fcntl.h>
#include "sugilite_drm.h"

struct nir_shader;

enum { SUG_LEVELS = 13, SUG_UNITS = 8, SUG_CONSTANTS = 256, SUG_CODE = 1024, SUG_TABLE = 128, SUG_IO = 16 };
enum { SUG_DEBUG_CODE = 1, SUG_DEBUG_NIR = 2, SUG_DEBUG_DRAWS = 4, SUG_DEBUG_SYNC = 8, SUG_DEBUG_SIZES = 16, SUG_DEBUG_WIDE = 32, SUG_DEBUG_LINES = 64, SUG_DEBUG_APART = 128, SUG_DEBUG_TRANSLATE = 256 };
extern uint32_t sug_debug;

/* --- Memory --- */

struct pipe_fence_handle {
   struct pipe_reference reference;
   int fd;                      /* a sync file, -1 when done */
};

struct sug_bo {
   struct pipe_reference reference;
   struct sug_screen *screen;
   struct list_head link;       /* in the screen's list of unused ones */
   uint32_t handle, address, size;
   uint32_t batch;              /* the number of the last batch that got it */
   uint64_t offset;
   uint8_t *map;
   bool shared;
   bool cached;                 /* the processor's view of it, see sug_bo_sync() */
   struct pipe_fence_handle *fence;     /* the last job that uses it */
};

struct sug_bo *sug_bo_new(struct sug_screen *screen, uint32_t size, bool busy);
struct sug_bo *sug_bo_import(struct sug_screen *screen, int fd);
void sug_bo_share(struct sug_bo *bo);
void sug_bo_empty(struct sug_screen *screen);
void sug_bo_release(struct sug_bo *bo);
void sug_bo_used_by(struct sug_bo *bo, struct pipe_fence_handle *fence);
uint8_t *sug_bo_map(struct sug_bo *bo);
bool sug_bo_wait(struct sug_bo *bo, uint64_t timeout_ns);
void sug_bo_sync(struct sug_bo *bo, bool for_chip, uint32_t offset, uint32_t size);
void sug_fence_reference(struct pipe_screen *screen, struct pipe_fence_handle **to, struct pipe_fence_handle *from);

static inline void
sug_bo_reference(struct sug_bo **to, struct sug_bo *from)
{
   struct sug_bo *old = *to;
   if (from)
      p_atomic_inc(&from->reference.count);
   *to = from;
   if (old)
      sug_bo_release(old);
}

/* --- Screen --- */

struct sug_screen {
   struct pipe_screen base;
   int fd;
   simple_mtx_t lock, fence_lock;
   struct hash_table *shared;   /* handle to sug_bo, for those that other programs or other parts of this one know */
   struct list_head unused;     /* oldest first */
   uint32_t unused_bytes;
   struct slab_parent_pool transfers;
   struct disk_cache *cache;    /* of compiled programs */
   bool steps, tiles;           /* the kernel takes several jobs at once, and shared pictures may be tiles */
};

static inline struct sug_screen *sug_screen(struct pipe_screen *p) { return (struct sug_screen *)p; }
struct pipe_screen *sug_screen_create(int fd, const struct pipe_screen_config *config);
void sug_resource_screen_init(struct sug_screen *screen);

/* What the chip calls a format */
struct sug_format {
   uint8_t texture;             /* for register 0x58f, 0 is none */
   uint8_t bytes;
   uint8_t target;              /* for register 0x110, 0 cannot be drawn to */
   uint8_t swizzle[4];          /* what a program sees */
};
const struct sug_format *sug_format(enum pipe_format format);
bool sug_vertex_type(enum pipe_format format, unsigned *type, unsigned *components);

/* --- Resources --- */

/* Some lines of a picture, multiples of 8 */
struct sug_rows { uint16_t from, to; };

/*
 * A picture is kept in tiles of 8x8 points. One that is shared with others has memory for lines of points in "lines" as well. If the kernel
 * agrees, that memory holds the tiles instead, and "bo" is the same as "lines": nothing has to be copied then between the program that draws
 * a window and the one that puts the windows together.
 */
struct sug_resource {
   struct pipe_resource base;
   struct sug_bo *bo;           /* tiles, or the bytes of a buffer. NULL for a picture that was not used yet */
   uint32_t size;               /* of all tiles */
   struct { uint32_t offset, stride, layer; } level[SUG_LEVELS];        /* stride in points, layer in bytes */
   struct sug_bo *lines;
   uint32_t lines_offset, lines_stride;
   struct sug_rows good;        /* of a shared one: where the tiles have what the lines have, or newer points */
   struct sug_rows drawn;       /* and where only they have them */
   bool told;                   /* the kernel knows that "lines" holds tiles */
};

static inline struct sug_resource *sug_resource(struct pipe_resource *p) { return (struct sug_resource *)p; }
struct sug_context;
void sug_resource_context_init(struct sug_context *ctx);
/* Before the chip reads the tiles or changes some of their lines: they get memory, and what a shared picture has there. False if there is no memory. */
bool sug_shared_tiles(struct sug_context *ctx, struct sug_resource *res, unsigned from, unsigned to, bool change);
void sug_resource_hand_over(struct sug_context *ctx);

static inline bool
sug_resource_tiles(struct sug_context *ctx, struct sug_resource *res, unsigned from, unsigned to, bool change)
{
   return (!res->lines && res->bo) || sug_shared_tiles(ctx, res, from, to, change);
}

/* --- Programs --- */

/* A finished program. Numbers of constants and operand entries start at 0, sug_link() moves them. */
struct sug_program {
   uint32_t (*code)[2];
   unsigned length;
   uint32_t table[SUG_TABLE], care[SUG_TABLE];  /* care: the bits of the entry that something uses */
   unsigned entries;
   unsigned uniforms, constants;        /* the first ones are the program's, the others are "fixed" */
   float (*fixed)[4];
   int view;                    /* the constant that turns the picture upside down, or -1 */
   int window;                  /* the one with half the size and the middle of the view, or -1 */
   unsigned inputs, outputs, kept;
   uint32_t units;
   bool kills, depth;
   uint8_t slot[SUG_IO];        /* vertex program: which varying each output is; pixel program: each input */
   char *error;
};

struct sug_vs_key {
   uint8_t slots;               /* the outputs the pixel program wants, in its order */
   uint8_t slot[SUG_IO];
};
struct sug_fs_key {
   uint8_t swizzle[SUG_UNITS][4];
   bool swap;                   /* the target has blue first */
   bool flat;                   /* the vertex program always writes 1 as w. Only set for programs that need the place on the screen. */
};

const struct nir_shader_compiler_options *sug_compiler_options(void);
void sug_nir_prepare(struct nir_shader *nir);
/* The number of an entry with these bits, a new one if necessary. SUG_TABLE if there is no room. */
unsigned sug_table_entry(uint32_t *table, uint32_t *care, unsigned *entries, uint32_t value, uint32_t bits);
struct sug_program *sug_compile_vs(void *mem, const struct nir_shader *nir, const struct sug_vs_key *key);
struct sug_program *sug_compile_fs(void *mem, const struct nir_shader *nir, const struct sug_fs_key *key);

struct sug_shader {
   struct nir_shader *nir;
   bool pixel;
   bool prepared;               /* sug_nir_prepare() was done, which only matters for compiling */
   bool named;                  /* it has a name in the cache */
   bool flat;                   /* vertex program: always writes 1 as w; pixel program: may use that */
   uint8_t name[32];
   struct list_head variants;
};

struct sug_variant {
   struct list_head link;
   union { struct sug_vs_key vs; struct sug_fs_key fs; } key;
   struct sug_program *program;
};

void sug_cache_init(struct sug_screen *screen);
void sug_cache_name(struct sug_screen *screen, struct sug_shader *s);
struct sug_program *sug_cache_get(struct sug_screen *screen, void *mem, const struct sug_shader *s, const void *key, unsigned size);
void sug_cache_put(struct sug_screen *screen, const struct sug_shader *s, const void *key, unsigned size, const struct sug_program *p);

/* A vertex and a pixel program together, as lists for the chip */
struct sug_linked {
   struct sug_program *vs, *fs;
   struct sug_bo *bo;
   uint32_t entries;            /* of the list in bo */
   uint32_t vs_entry, fs_entry, fs_constants;
};

/* --- Context --- */

struct sug_vertex_elements {
   unsigned count;
   struct pipe_vertex_element e[SUG_IO];
   /* What vertex_streams() made of them last. The next draw often has the same with other addresses. */
   struct {
      unsigned inputs, streams; /* inputs is 0 if there is nothing */
      uint32_t away[SUG_IO];    /* the address of each input less that of the first one */
      uint8_t first[SUG_IO];    /* the input that each stream starts with */
      uint32_t words[36];       /* registers 0x204 to 0x215 */
   } layout;
};

/* Jobs are collected and go to the kernel together */
struct sug_batch {
   struct util_dynarray steps;  /* struct drm_sugilite_step */
   struct util_dynarray list;   /* of the draws after them. uint32_t pairs */
   struct set *bos;
   uint32_t number;             /* no other batch in the program has it */
   const struct sug_linked *linked;     /* the programs that are loaded at this point of the list */
   unsigned draws;
};

enum {
   SUG_DIRTY_FB = 1 << 0, SUG_DIRTY_VIEW = 1 << 1, SUG_DIRTY_RAST = 1 << 2, SUG_DIRTY_BLEND = 1 << 3, SUG_DIRTY_DSA = 1 << 4,
   SUG_DIRTY_TEX = 1 << 5, SUG_DIRTY_VS_CONST = 1 << 6, SUG_DIRTY_FS_CONST = 1 << 7, SUG_DIRTY_PROGRAM = 1 << 8,
   SUG_DIRTY_LIST = SUG_DIRTY_PROGRAM - 1,      /* what a new list has to say */
};

struct sug_context {
   struct pipe_context base;
   struct sug_screen *screen;
   struct blitter_context *blitter;
   struct primconvert_context *primconvert;
   struct slab_child_pool transfers;
   uint32_t dirty;

   struct pipe_framebuffer_state fb;
   struct pipe_viewport_state viewport;
   struct pipe_scissor_state scissor;
   struct pipe_blend_color blend_color;
   struct pipe_stencil_ref stencil_ref;
   struct pipe_blend_state *blend;
   struct pipe_rasterizer_state *rast;
   struct pipe_depth_stencil_alpha_state *dsa;
   struct sug_vertex_elements *elements;
   struct pipe_vertex_buffer vb[SUG_IO];
   uint32_t vb_mask;
   struct { float *data; unsigned size, room; } constants[2];
   struct pipe_sampler_state *samplers[SUG_UNITS];
   struct pipe_sampler_view *views[SUG_UNITS];
   unsigned num_samplers, num_views;
   struct sug_shader *vs, *fs;
   struct hash_table *linked;
   struct sug_linked *now;      /* what sug_link() found, as long as SUG_DIRTY_PROGRAM is not set */

   struct set *seen_by_others;  /* resources with lines that this context used since the last flush */
   struct sug_batch batch;
   struct { struct sug_bo *bo; uint32_t at; } stream;   /* room for lists and constant vertex values */
   int in_fence;                /* the next job waits for this sync file */
   struct pipe_fence_handle *last;
   unsigned skipped;
};

static inline struct sug_context *sug_context(struct pipe_context *p) { return (struct sug_context *)p; }
struct pipe_context *sug_context_create(struct pipe_screen *screen, void *priv, unsigned flags);
void sug_state_init(struct sug_context *ctx);
void sug_draw_init(struct sug_context *ctx);
void sug_program_init(struct sug_context *ctx);
struct sug_linked *sug_link(struct sug_context *ctx);
void sug_program_fini(struct sug_context *ctx);

void sug_flush(struct sug_context *ctx);
void sug_end_list(struct sug_context *ctx);
void sug_use(struct sug_context *ctx, struct sug_bo *bo);
/* Adds a fill or a copy to what was collected */
void sug_add_step(struct sug_context *ctx, const struct drm_sugilite_step *step);
/* Room for data the chip reads. Returns the place for the processor. */
void *sug_stream(struct sug_context *ctx, uint32_t size, uint32_t align, uint32_t *address);
void sug_save_state(struct sug_context *ctx);

#endif
