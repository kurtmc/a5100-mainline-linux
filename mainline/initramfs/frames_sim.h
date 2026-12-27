/* A pretend front end for testing frames.c on a PC: event 12 every 20 ms; a request makes event 8 follow and moves the line counter. Any write that is not in Sony's traces ends the test. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned int t, reg_a[8192], reg_v[8192], pend12, pend8, next12 = 5000, next8, asked_bank, loads, bad_chain;
static unsigned int *reg(unsigned int a) { for (int i = 0; i < 8192; i++) { if (reg_a[i] == a) return &reg_v[i]; if (!reg_a[i]) { reg_a[i] = a; return &reg_v[i]; } } abort(); }
static unsigned int now_us(void) { t += 3; if (t >= next12) { pend12 = 1; next12 += 20000; *reg(0xf3c30004) |= 0x60; *reg(0xf3c30038) = *reg(0xf3c30034) = 2 * t; } if (next8 && t >= next8) { pend8 = 1; next8 = 0; *reg(0xf3000040) += 1; *reg(0xf3000048) |= 0xc000000; } return t; }
static unsigned int chain_word(unsigned int a)
{
	static const unsigned int to[2][4] = { { 0xfc09a400, 0xfc010100, 0xfc010140, 0xfc010490 }, { 0xfc09a400, 0xfc010f00, 0xfc010f40, 0xfc011290 } }, size[4] = { 0x4ff, 0x3f, 0x34f, 0xa6f };
	int b = a >= 0x9391b1e0; unsigned int o = a - (b ? 0x9391b1e0 : 0x9391b100), i = o / 32, base = a - o % 32;
	switch (o % 32) { case 0: return size[i]; case 4: return i ? 0x9391c000 : 0x937aec00; case 8: return bad_chain ? 0x80000000 : to[b][i]; case 20: return i < 3 ? (base + 32) | 1 : 0; }
	return 0x30700;
}
static unsigned int rd(unsigned int a)
{
	if (a == 0xf2a300b0) return getenv("NOCLOCK") ? 0 : 0xf7ffffee;
	if (a == 0xf2a30020) return 0x0107030e;
	bad_chain = !!getenv("BADCHAIN");
	if (a >= 0x9391b100 && a < 0x9391b260) return chain_word(a);
	if (a >> 28 == 9) return a;
	if (a == 0xfc01ff00) return pend8 ? 8 : pend12 ? 12 : 31;
	if (a == 0xfc080110) return pend12;
	if (a == 0xfc01f018) return pend8 ? 0x4000000 : 0;
	return *reg(a);
}
static void wr(unsigned int a, unsigned int v)
{
	static int cleared; static unsigned int turn;
	int bank = a >= 0xfc010100 && a < 0xfc010f00 ? 0 : a >= 0xfc010f00 && a < 0xfc011d00 ? 1 : a >= 0xfc09a400 && a < 0xfc09a900 ? 2 : -1;

	if (a == 0xfc080110 && v == 1) { pend12 = 0; cleared = 1; }
	else if (a == 0xfc01f01c && v == 0x4000000) { pend8 = 0; cleared = 1; }
	else if (a == 0xfc01ff00 && v == 1 && cleared) cleared = 0;
	else if (a == 0xfc0100fc && ((v & ~0x10000000u) == 1 || (v & ~0x10000000u) == 0x11)) { if ((v >> 4 & 1) != asked_bank) { printf("BAD: wrong bank\n"); exit(9); } asked_bank ^= 1; next8 = t + 9000; }
	else if (a == 0xfc0100fc && (v == 0 || v == 0x10000000)) *reg(a) = v;
	else if ((a == 0xfc0100f4 && !v) || (a == 0xfc01e018 && v == 0x8000000)) ;
	else if (a == 0xf3c30008 && (v == 0x20 || v == 0x40)) *reg(0xf3c30004) &= ~v;
	else if (bank >= 0) loads++;
	else if (a == 0xf3000048) *reg(a) &= ~v;
	else if ((a == 0xf3000010 || a == 0xf3000014) && (v == 4 || v == 8 || v == 12)) ;
	else if ((a == 0xf3002000 && (v == 0x10 || v == 0x10000 || v == 0x100000)) || (a == 0xf3000024 && v == (turn++ & 1 ? 0x3298fu : 0x98fu))) ;
	else { printf("BAD: write %08x = %08x\n", a, v); exit(9); }
}
