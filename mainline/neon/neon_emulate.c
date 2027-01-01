// SPDX-License-Identifier: GPL-2.0
/*
 * NEON, and the VFP registers d16 to d31, for processors that have only VFPv3-D16 or VFPv4-D16. Included by vfpmodule.c, which calls neon_emulate() for the
 * instructions that neon_emulates() names.
 *
 * The upper registers live in the memory of the program, where code that a translator put in place of NEON instructions can reach them, too: at exec every
 * program gets an area with NEON_SLOT bytes for each thread there can be, and the thread's TPIDRURW register points to its part.
 *
 * /sys/kernel/debug/neon/stats counts; with the parameter neon.profile=1, /sys/kernel/debug/neon/profile tells how often each instruction ran and in which file it is. Each one is a trap of its own then.
 */
#include <linux/debugfs.h>
#include <linux/hashtable.h>
#include <linux/idr.h>
#include <linux/mman.h>
#include <linux/mm.h>
#include <linux/moduleparam.h>
#include <linux/percpu.h>
#include <linux/recorder.h>
#include <linux/seq_file.h>
#include <linux/file.h>
#include <asm/opcodes.h>
#include <asm/tls.h>

#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "neon."

static bool neon_emulating __ro_after_init;
static bool neon_profile;
module_param_named(profile, neon_profile, bool, 0644);
static bool neon_short = true;
module_param_named(quick, neon_short, bool, 0644);	/* neon.quick=0: to compare */

#define NEON_SLOT 128
#define NEON_SLOTS 16384
static DEFINE_IDA(neon_slots);

/* Between the saved state, where the emulation and signals want them, and their home. */
static bool neon_has_home(void) { return neon_emulating && current->mm && current->mm->context.neon && get_tpuser(); }
static void neon_upper_load(struct vfp_hard_struct *v)
{
	if (neon_has_home() && copy_from_user(&v->fpregs[16], (void __user *)get_tpuser(), NEON_SLOT)) memset(&v->fpregs[16], 0, NEON_SLOT);
}
static void neon_upper_store(struct vfp_hard_struct *v)
{
	if (neon_has_home() && copy_to_user((void __user *)get_tpuser(), &v->fpregs[16], NEON_SLOT)) pr_warn_ratelimited("neon: %s lost d16 to d31\n", current->comm);
}
static unsigned long neon_home(struct task_struct *p, struct mm_struct *mm)
{
	int slot = p->thread.neon_slot;

	if (!slot) slot = ida_alloc_range(&neon_slots, 1, NEON_SLOTS - 1, GFP_ATOMIC);
	p->thread.neon_slot = slot > 0 ? slot : 0;
	return slot > 0 && mm && mm->context.neon ? mm->context.neon + slot * NEON_SLOT : 0;
}
static void neon_thread_notify(struct thread_info *thread, unsigned long cmd)
{
	struct task_struct *p = container_of(thread, struct task_struct, thread_info);

	if (!neon_emulating) return;
	if (cmd == THREAD_NOTIFY_COPY) {	/* the number in the copy is still its parent's */
		p->thread.neon_slot = 0;
		thread->tp_value[1] = neon_home(p, current->mm);
	} else if (cmd == THREAD_NOTIFY_EXIT && p->thread.neon_slot) {
		ida_free(&neon_slots, p->thread.neon_slot);
		p->thread.neon_slot = 0;
	}
}
void neon_setup_mm(void);
void neon_setup_mm(void)
{
	unsigned long at;

	if (!neon_emulating) return;
	at = vm_mmap(NULL, 0, NEON_SLOTS * NEON_SLOT, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, 0);
	current->mm->context.neon = IS_ERR_VALUE(at) ? 0 : at;
	set_tpuser(neon_home(current, current->mm));
}

struct neon_counts { unsigned long traps, instructions, unknown, divides, quick, known; };
static DEFINE_PER_CPU(struct neon_counts, neon_counts);

/* VFP instructions of our own, on d0 to d2 while the unit belongs to nobody. */
#define NF_OP(text, out, ...) ({ u32 out; asm volatile(".fpu vfpv4\n" text : "=r" (out) : __VA_ARGS__ : "cc"); out; })
#define nf_two(op, a, b) NF_OP("vmov s0, %1\nvmov s1, %2\n" op ".f32 s0, s0, s1\nvmov %0, s0", o, "r" ((u32)(a)), "r" ((u32)(b)))
#define nf_add(a, b) nf_two("vadd", a, b)
#define nf_sub(a, b) nf_two("vsub", a, b)
#define nf_mul(a, b) nf_two("vmul", a, b)
#define nf_fma(d, a, b) NF_OP("vmov s0, %1\nvmov s1, %2\nvmov s2, %3\nvfma.f32 s0, s1, s2\nvmov %0, s0", o, "r" ((u32)(d)), "r" ((u32)(a)), "r" ((u32)(b)))
#define nf_compare(cond, a, b) NF_OP("vmov s0, %1\nvmov s1, %2\nvcmp.f32 s0, s1\nvmrs APSR_nzcv, fpscr\nmov %0, #0\nit " cond "\nmov" cond " %0, #1", o, "r" ((u32)(a)), "r" ((u32)(b)))
#define nf_lt(a, b) nf_compare("mi", a, b)
#define nf_le(a, b) nf_compare("ls", a, b)
#define nf_eq(a, b) nf_compare("eq", a, b)
static u32 nf_from_int(u32 a, int sign, int fraction)
{
	a = sign ? NF_OP("vmov s0, %1\nvcvt.f32.s32 s0, s0\nvmov %0, s0", o, "r" (a)) : NF_OP("vmov s0, %1\nvcvt.f32.u32 s0, s0\nvmov %0, s0", o, "r" (a));
	return fraction ? nf_mul(a, (u32)(127 - fraction) << 23) : a;
}
static u32 nf_to_int(u32 a, int sign, int fraction)
{
	if (fraction) a = nf_mul(a, (u32)(127 + fraction) << 23);
	return sign ? NF_OP("vmov s0, %1\nvcvt.s32.f32 s0, s0\nvmov %0, s0", o, "r" (a)) : NF_OP("vmov s0, %1\nvcvt.u32.f32 s0, s0\nvmov %0, s0", o, "r" (a));
}

static int neon_read(u32 at, int size, u64 *x)
{
	u8 b; u16 h; u32 w, w2;

	switch (size) {
	case 1: if (get_user(b, (u8 __user *)at)) return 1; *x = b; return 0;
	case 2: if (get_user(h, (u16 __user *)at)) return 1; *x = h; return 0;
	case 4: if (get_user(w, (u32 __user *)at)) return 1; *x = w; return 0;
	default: if (get_user(w, (u32 __user *)at) || get_user(w2, (u32 __user *)(at + 4))) return 1; *x = (u64)w2 << 32 | w; return 0;
	}
}
static int neon_write(u32 at, int size, u64 x)
{
	switch (size) {
	case 1: return put_user((u8)x, (u8 __user *)at);
	case 2: return put_user((u16)x, (u16 __user *)at);
	case 4: return put_user((u32)x, (u32 __user *)at);
	default: return put_user((u32)x, (u32 __user *)at) || put_user((u32)(x >> 32), (u32 __user *)(at + 4));
	}
}
/* While the VFP unit is ours, nobody's registers are in it. */
static void neon_unit_take(u32 fpscr)
{
	vfp_state_hold();
	vfp_current_hw_state[smp_processor_id()] = NULL;
	fmxr(FPEXC, (fmrx(FPEXC) & ~FPEXC_EX) | FPEXC_EN);
	fmxr(FPSCR, fpscr);
}
static void neon_unit_give(void)
{
	fmxr(FPEXC, fmrx(FPEXC) & ~FPEXC_EN);
	vfp_state_release();
}

#define NEON_READ(at, size, x) neon_read(at, size, x)
#define NEON_WRITE(at, size, x) neon_write(at, size, x)
#define NEON_VFP(b, text, s) do { \
	neon_unit_take(*(s)->qc); \
	asm volatile(".fpu vfpv4\nvldmia %0, {d0-d2}\n" text "\nvstmia %0, {d0}" : : "r" (b) : "cc", "memory"); \
	*(s)->qc = fmrx(FPSCR); \
	neon_unit_give(); \
} while (0)
#include "neon.h"
#include "often.h"

static bool neon_emulates(struct pt_regs *regs, u32 insn)
{
	return neon_emulating && neon_wants(thumb_mode(regs) ? neon_from_thumb(insn) : insn);
}

/* Which code the instructions are in, by offset in the file. */
struct neon_page { struct hlist_node node; struct file *file; unsigned long at, count, traps; u32 insn; bool thumb; };
static DEFINE_HASHTABLE(neon_pages, 14);
static DEFINE_SPINLOCK(neon_pages_lock);
static void neon_note(struct pt_regs *regs, u32 insn, unsigned long count)
{
	struct vm_area_struct *vma;
	struct file *file = NULL;
	struct neon_page *p, *new = NULL;
	unsigned long pc = regs->ARM_pc, at = pc, key;

	mmap_read_lock(current->mm);
	vma = find_vma(current->mm, pc);
	if (vma && vma->vm_file) { file = get_file(vma->vm_file); at = pc - vma->vm_start + (vma->vm_pgoff << PAGE_SHIFT); }
	mmap_read_unlock(current->mm);
	key = (file ? (unsigned long)file_inode(file) : 0) ^ at * 0x9e3779b1;
	new = kmalloc_obj(*new);
	spin_lock(&neon_pages_lock);
	hash_for_each_possible(neon_pages, p, node, key)
		if (p->at == at && (p->file ? file_inode(p->file) : NULL) == (file ? file_inode(file) : NULL)) { p->count += count; p->traps++; goto found; }
	if (new) { *new = (struct neon_page){ .file = file, .at = at, .count = count, .traps = 1, .insn = insn, .thumb = thumb_mode(regs) }; hash_add(neon_pages, &new->node, key); new = NULL; file = NULL; }
found:
	spin_unlock(&neon_pages_lock);
	kfree(new);
	if (file) fput(file);
}

#include "known.h"

static int neon_condition(struct pt_regs *regs, u32 i)
{
	if (thumb_mode(regs)) return !(regs->ARM_cpsr & PSR_IT_MASK) || arm_check_condition((regs->ARM_cpsr >> 12 & 15) << 28, regs->ARM_cpsr) != ARM_OPCODE_CONDTEST_FAIL;
	return i >> 28 == 0xf || arm_check_condition(i, regs->ARM_cpsr) == ARM_OPCODE_CONDTEST_PASS;
}

static int neon_emulate(struct pt_regs *regs, u32 insn)
{
	struct thread_info *ti = current_thread_info();
	struct vfp_hard_struct *v = &ti->vfpstate.hard;
	bool thumb = thumb_mode(regs), many = !thumb || !(regs->ARM_cpsr & PSR_IT_MASK);
	unsigned long count = 0, start = regs->ARM_pc;
	u32 i = thumb ? neon_from_thumb(insn) : insn, first = insn;
	int rc = 0;

	if (neon_known(regs, insn)) return 0;
	recorder_trap(start);
	vfp_sync_hwstate(ti);
	vfp_flush_hwstate(ti);
	neon_upper_load(v);
	for (;;) {
		if (neon_condition(regs, i)) {
			struct neon_regs s = { v->fpregs, (u32 *)regs->uregs, &v->fpscr };
			unsigned long pc = regs->ARM_pc;

			if (neon_often(&s, i)) {
				rc = 0;
			} else if ((i & 0xff000000) == 0xf4000000) {
				rc = neon_memory(&s, i);
			} else if ((i & 0x0f000f10) == 0x0e000b10) {
				rc = neon_transfer(&s, i);
			} else if ((i & 0xfe000000) == 0xf2000000) {
				neon_unit_take(FPSCR_DEFAULT_NAN | FPSCR_FLUSHTOZERO);
				rc = neon_data(&s, i);
				neon_unit_give();
			} else {
				regs->ARM_pc += thumb ? 4 : 8;	/* what a load sees */
				if (thumb) regs->ARM_pc &= ~3;
				rc = neon_vfp(&s, i);
				regs->ARM_pc = pc;
			}
			if (rc) break;
		}
		regs->ARM_pc += 4;
		if (thumb) regs->ARM_cpsr = it_advance(regs->ARM_cpsr);
		if (++count == 64 || !many || neon_profile) break;
		if (thumb) {
			u16 high, low;

			if (get_user(high, (u16 __user *)regs->ARM_pc) || !is_wide_instruction(high) || get_user(low, (u16 __user *)regs->ARM_pc + 1)) break;
			i = neon_from_thumb(insn = __opcode_thumb32_compose(high, low));
		} else if (get_user(insn, (u32 __user *)regs->ARM_pc)) {
			break;
		} else {
			i = insn;
		}
		if (!neon_wants(i)) break;
	}
	neon_upper_store(v);
	/* Put the registers back now. Otherwise the next VFP instruction would trap for them. */
	vfp_state_hold();
	fmxr(FPEXC, (fmrx(FPEXC) & ~FPEXC_EX) | FPEXC_EN);
	v->fpexc = (v->fpexc & ~FPEXC_EX) | FPEXC_EN;
	vfp_load_state(&ti->vfpstate);
	vfp_current_hw_state[ti->cpu] = &ti->vfpstate;
#ifdef CONFIG_SMP
	v->cpu = ti->cpu;
#endif
	this_cpu_inc(neon_counts.traps); this_cpu_add(neon_counts.instructions, count);
	vfp_state_release();
	recorder_trap(0);
	if (neon_profile && count) { unsigned long now = regs->ARM_pc; regs->ARM_pc = start; neon_note(regs, first, count); regs->ARM_pc = now; }
	if (rc == NEON_FAULT) {
		arm_notify_die("NEON emulation", regs, SIGSEGV, SEGV_MAPERR, (void __user *)regs->uregs[i >> 16 & 15], 0, 0);
		return 0;
	}
	if (rc == NEON_UNKNOWN) {
		this_cpu_inc(neon_counts.unknown);
		if (count) return 0;
		pr_warn_ratelimited("neon: %s (%d): unknown instruction %08x at %08lx\n", current->comm, task_pid_nr(current), insn, regs->ARM_pc);
		return -ENOEXEC;
	}
	return 0;
}

/*
 * 94 of 100 traps on the camera are a double that Android's compiled code moves through d16 to d31: vldr, vstr, and vmov from or to two registers. Those have
 * their home in the program's memory, so nobody needs the VFP unit for them. do_undefinstr() asks here first. False: neon_emulate() has to look at it.
 */
bool neon_quick(struct pt_regs *regs, u32 insn);
bool neon_quick(struct pt_regs *regs, u32 insn)
{
	unsigned long home = get_tpuser(), count = 0;
	bool thumb = thumb_mode(regs);
	unsigned int flags;

	if (!neon_emulating || !neon_short || neon_profile || !home || !current->mm->context.neon || !access_ok((void __user *)home, NEON_SLOT) || (thumb && regs->ARM_cpsr & PSR_IT_MASK)) return false;
	recorder_trap(regs->ARM_pc);
	flags = uaccess_save_and_enable();
	for (;;) {
		unsigned long pc = regs->ARM_pc, d, at;
		u32 low = 0, high = 0, next = 0;
		int bad = 0;

		if ((insn & 0xff600f00) == 0xed400b00) {
			int rn = insn >> 16 & 15;

			at = rn < 15 ? regs->uregs[rn] : thumb ? (pc + 4) & ~3 : pc + 8;
			at += insn & BIT(23) ? (insn & 255) * 4 : -(insn & 255) * 4;
			if (!access_ok((void __user *)at, 8)) break;
			d = home + (insn >> 12 & 15) * 8;
			if (insn & BIT(20)) swap(at, d);	/* from d to at */
			__get_user_asm_word(low, d, bad, TUSER());
			__get_user_asm_word(high, d + 4, bad, TUSER());
			if (bad) break;
			__put_user_asm_word(low, at, bad, TUSER());
			__put_user_asm_word(high, at + 4, bad, TUSER());
		} else if ((insn & 0xffe00ff0) == 0xec400b30 && (insn & 0xf000) != 0xf000 && (insn & 0xf0000) != 0xf0000) {
			unsigned long *r = &regs->uregs[insn >> 12 & 15], *r2 = &regs->uregs[insn >> 16 & 15];

			d = home + (insn & 15) * 8;
			if (insn & BIT(20)) {
				__get_user_asm_word(low, d, bad, TUSER());
				__get_user_asm_word(high, d + 4, bad, TUSER());
				if (bad) break;
				*r = low; *r2 = high;
			} else {
				__put_user_asm_word(*r, d, bad, TUSER());
				__put_user_asm_word(*r2, d + 4, bad, TUSER());
			}
		} else {
			break;
		}
		if (bad) break;	/* neon_emulate() does it again and tells the program */
		regs->ARM_pc = pc += 4;
		if (++count == 64 || !access_ok((void __user *)pc, 4)) break;
		/* One trap in three has another one of these behind it. */
		if (thumb) {
			__get_user_asm_half(low, pc, bad, TUSER());
			if (bad || (low & 0xfe00) != 0xec00) break;
			__get_user_asm_half(next, pc + 2, bad, TUSER());
			insn = low << 16 | next;
		} else {
			__get_user_asm_word(insn, pc, bad, TUSER());
		}
		if (bad) break;
	}
	uaccess_restore(flags);
	recorder_trap(0);
	if (!count) return false;
	this_cpu_inc(neon_counts.traps); this_cpu_inc(neon_counts.quick); this_cpu_add(neon_counts.instructions, count);
	return true;
}

/* The divide instructions, which the Cortex-A5 does not have either. */
static int neon_divide(struct pt_regs *regs, unsigned int i)
{
	bool thumb = thumb_mode(regs), u = thumb ? i >> 21 & 1 : i >> 21 & 1;
	int rn = thumb ? i >> 16 & 15 : i & 15, rm = thumb ? i & 15 : i >> 8 & 15, rd = thumb ? i >> 8 & 15 : i >> 16 & 15;

	if (thumb ? neon_condition(regs, 0xffffffff) : neon_condition(regs, i)) {
		u32 a = regs->uregs[rn], b = regs->uregs[rm];

		regs->uregs[rd] = !b ? 0 : u ? a / b : a == 0x80000000 && b == 0xffffffff ? a : (u32)((s32)a / (s32)b);
	}
	regs->ARM_pc += 4;
	if (thumb) regs->ARM_cpsr = it_advance(regs->ARM_cpsr);
	this_cpu_inc(neon_counts.divides);
	return 0;
}
static struct undef_hook neon_divide_hook[] = {
	{ .instr_mask = 0x0fd0f0f0, .instr_val = 0x0710f010, .cpsr_mask = MODE_MASK | PSR_T_BIT, .cpsr_val = USR_MODE, .fn = neon_divide },
	{ .instr_mask = 0xffd0f0f0, .instr_val = 0xfb90f0f0, .cpsr_mask = MODE_MASK | PSR_T_BIT, .cpsr_val = USR_MODE | PSR_T_BIT, .fn = neon_divide },
};

static int neon_stats_show(struct seq_file *m, void *unused)
{
	struct neon_counts sum = {};
	int cpu;

	for_each_possible_cpu(cpu) {
		struct neon_counts *c = per_cpu_ptr(&neon_counts, cpu);

		sum.traps += c->traps; sum.instructions += c->instructions; sum.unknown += c->unknown; sum.divides += c->divides; sum.quick += c->quick; sum.known += c->known;
	}
	seq_printf(m, "traps %lu instructions %lu unknown %lu divides %lu quick %lu known %lu\n", sum.traps, sum.instructions, sum.unknown, sum.divides, sum.quick, sum.known);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(neon_stats);
static int neon_profile_show(struct seq_file *m, void *unused)
{
	struct neon_page *p;
	int bucket;

	hash_for_each(neon_pages, bucket, p, node) {
		seq_printf(m, "%lu %lu %lx %c %08x ", p->count, p->traps, p->at, p->thumb ? 't' : 'a', p->insn);
		if (p->file) seq_file_path(m, p->file, "\n"); else seq_puts(m, "-");
		seq_putc(m, '\n');
	}
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(neon_profile);
static int __init neon_debugfs(void)
{
	struct dentry *dir;

	if (!neon_emulating) return 0;
	dir = debugfs_create_dir("neon", NULL);
	debugfs_create_file("stats", 0444, dir, NULL, &neon_stats_fops);
	debugfs_create_file("profile", 0444, dir, NULL, &neon_profile_fops);
	return 0;
}
late_initcall(neon_debugfs);
