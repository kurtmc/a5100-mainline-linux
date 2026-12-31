/* A pretend camera for testing picture.h on a PC. A sync every 20 ms, half 1 begins a picture. At that sync the armed table fires and START waits; it runs only if the capture chain was set up and started in the half before.
 * A start that fires while no chain waits jams for good, as on the real camera (build/live/take6 and take9). Any write that is not in Sony's traces ends the test, so does work in the wrong half.
 * The front end takes the picture only if its bank was filled for it before the request, or else reports event 10 and jams the start, as in build/live/take10. The request must be cleared after each picture.
 * The front end also needs the pulses of timers 2 and 3 at 2.5 ms, which must be set at each sync. That they are what it needs is a guess, it was not measured.
 * NEEDJOBS: the front end takes nothing if the writes of Sony's sync jobs did not come after the last sync. This is a guess too.
 * HIDDEN=US: something unknown that only Sony's software does, US after the start, and without which the front end takes nothing. BADCOPY: the front end refuses settings that were not copied by Sony's software.
 * PHASE: phase detect autofocus is on. Then the front end also needs its three outputs armed and the unit started, and without PHASE nobody may touch them.
 * The sensor gives a picture at every second start of its drive (build/live/take20). If that is not when a start waits in half 1, the start goes on waiting, and a new request may replace the unused one (take19). ODD: one start came before. After a photo it gives one at every start, until live view's next message: then one comes at the sync behind that, and at every second one from there (Sony's second photo in build/live/still1). The message registers are loaded in half 0 and cleared in half 1, and only software changes them.
 * HALF0: the first sync begins half 0, not half 1.
 * LATE: after a freeze, Sony's software arms the next two starts and does not get the chain ready for them, as in build/live/take12.
 * The writer takes the picture only if it was started before, and must not be started again until that is acknowledged. NOCHAIN: a chain that never answers. sony_runs: Sony's software makes the pictures, for check_test.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "chain.h"
#include "white.h"
static unsigned int t, reg_a[8192], reg_v[8192], next_sync = 5000, ran_at, armed_at, asked, messages, frames_done, pend8, expected_bank, sony_runs, sony_step, jammed, writer, written, filled[2], pend10, broken, pulses, helped, counted, own_copy, jobs_done, phase_runs, odd, waited, sensor_light_us, every_start;
static const unsigned int phase_regs[5] = { 0xfc0a2710, 0xfc0a2610, 0xfc0a2310, 0xfc098280, 0xfc099110 };
static unsigned int *reg(unsigned int a) { for (unsigned int n = 0, i = (a >> 2) * 2654435761u >> 19; n < 8192; n++, i = (i + 1) % 8192) { if (reg_a[i] == a) return &reg_v[i]; if (!reg_a[i]) { reg_a[i] = a; return &reg_v[i]; } } abort(); }
#define getenv(name) ({ static const char *value; static int known; if (!known) { known = 1; value = (getenv)(name); } value; })	/* this is asked at every us */
#define FAIL(...) do { printf("BAD at %u us: ", t); printf(__VA_ARGS__); printf("\n"); exit(9); } while (0)
static void sync_pulse(void)
{
	static const unsigned int want[] = { 0x0102a00c, 0xfc0, 0x0102a00c, 0, 0x010a2210, 1 };

	unsigned int drives;

	next_sync += 20000; pulses = jobs_done = 0;
	*reg(0xf3c30004) |= 0x60; *reg(0xf3c30038) = *reg(0xf3c30034) = 2 * t;
	if (t < 6000 && getenv("HALF0")) *reg(0xf3402028) = 1;
	*reg(0xf3120048) |= 1; *reg(0xf3402028) ^= 1;
	if (t < 6000 && getenv("ODD")) odd = 1;
	drives = *reg(0xfc0a1110) & 1; odd ^= drives; *reg(0xfc0a1110) = drives << 16;
	if (!(*reg(0xf3402028) & 1))
		return;
	if (*reg(0xfc080108) & 0x10) {
		if (t - armed_at < 3000) FAIL("armed too late");
		for (int i = 0; i < 6; i++)
			if (*reg(0xfc016fe0 + 4 * i) != want[i]) FAIL("armed with a wrong table");
		*reg(0xfc080104) |= 0x10; *reg(0xfc0a2210) |= 1;
	}
	if (!getenv("NOCHAIN") && !jammed && !broken && *reg(0xfc0a2210) & 1 && *reg(0xf3000410) == 1 && *reg(0xf3020610) == 1 && *reg(0xf3002400) == 0x803 && *reg(0xf3020280) == 3 && *reg(0xf3120038) == 0x10101) {
		if (!drives || (odd && !every_start)) { waited = 1; return; }
		*reg(0xfc0a2210) = *reg(0xf3000410) = *reg(0xf3020610) = 0x10000;
		*reg(0xf3c30030) = 2 * t + 1920; *reg(0xf3c30004) |= 0x10;
		for (int i = phase_runs = 0; i < 3; i++) if (*reg(phase_regs[i]) == 1) { *reg(phase_regs[i]) = 0x10000; phase_runs++; }
		ran_at = t; writer = writer == 1 ? 2 : writer; *reg(0xf302042c) |= 0x2000000;
	} else if (*reg(0xfc0a2210) & 1 && !jammed++)
		fprintf(stderr, "sim: JAMMED at %u us\n", t);
}
/* What Sony's software does in a picture, at the times of build/live/take9, as far as this camera notices. */
static void sony(void)
{
	static const unsigned int table[] = { 0x0102a00c, 0xfc0, 0x0102a00c, 0, 0x010a2210, 1 };
	unsigned int half = *reg(0xf3402028) & 1, since = 20000 - (next_sync - t);

	static unsigned int last, late;
	if (getenv("LATE") && last && t - last > 3000) late = t + 60000;
	last = t;
	if (since > 90) pulses = 3;
	if (since > 1500) jobs_done = 1;
	if (getenv("PHASE") && half && since > 655 && since < 700) *reg(0xfc098280) = *reg(0xfc099110) = 1;
	if (getenv("HIDDEN") && ran_at && t - ran_at >= (unsigned int)atoi(getenv("HIDDEN"))) helped = 1;
	if (writer == 3) writer = *reg(0xf3881000) = 0;
	if (pend8) { pend8 = 0; *reg(0xfc0100fc) &= ~1u; }
	if (half && sony_step == 3 && since > 2300) { *reg(0xfc080108) = 8; for (int i = 0; i < 6; i++) *reg(0xfc016fe0 + 4 * i) = 0; sony_step = 4; }
	if (half && sony_step == 4 && since > 3100) { if (!(*reg(0xfc0100fc) & 1)) { *reg(0xfc0100fc) = expected_bank << 4 | 0x20000001; expected_bank ^= 1; asked = 1; own_copy = 0; } sony_step = 0; }
	if (half && since > 15640) { *reg(0xfc0a1110) |= 1; *reg(0xfc088300) = 0; }
	if (!half && sony_step == 0 && since > 1800) { for (int i = 0; i < 6; i++) *reg(0xfc016fe0 + 4 * i) = table[i]; *reg(0xfc080104) = 0; *reg(0xfc080108) = 0x18; armed_at = t; sony_step = 1; for (int i = 0; getenv("PHASE") && i < 3; i++) *reg(phase_regs[i]) = 1; }
	if (t > late && !half && sony_step == 1 && since > 2600 && !writer) { writer = 1; *reg(0xf3002400) = 0x803; }
	if (t > late && !half && sony_step == 1 && since > 15800) { *reg(0xf3120038) = 0x10101; *reg(0xf3020280) = 3; *reg(0xf3000410) = 1; sony_step = 2; }
	if (!half && sony_step == 2 && since > 16200) { *reg(0xfc0a1110) |= 1; *reg(0xf3020610) = *reg(0xfc088300) = 1; sony_step = 3; }
}
static unsigned int now_us(void)
{
	t += 1;
	for (unsigned int n = 0; n < 6; n++)	/* only output 0 is an interrupt */
		if (*reg(0xf3c30110 + 8 * n) == 1 && (int)(2 * t - *reg(0xf3c30114 + 8 * n)) >= 0) { *reg(0xf3c300f4) |= 1u << n; if (sony_runs) *reg(0xf3c30110 + 8 * n) = *reg(0xf3c300f4) = 0; }
	if (t >= next_sync) sync_pulse();
	if (sony_runs) sony();
	if (ran_at && t - ran_at > 8000 && *reg(0xf3000410)) { *reg(0xf3000410) = *reg(0xf3020610) = *reg(0xfc0a2210) = 0; *reg(0xf3002400) = 0x802; *reg(0xf3000048) |= 0x8000000; *reg(0xf302042c) |= 0x3000000; }
	if (writer == 2 && t - ran_at > 9500) { writer = 3; *reg(0xf3881000) |= 0x10; written++; }
	if (ran_at && t - ran_at > 8450 && t - ran_at < 12000 && (!asked || pulses != 3 || (getenv("PHASE") && (phase_runs != 3 || *reg(0xfc098280) != 1 || *reg(0xfc099110) != 1)) || (getenv("NEEDJOBS") && !jobs_done) || (getenv("HIDDEN") && !helped) || (getenv("BADCOPY") && own_copy)) && !broken) { broken = pend10 = 1; *reg(0xfc0a0020) = 2; fprintf(stderr, "sim: the front end took nothing at %u us\n", t); }
	if (ran_at && t - ran_at > 8900 && !broken && !counted) { *reg(0xfc0100f8) += 0x1000000; counted = 1; }
	if (ran_at && t - ran_at > 12300) { for (int i = 0; i < 5; i++) *reg(phase_regs[i]) = 0; ran_at = helped = counted = 0; if (asked && !broken) { pend8 = 1; asked = waited = 0; frames_done++; *reg(0xf3000048) |= 0x4000000; } }
	return t;
}
static unsigned int chain_word(unsigned int a)
{
	static const unsigned int to[2][4] = { { 0xfc09a400, 0xfc010100, 0xfc010140, 0xfc010490 }, { 0xfc09a400, 0xfc010f00, 0xfc010f40, 0xfc011290 } }, size[4] = { 0x4ff, 0x3f, 0x34f, 0xa6f };
	int b = a >= 0x9391b1e0; unsigned int o = a - (b ? 0x9391b1e0 : 0x9391b100), i = o / 32, base = a - o % 32;
	static const unsigned int from[2][4] = { { 0x937ae700, 0x9391b480, 0x9391b4e0, 0x9391c620 }, { 0x937aec00, 0x9391b480, 0x9391b840, 0x9391c620 } };

	switch (o % 32) { case 0: return size[i]; case 4: return from[b][i]; case 8: return getenv("BADCHAIN") ? 0x80000000 : to[b][i]; case 20: return i < 3 ? (base + 32) | 1 : 0; }
	return 0x30700;
}
static unsigned int rd(unsigned int a)
{
	if (a == 0xf3c300e0) return now_us() * 2;
	if (a == 0xf2a300b0) return getenv("NOCLOCK") ? 0 : 0xf7ffffee;
	if (a == 0xf2a30020) return 0x0107030e;
	if (a >= 0x9391b100 && a < 0x9391b260) return chain_word(a);
	if (getenv("PHASE") && (a == 0x90f08000 || a == 0x90f08020)) return a & 0x20 ? 1 : 0x4b434843;
	if (a >> 28 == 9) return a;
	if (a == 0xfc01ff00) return pend10 ? 10 : pend8 ? 8 : *reg(0xfc080104) ? 11 : 31;
	if (a == 0xfc0100fc && !*reg(a)) return 0x10;	/* bank 1 was the last one under Sony */
	if (a == 0xfc080108) return *reg(a) ? *reg(a) : 8;
	if (a == 0xfc01f018) return pend8 ? 0x4000000 : 0;
	if (a == 0xf3120038 || a == 0xf3000038) return *reg(a) ? *reg(a) : 0x101;
	return *reg(a);
}
static int job_write(unsigned int a, unsigned int v)
{
	static const unsigned int words[][2] = { { 0xf30154b8, 1 }, { 0xf30317e0, 0x43ec9754 }, { 0xf3003c28, 0xaa0000f0 }, { 0xf3003c2c, 0 }, { 0xf3003c00, 0x10000 }, { 0xf3c04100, 0x1000 }, { 0xf3c04100, 0x1100 }, { 0xf3c04104, 0x1000 }, { 0xf3c04108, 0 }, { 0xf3020b84, 0x1000100 }, { 0xf3020b88, 0x1000100 } };

	if (a >= 0xf3015300 && a < 0xf3015480) return v <= 0x3ff && (a == 0xf3015300 || v >= *reg(a - 4));	/* a curve only rises */
	if (a >= 0xf3015480 && a <= 0xf3015488) return !v;
	if (a >= 0xf3015494 && a <= 0xf30154b4) return v >= 2 && v <= 4;
	for (unsigned int i = 0; i < sizeof(words) / 8; i++) if (words[i][0] == a && words[i][1] == v) return 1;
	return 0;
}
static int in(const unsigned int (*list)[2], unsigned int n, unsigned int a, unsigned int v) { for (unsigned int i = 0; i < n; i++) if (list[i][0] == a && (list[i][1] == v || ((a == chain_swap[0][0] || a == chain_swap[1][0]) && (v == 0xc01c6080 || v == 0xc0184200)) || (a == chain_swap[2][0] && (v == 0x14a28800 || v == 0x14cd9000)))) return 1; return 0; }
static void wr(unsigned int a, unsigned int v)
{
	static unsigned int cleared, turn, buffers[3];
	int bank = a >= 0xfc010100 && a < 0xfc010f00 ? 0 : a >= 0xfc010f00 && a < 0xfc011d00 ? 1 : a >= 0xfc09a400 && a < 0xfc09a900 ? 2 : -1;
	unsigned int half = *reg(0xf3402028) & 1, since = 20000 - (next_sync - t);

	if (a == 0xfc01f01c && v == 0x4000000) { pend8 = 0; cleared = 1; }
	else if (a == 0xfc01ff00 && v == 1 && cleared) cleared = 0;
	else if (a == 0xfc0100fc && !(v & 0x1000000) && ((v & ~0x30000000u) == 1 || (v & ~0x30000000u) == 0x11)) {
		if ((v >> 4 & 1) != expected_bank) FAIL("wrong bank");
		if (!half || since > 8000) FAIL("asked in the wrong place");
		if (*reg(a) & 1 && !waited) FAIL("the last request was not cleared");
		if (filled[expected_bank] != 0x1300) FAIL("asked with %x bytes of settings", filled[expected_bank]);
		filled[expected_bank] = 0; expected_bank ^= 1; asked = 1; *reg(a) = v | 0x20000000; }
	else if (a == 0xfc0100fc && !(v & 1)) { if (asked) { asked = 0; expected_bank ^= 1; filled[expected_bank] = own_copy ? 0 : 0x1300; } *reg(a) = v; }	/* taken back before the picture came */
	else if ((a == 0xfc0100f4 && !v) || (a == 0xfc01e018 && v == 0x8000000)) ;
	else if (a == 0xf3c08280 && v == 9 || a == 0xf3c08284 && v == 0xffe || (a == 0xf3c08288 || a == 0xf3c0828c) && v == 0xffff) ;
	else if (a >= 0xf3c30110 && a < 0xf3c30140) {
		static const unsigned int at[6] = { 14000, 5000, 5000, 5002, 0, 17000 }, out[6] = { 1, 1, 0x20, 0x400, 0, 1 };
		unsigned int n = (a - 0xf3c30110) / 8;
		if (!at[n] || (a & 4 ? v != *reg(0xf3c30038) + at[n] : v && v != out[n])) FAIL("timer %u: write %08x = %x", n, a, v);
		*reg(a) = v;
		if (!(a & 4) && v) { if (since > 2000) FAIL("timer %u set too late", n); if (*reg(a + 4) != *reg(0xf3c30038) + at[n]) FAIL("timer %u has an old time", n); if (n == 2 || n == 3) pulses |= n - 1; } }
	else if (a == 0xf3c300fc && v) *reg(0xf3c300f4) &= ~v;
	else if (a == 0xf3c30008 && (v == 0x40 || v == 0x20 || v == 0x10)) *reg(0xf3c30004) &= ~v;
	else if (a == 0xfc080104 && v) { *reg(a) &= ~v; cleared = 1; }
	else if (a == 0xfc080108 && (v == 8 || v == 0x18)) { if (v == 0x18) { if (half) FAIL("armed in the wrong half"); armed_at = t; } *reg(a) = v; }
	else if (a >= 0xfc016fe0 && a <= 0xfc016ff4) { if (v && *reg(0xfc080108) & 0x10) FAIL("table changed while armed"); *reg(a) = v; }
	else if (a >= 0xfc088300 && a < 0xfc088540 && !v && half) { if (since < 13000) FAIL("message cleared too early"); *reg(a) = v; }
	else if (a == 0xfc088904 && v == 1) { if (*reg(0xfc088800) != 2) FAIL("answer to a message that waits for the sync"); }
	else if (a == 0xfc088808 && !v && *reg(0xfc088800) == 2) {	/* a message at once: light time and gain */
		static const unsigned char head[] = { 0x81, 15, 0x81, 0, 5 };
		unsigned int m[17];
		for (int i = 0; i < 17; i++) { m[i] = *reg(0xfc088340 + 4 * i); if (i < 5 && m[i] != head[i] || m[i] > 255 || i > 10 && m[i] != m[i - 2]) FAIL("message byte %d is %x", i, m[i]); }
		if (half || since < 14500 || since > 15500) FAIL("light changed in the wrong place");
		if ((m[5] | m[6] << 8) < 1 || (m[5] | m[6] << 8) > 1499 || (m[9] | m[10] << 8) > 0xf00) FAIL("shutter %x%02x, gain %x%02x", m[6], m[5], m[10], m[9]);
		sensor_light_us = (1500 - (m[5] | m[6] << 8)) * 40 / 3 * 256 / (4096 - (m[9] | m[10] << 8)) * 16; }
	else if (a == 0xfc088800 || a == 0xfc088808 || (a >= 0xfc088300 && a <= 0xfc0883c4)) { if (half) FAIL("message loaded in the wrong half"); if (a == 0xfc088300 && *reg(a)) FAIL("message loaded twice"); if (a == 0xfc088800 && !v && *reg(a) == 2) *reg(0xfc088300) = 0;	/* that one was sent at once */ *reg(a) = v; messages += a == 0xfc0883c4; if (a == 0xfc0883c4 && every_start) { every_start = 0; odd = 1; } }
	else if (a == 0xfc0a0020 && v == *reg(a)) { *reg(a) = pend10 = 0; cleared = 1; }
	else if (a == 0xfc0a1110) { if (since < 15000 || !(v & 1) || *reg(a) & 1) FAIL("drive started: %x", v); *reg(a) = v; }
	else if (a == phase_regs[0] || a == phase_regs[1] || a == phase_regs[2]) { if (!getenv("PHASE") || half || since < 1700 || v != 1) FAIL("phase output %x = %x", a, v); *reg(a) = v; }
	else if (a == phase_regs[3] || a == phase_regs[4]) { if (!getenv("PHASE") || !half || since < 600 || since > 8000 || v != 1 || *reg(a)) FAIL("phase data started: %x = %x", a, v); *reg(a) = v; }
	else if (bank >= 0) {	/* the shared table first, then the bank's own three parts */
		static unsigned int shared;
		if (!half || since > 8000) FAIL("settings copied in the wrong place");
		own_copy = 1;
		if (bank == 2) { shared = a == 0xfc09a400 ? 4 : shared + 4; return; }
		if (bank != (int)expected_bank) FAIL("settings for the wrong bank");
		if (a == (bank ? 0xfc010f00 : 0xfc010100)) { if (v < 0x537afa00 || v > 0x537b01f8 || (v - 0x537afa00) % 0x88) FAIL("bad picture name %x", v); filled[bank] = shared; shared = 0; }
		filled[bank] += 4; }
	else if ((a == 0xf3120038 || a == 0xf3000038) && (v & ~0x10000u) == 0x101) { if (since > 5000 && (half || !(v >> 16))) FAIL("chain started in the wrong half"); *reg(a) = v; }
	else if (a == 0xf3100038 && (v & ~0x10000u) == 0x100) *reg(a) = v;
	else if (a == 0xf3120048 || a == 0xf3000048) *reg(a) &= ~v;
	else if (a == 0xf302042c && (v == 0x2003f00 || v == 0x100003f || v == 0x3000301)) *reg(a) &= ~v;
	else if ((a == 0xf3000010 || a == 0xf3000014) && (v == 4 || v == 8)) ;
	else if ((a == 0xf3020008 && (v == 0x111 || v == 0x1111)) || (a == 0xf3020000 && (v == 0xfff || v == 0xffff)) || ((a == 0xf3020410 || a == 0xf3020414) && v && v < 4) || (a == 0xf302041c && !v)) ;
	else if ((a == 0xf3002000 && (v == 0x10 || v == 0x10000 || v == 0x100000)) || (a == 0xf3000024 && v == (turn++ & 1 ? 0x3298fu : 0x98fu))) ;
	else if (in(chain_setup, sizeof(chain_setup) / 8, a, v)) {
		if (half) FAIL("chain set up in the wrong half");
		for (int k = 0; k < 2; k++) if (a == chain_swap[k][0]) { if (buffers[k] == v) FAIL("buffers not swapped"); buffers[k] = v; }
		*reg(a) = v; }
	else if (a == 0xf3881000 && v == 0xf0) { if (writer != 3) FAIL("writer acknowledged too early"); writer = 0; *reg(a) = 0; }
	else if (a == 0xf3880034 && v == 1) ;
	else if (in(chain_writer, sizeof(chain_writer) / 8, a, v)) {
		if (half || writer) FAIL("writer touched while it works");
		if (a == chain_swap[2][0]) { if (buffers[2] == v) FAIL("picture buffer not swapped"); buffers[2] = v; }
		if (a == 0xf3881200 && v == 0x2803) writer = 1;
		*reg(a) = v; }
	else if (in(chain_go, sizeof(chain_go) / 8, a, v)) { if (half || *reg(0xf3120038) != 0x10101) FAIL("chain started without the link bits"); *reg(a) = v; }
	else if (job_write(a, v)) { *reg(a) = v; if (a == 0xf3020b88) jobs_done = 1; }
	else if (white_value(a, (struct white){ 1, 1 }) && !(a & PHOTO_UNIT)) {
		static struct white now;
		static unsigned int count;

		if (half || since < 12000 || since > 15500) FAIL("white balance changed while a picture is made");
		if (a == white_at[0]) { now.red = v; if (count % 10) FAIL("only %u registers of the white balance", count % 10); }
		if (a == white_at[1]) now.blue = v;
		if (!white_sane((struct white){ now.red, now.blue ? now.blue : 479 }) || v != white_value(a, now)) FAIL("white balance %08x = %x", a, v);
		count++; *reg(a) = v; }
	else FAIL("write %08x = %08x", a, v);
}
