// start LINKER PROGRAM ARGS: starts Android's linker with the area for the upper NEON registers that our kernel module gives each thread
#include <elf.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <unistd.h>
#include <signal.h>
#include <stdint.h>
#include <ucontext.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t s32; typedef int64_t s64;
#include "../../mainline/neon/float.h"
static int peek(u32 at, int size, u64 *x) { u8 *p = (u8 *)at; u64 v = 0; for (int i = 0; i < size; i++) v |= (u64)p[i] << 8 * i; *x = v; return 0; }
static int poke(u32 at, int size, u64 x) { u8 *p = (u8 *)at; for (int i = 0; i < size; i++) p[i] = x >> 8 * i; return 0; }
#define NEON_READ(at, size, x) peek(at, size, x)
#define NEON_WRITE(at, size, x) poke(at, size, x)
#define NEON_VFP(b, text, s) __asm__ volatile(".fpu vfpv4\nvldmia %0, {d0-d2}\n" text "\nvstmia %0, {d0}" :: "r"(b) : "cc", "memory", "d0", "d1", "d2")
#include "../../mainline/neon/neon.h"
volatile unsigned traps;
/* As our kernel does it: the instructions that this processor does not have */
static void on_ill(int sig, siginfo_t *info, void *context)
{
	ucontext_t *c = context; u32 *regs = (u32 *)&c->uc_mcontext.arm_r0, *f = (u32 *)c->uc_regspace; u64 *home, d[32]; u32 pc = regs[15], i, first;
	int thumb = regs[16] >> 5 & 1;
	__asm__("mrc p15, 0, %0, c13, c0, 2" : "=r"(home));
	if (thumb) { first = *(u16 *)pc; first = first << 16 | *(u16 *)(pc + 2); i = neon_from_thumb(first); } else i = *(u32 *)pc;
	if (f[0] != 0x56465001 || !i || !neon_wants(i)) { signal(SIGILL, SIG_DFL); return; }
	for (int k = 0; k < 16; k++) d[k] = ((u64 *)(f + 2))[k], d[16 + k] = home[k];
	u32 r[16]; for (int k = 0; k < 16; k++) r[k] = regs[k]; r[15] = thumb ? (pc + 4) & ~3 : pc + 8;
	struct neon_regs s = { d, r, f + 2 + 64 };
	if (neon_exec(&s, i)) { signal(SIGILL, SIG_DFL); return; }
	for (int k = 0; k < 16; k++) ((u64 *)(f + 2))[k] = d[k], home[k] = d[16 + k];
	for (int k = 0; k < 15; k++) regs[k] = r[k];
	regs[15] = pc + 4; traps++;
	if (thumb) { u32 p = regs[16], it = (p >> 25 & 3) | (p >> 8 & 0xfc); if (it) { it = it & 7 ? (it & 0xe0) | (it << 1 & 0x1f) : 0; regs[16] = (p & ~0x0600fc00) | (it & 3) << 25 | (it & 0xfc) << 8; } }
}
extern char **environ;
int main(int n, char **a)
{
	int fd = open(a[1], O_RDONLY); Elf32_Ehdr h; Elf32_Phdr p[20]; unsigned lo = -1, hi = 0;
	pread(fd, &h, sizeof h, 0); pread(fd, p, h.e_phnum * sizeof *p, h.e_phoff);
	for (int i = 0; i < h.e_phnum; i++) if (p[i].p_type == PT_LOAD) { if (p[i].p_vaddr < lo) lo = p[i].p_vaddr & ~4095; if (p[i].p_vaddr + p[i].p_memsz > hi) hi = p[i].p_vaddr + p[i].p_memsz; }
	char *base = mmap((void *)0x40000000, hi - lo + 4096, 0, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	for (int i = 0; i < h.e_phnum; i++) if (p[i].p_type == PT_LOAD) {
		char *at = base + (p[i].p_vaddr & ~4095); unsigned skip = p[i].p_vaddr & 4095;
		mmap(at, (skip + p[i].p_memsz + 4095) & ~4095, 7, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		pread(fd, at + skip, p[i].p_filesz, p[i].p_offset);
	}
	close(fd);
	unsigned off = getenv("DEBUGGERD") ? strtoul(getenv("DEBUGGERD"), 0, 16) : 0;
	if (off) *(u16 *)(base + (off & ~1)) = 0x4770;	/* its handlers would take the place of ours */
	sigaction(SIGILL, &(struct sigaction){ .sa_sigaction = on_ill, .sa_flags = SA_SIGINFO | SA_NODEFER }, 0);
	void *slot = mmap(0, 65536, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	__asm__ volatile("mcr p15, 0, %0, c13, c0, 2" :: "r"(slot));
	unsigned *s = (unsigned *)((char *)mmap(0, 8 << 20, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) + (8 << 20) - 65536), *q = s;
	*q++ = n - 1; for (int i = 1; i < n; i++) *q++ = (unsigned)a[i]; *q++ = 0;
	for (char **e = environ; *e; e++) *q++ = (unsigned)*e; *q++ = 0;
	unsigned t[] = { AT_PHDR, (unsigned)base + h.e_phoff, AT_PHENT, 32, AT_PHNUM, h.e_phnum, AT_PAGESZ, 4096, AT_BASE, 0, AT_FLAGS, 0, AT_ENTRY, (unsigned)base + h.e_entry, AT_UID, 0, AT_EUID, 0, AT_GID, 0, AT_EGID, 0, AT_SECURE, 0,
		AT_HWCAP, getauxval(AT_HWCAP), AT_HWCAP2, getauxval(AT_HWCAP2), AT_CLKTCK, 100, AT_RANDOM, getauxval(AT_RANDOM), AT_EXECFN, (unsigned)a[1], AT_NULL, 0 };
	memcpy(q, t, sizeof t);
	__asm__ volatile("mov sp, %0; mov r0, #0; mov r1, #0; mov r2, #0; mov lr, #0; bx %1" :: "r"(s), "r"((unsigned)base + h.e_entry) : "r0", "r1", "r2", "lr");
	return 1;
}
