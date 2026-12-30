// The usual mistakes of a program with malloc, each in a process of its own: does somebody notice? For "android_memory.py mistakes".
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum { UNNOTICED = 41, HARMLESS, BLOCK = 40 };

static int same(void **all, int n) { for (int i = 0; i < n; i++) for (int k = 0; k < i; k++) if (all[i] == all[k]) return UNNOTICED; return HARMLESS; }
static int twice(void) { char *p = malloc(BLOCK); free(p); free(p); void *g[2] = { malloc(BLOCK), malloc(BLOCK) }; return same(g, 2); }
static int twice_later(void) { char *p = malloc(BLOCK), *q = malloc(BLOCK); void *g[6]; free(p); free(q); free(p); for (int i = 0; i < 6; i++) g[i] = malloc(BLOCK); return same(g, 6); }
static int twice_far(void) { void *g[600]; for (int i = 0; i < 600; i++) g[i] = malloc(BLOCK); for (int i = 0; i < 600; i++) free(g[i]); free(g[0]); for (int i = 0; i < 600; i++) g[i] = malloc(BLOCK); return same(g, 600); }
static int read_after(void) { char *p = malloc(BLOCK); strcpy(p, "secret"); free(p); return memcmp(p, "secret", 6) ? HARMLESS : UNNOTICED; }
static int read_beside_others(void) { char *p = malloc(BLOCK), *q = malloc(BLOCK); strcpy(p, "secret"); free(p); return q && !memcmp(p, "secret", 6) ? UNNOTICED : HARMLESS; }
static int inside(void) { char *p = malloc(BLOCK); free(p + 8); return malloc(BLOCK) == p + 8 ? UNNOTICED : HARMLESS; }
static int on_stack(void) { char b[64]; free(b + 16); return UNNOTICED; }

int main(void)
{
	static const struct { const char *name; int (*f)(void); } all[] = { { "free twice, two owners", twice }, { "free twice, another between, two owners", twice_later }, { "free twice, 599 others between, two owners", twice_far },
		{ "read after free, the only block of its page", read_after }, { "read after free, others in its page", read_beside_others }, { "free an address inside a block", inside }, { "free an address on the stack", on_stack } };
	for (int i = 0; i < 400; i++) free(malloc(BLOCK));	// malloc.c begins after 128
	for (unsigned int i = 0; i < sizeof all / sizeof *all; i++) {
		int pid = fork(), s;
		if (!pid) _exit(all[i].f());
		waitpid(pid, &s, 0);
		printf("%s: %s\n", all[i].name, s == HARMLESS << 8 ? "no harm" : s == UNNOTICED << 8 ? "NOBODY NOTICES" : "the program ends");
		fflush(stdout);
	}
	return 0;
}
