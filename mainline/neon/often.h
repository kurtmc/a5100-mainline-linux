/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The kinds of NEON instructions that Google's apps encrypt with: four of five that are left after neon_quick(). Everything but the registers is a constant for the compiler here, so of neon_data() only the few operations stay that do the work, as in
 * tools/neon_translate.py. None of them calculates with fractions, so nobody needs the VFP unit. Returns false for all other instructions: neon_exec() has to look at them.
 */
static bool neon_often(struct neon_regs *s, u32 i)
{
#define OFTEN(what, registers) case what: return !neon_data(s, (what) | (i & (registers)))
#define SAME(what) OFTEN(what, 0x004ff0af)
	switch (i & 0xffb00f50) {
	SAME(0xf2000110); SAME(0xf2000150);	/* VAND */
	SAME(0xf2200110); SAME(0xf2200150);	/* VORR, and with it VMOV */
	SAME(0xf3000110); SAME(0xf3000150);	/* VEOR */
	SAME(0xf2200840); SAME(0xf2300840);	/* VADD.I32, .I64 */
	SAME(0xf3200840); SAME(0xf3300840);	/* VSUB.I32, .I64 */
	SAME(0xf2a00800); SAME(0xf3a00800);	/* VMLAL.S32, .U32 */
	SAME(0xf2a00c00); SAME(0xf3a00c00);	/* VMULL.S32, .U32 */
	SAME(0xf3a00240); SAME(0xf3a00a40);	/* VMLAL.U32 and VMULL.U32 with a lane */
	case 0xf2b00040: case 0xf2b00440: case 0xf2b00840: case 0xf2b00c40: return !neon_data(s, 0xf2b00040 | (i & 0x004fffaf));	/* VEXT */
	case 0xf3b00900: {	/* VTBL with a table of two registers: AES without tables in memory */
		const u8 *table = (const u8 *)&s->d[(i >> 3 & 16) | (i >> 16 & 15)];
		u32 index[2], r[2] = { 0, 0 }, k, at;

		if (table == (const u8 *)&s->d[31]) return false;
		memcpy(index, &s->d[(i >> 1 & 16) | (i & 15)], 8);
		for (k = 0; k < 8; k++) if ((at = index[k / 4] >> k % 4 * 8 & 0xff) < 16) r[k / 4] |= (u32)table[at] << k % 4 * 8;
		memcpy(&s->d[(i >> 18 & 16) | (i >> 12 & 15)], r, 8);
		return true;
	}
	}
	if ((i & 0xfe800010) != 0xf2800010) return false;
	/* Shifts by a constant: lanes of 64 bits, of 32, and of 8 */
	switch (i & (i & 0x80 ? 0xff800fd0 : i & 0x200000 ? 0xffa00fd0 : 0xffb80fd0)) {
	OFTEN(0xf28000d0, 0x007ff02f); OFTEN(0xf38000d0, 0x007ff02f); OFTEN(0xf28005d0, 0x007ff02f);	/* VSHR.S64, .U64, VSHL.I64 */
	OFTEN(0xf3a00050, 0x005ff02f); OFTEN(0xf2a00550, 0x005ff02f); OFTEN(0xf3a00450, 0x005ff02f); OFTEN(0xf3a00550, 0x005ff02f);	/* VSHR.U32, VSHL.I32, VSRI.32, VSLI.32 */
	OFTEN(0xf3880050, 0x0047f02f);	/* VSHR.U8 */
	}
	return false;
#undef SAME
#undef OFTEN
}
