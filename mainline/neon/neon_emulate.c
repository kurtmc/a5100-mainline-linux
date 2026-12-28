// SPDX-License-Identifier: GPL-2.0
/*
 * NEON, and the VFP registers d16 to d31, for processors that have only VFPv3-D16 or VFPv4-D16. Included by vfpmodule.c, which calls neon_emulate() for the
 * instructions that neon_emulates() names. The upper registers live in the thread's saved state, which has room for them on every processor.
 *
 * /sys/kernel/debug/neon/stats counts; with the parameter neon.profile=1, /sys/kernel/debug/neon/profile tells which files and pages of code the instructions are in.
 */
#include <linux/debugfs.h>
#include <linux/hashtable.h>
#include <linux/mm.h>
#include <linux/moduleparam.h>
#include <linux/percpu.h>
#include <linux/seq_file.h>
#include <linux/file.h>
#include <asm/opcodes.h>

#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "neon."

static bool neon_emulating __ro_after_init;
static bool neon_profile;
module_param_named(profile, neon_profile, bool, 0644);

struct neon_counts { unsigned long traps, instructions, unknown, divides; };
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
#define NEON_READ(at, size, x) neon_read(at, size, x)
#define NEON_WRITE(at, size, x) neon_write(at, size, x)
#include "neon.h"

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

#define VFP_OP(text) asm volatile(".fpu vfpv4\nvldmia %0, {d0-d2}\n" text "\nvstmia %0, {d0}" : : "r" (b) : "cc", "memory")
/* The VFP instructions with double precision registers, i in the ARM encoding. */
static int neon_vfp(struct pt_regs *regs, struct vfp_hard_struct *v, u32 i)
{
	int vd = (i >> 18 & 16) | (i >> 12 & 15), vn = (i >> 3 & 16) | (i >> 16 & 15), vm = (i >> 1 & 16) | (i & 15), rt = i >> 12 & 15, rn = i >> 16 & 15, k, op;
	u32 *single = (u32 *)v->fpregs, at, *flags = &v->fpscr;
	u64 *d = v->fpregs, b[3];

	if ((i & 0x0fe00fd0) == 0x0c400b10) {	/* two core registers and a doubleword */
		if (i >> 20 & 1) { regs->uregs[rt] = (u32)d[vm]; regs->uregs[rn] = d[vm] >> 32; }
		else d[vm] = (u64)regs->uregs[rn] << 32 | (u32)regs->uregs[rt];
		return 0;
	}
	if ((i & 0x0e000f00) == 0x0c000b00) {	/* load and store, one or several */
		int count = (i & 0xff) / 2, load = i >> 20 & 1, p = i >> 24 & 1, up = i >> 23 & 1, w = i >> 21 & 1;
		u32 base = regs->uregs[rn];

		if (rn == 15) base = thumb_mode(regs) ? (base + 4) & ~3 : base + 8;
		if (p && !w) { at = up ? base + (i & 0xff) * 4 : base - (i & 0xff) * 4; count = 1; }
		else if (p == up) return NEON_UNKNOWN;
		else at = up ? base : base - (i & 0xff) * 4;
		if (vd + count > 32 || !count) return NEON_UNKNOWN;
		for (k = 0; k < count; k++, at += 8)
			if (load ? neon_read(at, 8, &d[vd + k]) : neon_write(at, 8, d[vd + k])) return NEON_FAULT;
		if (w) regs->uregs[rn] = up ? base + (i & 0xff) * 4 : base - (i & 0xff) * 4;
		return 0;
	}
	if ((i & 0x0f000e10) != 0x0e000a00) return NEON_UNKNOWN;
	op = i >> 20 & 0xb;
	if (!(i >> 8 & 1)) {	/* only the conversion from single precision has a doubleword */
		if ((i & 0x0fbf0ed0) != 0x0eb70ac0) return NEON_UNKNOWN;
		b[0] = b[1] = 0; b[2] = single[(i & 15) << 1 | (i >> 5 & 1)];
		neon_unit_take(*flags); VFP_OP("vcvt.f64.f32 d0, s4"); d[vd] = b[0];
		goto out;
	}
	if (op == 0xb && !(i >> 6 & 1)) {	/* a constant */
		u32 c = (i >> 12 & 0xf0) | (i & 15);

		d[vd] = (u64)((c & 0x80) << 24 | (c & 0x40 ? 0x3fc00000 : 0x40000000) | (c & 0x3f) << 16) << 32;
		return 0;
	}
	b[0] = d[vd]; b[1] = d[vn]; b[2] = d[vm];
	if (op == 0xb) {
		int what = i >> 16 & 15, more = i >> 7 & 1, s = (i >> 12 & 15) << 1 | (i >> 22 & 1);

		if (what == 0) { d[vd] = more ? b[2] & ~(1ull << 63) : b[2]; return 0; }
		if (what == 1 && !more) { d[vd] = b[2] ^ 1ull << 63; return 0; }
		if (what == 8) b[2] = single[(i & 15) << 1 | (i >> 5 & 1)];
		neon_unit_take(*flags);
		switch (what << 1 | more) {
		case 3: VFP_OP("vsqrt.f64 d0, d2"); d[vd] = b[0]; break;
		case 8: VFP_OP("vcmp.f64 d0, d2"); break;
		case 9: VFP_OP("vcmpe.f64 d0, d2"); break;
		case 10: VFP_OP("vcmp.f64 d0, #0.0"); break;
		case 11: VFP_OP("vcmpe.f64 d0, #0.0"); break;
		case 15: VFP_OP("vcvt.f32.f64 s0, d2"); single[s] = b[0]; break;
		case 16: VFP_OP("vcvt.f64.u32 d0, s4"); d[vd] = b[0]; break;
		case 17: VFP_OP("vcvt.f64.s32 d0, s4"); d[vd] = b[0]; break;
		case 24: VFP_OP("vcvtr.u32.f64 s0, d2"); single[s] = b[0]; break;
		case 25: VFP_OP("vcvt.u32.f64 s0, d2"); single[s] = b[0]; break;
		case 26: VFP_OP("vcvtr.s32.f64 s0, d2"); single[s] = b[0]; break;
		case 27: VFP_OP("vcvt.s32.f64 s0, d2"); single[s] = b[0]; break;
		default: neon_unit_give(); return NEON_UNKNOWN;
		}
		goto out;
	}
	neon_unit_take(*flags);
	switch (op << 1 | (i >> 6 & 1)) {
	case 0x00: VFP_OP("vmla.f64 d0, d1, d2"); break;
	case 0x01: VFP_OP("vmls.f64 d0, d1, d2"); break;
	case 0x02: VFP_OP("vnmls.f64 d0, d1, d2"); break;
	case 0x03: VFP_OP("vnmla.f64 d0, d1, d2"); break;
	case 0x04: VFP_OP("vmul.f64 d0, d1, d2"); break;
	case 0x05: VFP_OP("vnmul.f64 d0, d1, d2"); break;
	case 0x06: VFP_OP("vadd.f64 d0, d1, d2"); break;
	case 0x07: VFP_OP("vsub.f64 d0, d1, d2"); break;
	case 0x10: VFP_OP("vdiv.f64 d0, d1, d2"); break;
	case 0x12: VFP_OP("vfnms.f64 d0, d1, d2"); break;
	case 0x13: VFP_OP("vfnma.f64 d0, d1, d2"); break;
	case 0x14: VFP_OP("vfma.f64 d0, d1, d2"); break;
	case 0x15: VFP_OP("vfms.f64 d0, d1, d2"); break;
	default: neon_unit_give(); return NEON_UNKNOWN;
	}
	d[vd] = b[0];
out:
	*flags = fmrx(FPSCR);
	neon_unit_give();
	return 0;
}

/* Does this instruction, in the ARM encoding, need emulation? */
static bool neon_wants(u32 i)
{
	if ((i & 0xfe000000) == 0xf2000000 || (i & 0xff100000) == 0xf4000000) return true;
	if (i >> 28 == 0xf) return false;
	if ((i & 0x0f000f10) == 0x0e000b10) return (i & 0x00c00060) || (i & 0x80);	/* not a 32-bit lane, or an upper register */
	if ((i & 0x0fe00fd0) == 0x0c400b10) return i & 0x20;
	if ((i & 0x0e000f00) == 0x0c000b00) return (i & 0x00400000) || ((i & 0x01200000) != 0x01000000 && (i >> 12 & 15) + (i & 0xff) / 2 > 16);
	if ((i & 0x0f000f10) == 0x0e000b00) return (i & 0x00400020) || ((i & 0x80) && (i & 0x00b00000) != 0x00b00000);
	return (i & 0x0fff0ed0) == 0x0ef70ac0;
}
static bool neon_emulates(struct pt_regs *regs, u32 insn)
{
	return neon_emulating && neon_wants(thumb_mode(regs) ? neon_from_thumb(insn) : insn);
}

/* Which code the instructions are in, by page. */
struct neon_page { struct hlist_node node; struct file *file; unsigned long page, count, traps; u32 insn; };
static DEFINE_HASHTABLE(neon_pages, 12);
static DEFINE_SPINLOCK(neon_pages_lock);
static void neon_note(struct pt_regs *regs, u32 insn, unsigned long count)
{
	struct vm_area_struct *vma;
	struct file *file = NULL;
	struct neon_page *p, *new = NULL;
	unsigned long pc = regs->ARM_pc, page = pc >> PAGE_SHIFT, key;

	mmap_read_lock(current->mm);
	vma = find_vma(current->mm, pc);
	if (vma && vma->vm_file) { file = get_file(vma->vm_file); page = ((pc - vma->vm_start) >> PAGE_SHIFT) + vma->vm_pgoff; }
	mmap_read_unlock(current->mm);
	key = (file ? (unsigned long)file_inode(file) : 0) ^ page * 0x9e3779b1;
	new = kmalloc_obj(*new);
	spin_lock(&neon_pages_lock);
	hash_for_each_possible(neon_pages, p, node, key)
		if (p->page == page && (p->file ? file_inode(p->file) : NULL) == (file ? file_inode(file) : NULL)) { p->count += count; p->traps++; goto found; }
	if (new) { *new = (struct neon_page){ .file = file, .page = page, .count = count, .traps = 1, .insn = insn }; hash_add(neon_pages, &new->node, key); new = NULL; file = NULL; }
found:
	spin_unlock(&neon_pages_lock);
	kfree(new);
	if (file) fput(file);
}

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

	vfp_sync_hwstate(ti);
	vfp_flush_hwstate(ti);
	for (;;) {
		if (neon_condition(regs, i)) {
			struct neon_regs s = { v->fpregs, (u32 *)regs->uregs, &v->fpscr };

			if ((i & 0xff000000) == 0xf4000000) {
				rc = neon_memory(&s, i);
			} else if ((i & 0x0f000f10) == 0x0e000b10) {
				rc = neon_transfer(&s, i);
			} else if ((i & 0xfe000000) == 0xf2000000) {
				neon_unit_take(FPSCR_DEFAULT_NAN | FPSCR_FLUSHTOZERO);
				rc = neon_data(&s, i);
				neon_unit_give();
			} else {
				rc = neon_vfp(regs, v, i);
			}
			if (rc) break;
		}
		regs->ARM_pc += 4;
		if (thumb) regs->ARM_cpsr = it_advance(regs->ARM_cpsr);
		if (++count == 64 || !many) break;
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

		sum.traps += c->traps; sum.instructions += c->instructions; sum.unknown += c->unknown; sum.divides += c->divides;
	}
	seq_printf(m, "traps %lu instructions %lu unknown %lu divides %lu\n", sum.traps, sum.instructions, sum.unknown, sum.divides);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(neon_stats);
static int neon_profile_show(struct seq_file *m, void *unused)
{
	struct neon_page *p;
	int bucket;

	hash_for_each(neon_pages, bucket, p, node) {
		seq_printf(m, "%lu %lu %lx %08x ", p->count, p->traps, p->page, p->insn);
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
