/*
 * How many instructions does the emulated machine execute? A plugin for QEMU, because the time that something takes in the emulator says nothing about the camera, but the number of instructions does.
 * Build:  gcc -O2 -shared -fPIC -I/usr/include/glib-2.0 -I/usr/lib/glib-2.0/include tools/instructions.c -o build/instructions.so
 * Start:  QEMU="-plugin $PWD/build/instructions.so,out=FILE" tools/android_card.sh try ...
 * FILE always has the sum over all processors, renewed 20 times a second.
 */
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
static qemu_plugin_u64 count;
static int out;

static void block(struct qemu_plugin_tb *tb, void *more)
{
	qemu_plugin_register_vcpu_tb_exec_inline_per_vcpu(tb, QEMU_PLUGIN_INLINE_ADD_U64, count, qemu_plugin_tb_n_insns(tb));
}

static void *tell(void *none)
{
	char s[32];

	for (;; usleep(50000)) pwrite(out, s, sprintf(s, "%20llu\n", (unsigned long long)qemu_plugin_u64_sum(count)), 0);
	return none;
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int n, char **words)
{
	pthread_t t;

	if (n != 1 || strncmp(words[0], "out=", 4) || (out = open(words[0] + 4, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) return -1;
	count = qemu_plugin_scoreboard_u64(qemu_plugin_scoreboard_new(sizeof(uint64_t)));
	qemu_plugin_register_vcpu_tb_trans_cb(id, block, NULL);
	return pthread_create(&t, NULL, tell, NULL);
}
