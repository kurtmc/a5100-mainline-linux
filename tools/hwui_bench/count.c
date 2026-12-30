// Instructions and cache misses for each block of code of a program, with caches like the camera's (32 KB for data, 32 KB for code, 512 KB for both): count.so,out=FILE,from=N[,cold=0]
// getppid() marks the beginning of a picture: the caches are emptied (other programs ran meanwhile), and counting begins with the Nth. FILE: "address instructions code_near code_far near far".
#include <glib.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <qemu-plugin.h>
QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
static GHashTable *blocks; static char *out; static int from = 21, marks, cold = 1, counting;
struct counts { uint64_t instructions, code_near, code_far, near, far; };
struct block { uint64_t key; uint32_t at, n, bytes; struct counts own, stubs; };
static struct block *owner; static struct counts *now; static uint32_t stubs_at;

enum { L1D_SETS = 256, L1D_WAYS = 4, L1I_SETS = 512, L1I_WAYS = 2, L2_SETS = 1024, L2_WAYS = 16 };
static uint32_t l1d[L1D_SETS][L1D_WAYS], l1i[L1I_SETS][L1I_WAYS], l2[L2_SETS][L2_WAYS]; static unsigned char next2[L2_SETS]; static uint32_t rnd = 1;
static int level2(uint32_t line, int look)
{
	uint32_t *s = l2[line % L2_SETS];
	for (int w = 0; w < L2_WAYS; w++) if (s[w] == line) return 1;
	s[next2[line % L2_SETS]++ % L2_WAYS] = line;
	if (look) level2(line ^ 1, 0);	/* PL310: the neighbour comes, too */
	return 0;
}
static int level1(uint32_t *s, int ways, uint32_t line) { for (int w = 0; w < ways; w++) if (s[w] == line) return 1; rnd = rnd * 1103515245 + 12345; s[(rnd >> 16) % ways] = line; return 0; }
static void on_run(unsigned v, void *p)
{
	struct block *b = p;
	if (b->at - stubs_at < 0x400000 && owner) now = &owner->stubs; else owner = b, now = &b->own;	/* translated NEON code counts for the function it is from */
	if (!counting) { if (marks < from - 1) return; }
	uint32_t c = counting;
	now->instructions += c * b->n;
	for (uint32_t l = b->at / 32; l <= (b->at + b->bytes - 1) / 32; l++) if (!level1(l1i[l % L1I_SETS], L1I_WAYS, l + 1)) { if (level2(l + 1, 1)) now->code_near += c; else now->code_far += c; }
}
static void on_memory(unsigned v, qemu_plugin_meminfo_t info, uint64_t at, void *p)
{
	if (marks < from - 1 || !now) return;
	uint32_t l = at / 32 + 1;
	if (!level1(l1d[(l - 1) % L1D_SETS], L1D_WAYS, l)) { if (level2(l, 1)) now->near += counting; else now->far += counting; }
}
static void on_block(struct qemu_plugin_tb *tb, void *p)
{
	uint64_t n = qemu_plugin_tb_n_insns(tb), key = qemu_plugin_tb_vaddr(tb) << 10 | n;
	struct block *b = g_hash_table_lookup(blocks, &key);
	if (!b) { b = g_new0(struct block, 1); b->key = key; b->at = qemu_plugin_tb_vaddr(tb); b->n = n; g_hash_table_insert(blocks, &b->key, b); }
	b->bytes = 0;
	for (unsigned i = 0; i < n; i++) { struct qemu_plugin_insn *q = qemu_plugin_tb_get_insn(tb, i); b->bytes += qemu_plugin_insn_size(q); qemu_plugin_register_vcpu_mem_cb(q, on_memory, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, NULL); }
	qemu_plugin_register_vcpu_tb_exec_cb(tb, on_run, QEMU_PLUGIN_CB_NO_REGS, b);
}
static void on_call(unsigned v, int64_t n, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h, void *p)
{
	if (n != 64) return;
	marks++; stubs_at = a; counting = marks >= from;
	if (cold) memset(l1d, 0, sizeof l1d), memset(l1i, 0, sizeof l1i), memset(l2, 0, sizeof l2);
}
static void at_end(void *p)
{
	FILE *f = fopen(out, "w"); GHashTableIter i; gpointer k, v;
	g_hash_table_iter_init(&i, blocks);
	while (g_hash_table_iter_next(&i, &k, &v)) { struct block *b = v; if (b->own.instructions) { fprintf(f, "%x", b->at); for (int i = 0; i < 10; i++) fprintf(f, " %" PRIu64, ((uint64_t *)&b->own)[i]); fprintf(f, "\n"); } }
	fclose(f);
}
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
	for (int i = 0; i < argc; i++) { if (!strncmp(argv[i], "out=", 4)) out = g_strdup(argv[i] + 4); if (!strncmp(argv[i], "from=", 5)) from = atoi(argv[i] + 5); if (!strncmp(argv[i], "cold=", 5)) cold = atoi(argv[i] + 5); }
	blocks = g_hash_table_new(g_int64_hash, g_int64_equal);
	qemu_plugin_register_vcpu_tb_trans_cb(id, on_block, NULL);
	qemu_plugin_register_vcpu_syscall_cb(id, on_call, NULL);
	qemu_plugin_register_atexit_cb(id, at_end, NULL);
	return 0;
}
