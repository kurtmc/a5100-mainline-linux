// SPDX-License-Identifier: MIT
/*
 * Runs the camera's own OpenGL libraries (Android 2.3, by DMP) in a small static program, without a graphics chip. Memory for the chip is ordinary memory with made-up physical addresses, and what would go to the chip lands in submitted(). The libraries come from the user's own copy of the firmware.
 */
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <math.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define CHIP_SIZE	(48u << 20)
static uint32_t CHIP_ADDRESS = 0x60000000u;	/* made up, or CHIP=ADDRESS to make lists for a real place */

static uint8_t *chip;
static uint32_t chip_used;
static pthread_mutex_t chip_lock = PTHREAD_MUTEX_INITIALIZER;

struct place { uint32_t address, size; struct place *next; };
static struct place *taken, *unused;

static int in_chip(uint32_t a) { return a >= CHIP_ADDRESS && a < CHIP_ADDRESS + CHIP_SIZE; }
static void *logical(uint32_t a) { return in_chip(a) ? chip + (a - CHIP_ADDRESS) : NULL; }
static uint32_t physical(const void *p) { uint32_t o = (const uint8_t *)p - chip; return o < CHIP_SIZE ? CHIP_ADDRESS + o : 0; }

static uint32_t chip_malloc(uint32_t size, int32_t alignment)
{
	uint32_t a = alignment < 0 ? -alignment : alignment;
	struct place *p, **l;

	if (a < 128) a = 128;
	size = (size + 127) & ~127u;
	pthread_mutex_lock(&chip_lock);
	for (l = &unused; (p = *l); l = &p->next)
		if (p->size == size && !(p->address & (a - 1))) { *l = p->next; break; }
	if (!p) {
		p = malloc(sizeof(*p));
		chip_used = (chip_used + a - 1) & ~(a - 1);
		if (chip_used + size > CHIP_SIZE) { pthread_mutex_unlock(&chip_lock); free(p); return 0; }
		p->address = CHIP_ADDRESS + chip_used; p->size = size; chip_used += size;
	}
	p->next = taken; taken = p;
	pthread_mutex_unlock(&chip_lock);
	return p->address;
}

static void chip_free(uint32_t address)
{
	pthread_mutex_lock(&chip_lock);
	for (struct place *p, **l = &taken; (p = *l); l = &p->next)
		if (p->address == address) { *l = p->next; p->next = unused; unused = p; break; }
	pthread_mutex_unlock(&chip_lock);
}

static int chip_array(int target, uint32_t size, int32_t a, uint32_t *out, int n) { (void)target; for (int i = 0; i < n; i++) if (!(out[i] = chip_malloc(size, a))) return -1; return 0; }
static void chip_free_array(uint32_t *a, int n) { while (n--) chip_free(a[n]); }
static int chip_valid(const void *p) { return physical(p) != 0; }
static int chip_write(void *to, const void *from, uint32_t n) { if (!to || !from || !n) return 1; memcpy(to, from, n); return 0; }
static int chip_read(const void *from, void *to, uint32_t n) { return chip_write(to, from, n); }

/* What Sony's libraries hand to the queue */
struct request {
	uint32_t message, kind, pid, tid, display, context, surface;
	void *(**callbacks)(void *); void **callback_data; uint32_t callback_count;
	uint32_t **fences; uint32_t fence_count, priority; int draws; void *data;
	union { struct { void *list; uint32_t address, size; } draw; uint32_t words[14]; } u;
	uint32_t info; void *mutex, *cond;
};
_Static_assert(sizeof(struct request) == 128, "layout");
static void submitted(const struct request *r);

static int queue_add(struct request *r, unsigned n)
{
	for (unsigned i = 0; i < n; i++, r++) {
		submitted(r);
		for (unsigned k = 0; k < r->fence_count; k++) {
			uint32_t *f = r->fences[k];

			pthread_mutex_lock(*(pthread_mutex_t **)&f[4]); f[8] = 0x30f2; pthread_cond_broadcast(*(pthread_cond_t **)&f[5]); f[0]--; pthread_mutex_unlock(*(pthread_mutex_t **)&f[4]);
		}
		for (unsigned k = 0; k < r->callback_count; k++) r->callbacks[k](r->callback_data[k]);
	}
	return 0;
}
static int nothing(void) { return 0; }
static int no_module(const char *name, void **module) { fprintf(stderr, "[wants module %s]\n", name); *module = NULL; return -1; }

/* The linker */
struct library { char name[40]; uint8_t *base; Elf32_Sym *symbols; char *strings; uint32_t *hash; };
static struct library libraries[8];
static int library_count;
extern void __aeabi_idiv(void), __aeabi_idivmod(void), __aeabi_l2d(void), __aeabi_uidiv(void), __aeabi_uidivmod(void), __aeabi_uldivmod(void), __cxa_finalize(void *);
static uint32_t guard = 0x5aa51234;
static void smashed(void) { fprintf(stderr, "stack smashed\n"); abort(); }
static void *open_library(const char *name, int how);
static void *find_in(void *library, const char *name);
static int close_library(void *l) { (void)l; return 0; }
static const char *no_error(void) { return "none"; }

static const struct { const char *name; void *at; } own[] = {
#define F(x) { #x, (void *)x }
	F(acos), F(acosf), F(atan2), F(ceil), F(ceilf), F(cos), F(exp), F(expf), F(fabsf), F(floor), F(floorf), F(log), F(logf), F(pow), F(powf), F(sin), F(sqrt), F(sqrtf), F(tan),
	F(__aeabi_idiv), F(__aeabi_idivmod), F(__aeabi_l2d), F(__aeabi_uidiv), F(__aeabi_uidivmod), F(__aeabi_uldivmod), F(__cxa_finalize),
	F(fclose), F(fopen), F(fprintf), F(fread), F(free), F(fwrite), F(getpid), F(gettimeofday), F(malloc), F(memcmp), F(memcpy), F(memmove), F(memset), F(nanosleep), F(printf), F(realloc), F(strcmp), F(strlen), F(strncat), F(strncmp), F(strncpy), F(vsnprintf),
	F(pthread_cond_broadcast), F(pthread_cond_destroy), F(pthread_cond_init), F(pthread_cond_signal), F(pthread_cond_timedwait), F(pthread_cond_wait), F(pthread_create), F(pthread_join), F(pthread_mutex_destroy), F(pthread_mutex_init), F(pthread_mutex_lock), F(pthread_mutex_unlock), F(pthread_self), F(sem_destroy), F(sem_init), F(sem_post), F(sem_timedwait), F(sem_wait),
#undef F
	{ "__stack_chk_guard", &guard }, { "__stack_chk_fail", smashed }, { "__aeabi_unwind_cpp_pr0", nothing }, { "__aeabi_unwind_cpp_pr1", nothing },
	{ "dlopen", open_library }, { "dlsym", find_in }, { "dlclose", close_library }, { "dlerror", no_error }, { "hw_get_module", no_module },
	{ "dmp_allocator_malloc", chip_malloc }, { "dmp_allocator_malloc_array", chip_array }, { "dmp_allocator_free", chip_free }, { "dmp_allocator_free_array", chip_free_array },
	{ "dmp_allocator_convert_into_logical", logical }, { "dmp_allocator_convert_into_physical", physical }, { "dmp_allocator_is_valid_address", chip_valid },
	{ "dmp_allocator_read_logical_memory", chip_read }, { "dmp_allocator_write_logical_memory", chip_write },
	{ "srm_request_add", queue_add }, { "srm_initialize", nothing }, { "srm_destroy", nothing }, { "srm_hw_rw_bypass", nothing }, { "srm_debug_callback_get_callback", nothing }, { "srm_get_debugcb_mask", nothing }, { "srm_get_debugcb_state", nothing }, { "srm_hardware_suspend", nothing }, { "srm_hardware_resume", nothing }, { "srm_tvgen_start", nothing }, { "srm_tvgen_stop", nothing }, { "srm_watchdog_callback", nothing },
};

static void *find_in(void *library, const char *name)
{
	struct library *l = library;

	for (uint32_t i = 1; i < l->hash[1]; i++) {
		Elf32_Sym *s = &l->symbols[i];
		if (s->st_shndx && ELF32_ST_BIND(s->st_info) != STB_LOCAL && !strcmp(l->strings + s->st_name, name)) return l->base + s->st_value;
	}
	return NULL;
}

static void *find(const char *name)
{
	void *p;

	for (size_t i = 0; i < sizeof(own) / sizeof(*own); i++) if (!strcmp(own[i].name, name)) return own[i].at;
	for (int i = 0; i < library_count; i++) if ((p = find_in(&libraries[i], name))) return p;
	return NULL;
}

static void *open_library(const char *name, int how)
{
	const char *base = strrchr(name, '/') ? strrchr(name, '/') + 1 : name;

	(void)how;
	for (int i = 0; i < library_count; i++) if (!strcmp(libraries[i].name, base)) return &libraries[i];
	fprintf(stderr, "[wants library %s]\n", name);
	return NULL;
}

static void map_library(const char *folder, const char *name)
{
	struct library *l = &libraries[library_count++];
	char path[300]; uint32_t end = 0; struct { uint32_t type, value; } *d = NULL; Elf32_Ehdr h; Elf32_Phdr ph[16];
	int fd;

	snprintf(path, sizeof(path), "%s/%s", folder, name); snprintf(l->name, sizeof(l->name), "%s", name);
	if ((fd = open(path, O_RDONLY)) < 0 || pread(fd, &h, sizeof(h), 0) != sizeof(h) || h.e_phnum > 16) { perror(path); exit(1); }
	pread(fd, ph, h.e_phnum * sizeof(*ph), h.e_phoff);
	for (int i = 0; i < h.e_phnum; i++) if (ph[i].p_type == PT_LOAD && ph[i].p_vaddr + ph[i].p_memsz > end) end = ph[i].p_vaddr + ph[i].p_memsz;
	l->base = mmap(NULL, end, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	for (int i = 0; i < h.e_phnum; i++) {
		if (ph[i].p_type == PT_LOAD) pread(fd, l->base + ph[i].p_vaddr, ph[i].p_filesz, ph[i].p_offset);
		if (ph[i].p_type == PT_DYNAMIC) d = (void *)(l->base + ph[i].p_vaddr);
	}
	close(fd);
	if (getenv("SHOW_BASES")) fprintf(stderr, "[base %s %p]\n", name, (void *)l->base);
	for (; d->type; d++) {
		if (d->type == DT_SYMTAB) l->symbols = (void *)(l->base + d->value);
		if (d->type == DT_STRTAB) l->strings = (char *)l->base + d->value;
		if (d->type == DT_HASH) l->hash = (void *)(l->base + d->value);
	}
}

static void link_library(struct library *l)
{
	Elf32_Ehdr *h = (void *)l->base; Elf32_Phdr *ph = (void *)(l->base + h->e_phoff); struct { uint32_t type, value; } *d = NULL;
	uint32_t rel[2] = { 0 }, size[2] = { 0 }, init = 0, inits = 0;

	for (int i = 0; i < h->e_phnum; i++) if (ph[i].p_type == PT_DYNAMIC) d = (void *)(l->base + ph[i].p_vaddr);
	for (; d->type; d++) switch (d->type) {
	case DT_REL: rel[0] = d->value; break; case DT_RELSZ: size[0] = d->value; break;
	case DT_JMPREL: rel[1] = d->value; break; case DT_PLTRELSZ: size[1] = d->value; break;
	case DT_INIT_ARRAY: init = d->value; break; case DT_INIT_ARRAYSZ: inits = d->value; break;
	}
	for (int k = 0; k < 2; k++) for (Elf32_Rel *r = (void *)(l->base + rel[k]); (uint8_t *)r < l->base + rel[k] + size[k]; r++) {
		uint32_t *at = (void *)(l->base + r->r_offset); Elf32_Sym *s = &l->symbols[ELF32_R_SYM(r->r_info)]; void *v = NULL;

		if (ELF32_R_TYPE(r->r_info) != R_ARM_RELATIVE) {
			const char *name = l->strings + s->st_name;
			v = s->st_shndx ? l->base + s->st_value : find(name);
			if (!v && ELF32_ST_BIND(s->st_info) != STB_WEAK) { fprintf(stderr, "%s: no %s\n", l->name, name); exit(1); }
		}
		switch (ELF32_R_TYPE(r->r_info)) {
		case R_ARM_RELATIVE: *at += (uint32_t)l->base; break;
		case R_ARM_ABS32: *at += (uint32_t)v; break;
		case R_ARM_GLOB_DAT: case R_ARM_JUMP_SLOT: *at = (uint32_t)v; break;
		default: fprintf(stderr, "%s: relocation %u\n", l->name, ELF32_R_TYPE(r->r_info)); exit(1);
		}
	}
	__builtin___clear_cache((char *)l->base, (char *)l->base + ph[0].p_memsz);
	for (uint32_t i = 0; i < inits / 4; i++) { uint32_t f = ((uint32_t *)(l->base + init))[i]; if (f && f != ~0u) ((void (*)(void))f)(); }
}

static void load(const char *folder, const char *const *names)
{
	int first = library_count;

	if (getenv("CHIP")) CHIP_ADDRESS = strtoul(getenv("CHIP"), NULL, 0);
	if (!chip) chip = mmap(NULL, CHIP_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	while (*names) map_library(folder, *names++);
	for (int i = first; i < library_count; i++) link_library(&libraries[i]);
}
