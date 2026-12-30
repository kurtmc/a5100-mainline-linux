#pragma once
/*
 * A pretend sound block, serial port and codec chip, for testing sound.h on a PC and the driver in an emulated machine. The includer has sim_us(), the time, and sim_memory(ADDRESS), the memory
 * behind an address that the block was given.
 * It is strict about what would hurt on the camera: a register without its clock, a port without its chip or with two, and a clock taken away from a ring that runs count in sim.wrong.
 * How fast a ring ends after the order to stop is a guess (at once).
 */
enum { SIM_FINE, SIM_NO_PLL, SIM_PORT_BUSY, SIM_PORT_STUCK, SIM_RING_STUCK };
static struct {
	int fault, wrong;
	unsigned int gates, resets, pll, divider, cuts, block[0x1000];	/* cuts: how often something of the clock was switched off */
	struct { int runs; unsigned long long from; unsigned int begin, done; } ring[3];
	unsigned int port[0x80], busy, busy_until, clocks[2], plain[6];
	unsigned char codec[0x30];
	unsigned int bursts;
	/* What went through: frames that the speaker played, and how often one was not the last one plus 1 (left channel). 0 is no sound, so it counts to 65535 and begins with 1 */
	unsigned int heard, breaks, recorded;
	int jump;	/* how far the last of them went */
	unsigned short last;
} sim;
static unsigned long long sim_us(void);
static short *sim_memory(unsigned int addr);
#ifndef SIM_BREAK
#define SIM_BREAK(from, to) (void)0
#endif
#ifndef SIM_WRITES
#define SIM_WRITES(addr, value)
#endif

static int sim_clocked(void) { return sim.gates == 0x515 && sim.resets == 0x515 && sim.pll; }

static int sim_audible(void)
{
	unsigned int way = sim.block[0x0c3c / 4];

	return (sim.codec[0] & 0x60) == 0x60 && (sim.codec[1] & 0xc) == 0xc && !(sim.codec[4] & 8) && sim.block[0x0c10 / 4] == 1 && (way == 7 || way == 0xa) && sim.block[0x3c04 / 4];
}

/* Moves a ring to where it has to be by now. Whoever looks less often than once per round misses rounds, as on the camera. */
static unsigned int sim_ring(unsigned int n)
{
	unsigned int *r = sim.block + 0x400 + 0x100 * n, size = r[1], at = r[3] - r[0], now;

	if (!sim.ring[n].runs || !size)
		return r[0] + at;
	now = (unsigned int)((sim_us() - sim.ring[n].from) * 192 / 1000 / 64 * 64);
	for (; sim.ring[n].done != now; sim.ring[n].done += 4) {
		short *s = sim_memory(r[0] + (at + sim.ring[n].done) % size);

		if (n == 0) {
			s[0] = sim.recorded++;
			s[1] = ~s[0];
		} else if (sim_audible() && s[0]) {
			if (sim.heard++ && (unsigned short)s[0] != sim.last % 65535 + 1) {
				sim.jump = (unsigned short)s[0] - sim.last;
				if (sim.breaks++ < 8)
					SIM_BREAK(sim.last, (unsigned short)s[0]);
			}
			sim.last = s[0];
		}
	}
	return r[0] + (at + now) % size;
}

static unsigned int rd(unsigned int addr)
{
	unsigned int at = addr - 0xf3420000, n = (at - 0x1000) / 0x400;

	if (at < 0x4000) {
		sim.wrong += !sim_clocked();
		if (at >= 0x1000 && n < 3 && (at & 0x3ff) == 0x14)
			return sim_ring(n);
		if (at >= 0x1000 && n < 3 && (at & 0x3ff) == 0x1c)
			return sim.ring[n].runs || sim.fault == SIM_RING_STUCK ? 1 : 0;
		return sim.block[at / 4];
	}
	if (addr >= 0xf2405200 && addr < 0xf2405400) {
		sim.wrong += !(sim.clocks[0] & 0x02000000) || !(sim.clocks[1] & 0x1000);
		if (addr == 0xf2405200)
			return (sim.port[0] & ~0x20000000) | (sim.fault == SIM_PORT_BUSY || (sim.busy && ((int)(sim.busy_until - (unsigned int)sim_us()) > 0 || sim.fault == SIM_PORT_STUCK)) ? 0x22000000 : 0);
		return sim.port[(addr - 0xf2405200) / 4];
	}
	switch (addr) {
	case 0xf2a21004: return sim.fault != SIM_NO_PLL;
	case 0xf2a30030: return sim.clocks[0];
	case 0xf2a300b0: return sim.clocks[1];
	case 0xf3400140: return sim.gates;
	case 0xf3400340: return sim.resets;
	case 0xf3400148: return sim.divider;
	case 0xf28040c8: case 0xf28041ac: case 0xf340214c: return 0;
	case 0xf2910130: return sim.plain[1];
	}
	sim.wrong++;
	return 0;
}

static void wr(unsigned int addr, unsigned int v)
{
	unsigned int at = addr - 0xf3420000, n = (at - 0x1000) / 0x400, i;

	SIM_WRITES(addr, v);
	if (at < 0x4000) {
		sim.wrong += !sim_clocked();
		if (at >= 0x1000 && n < 3 && (at & 0x3ff) == 0x2c && v == 1) {
			unsigned int order = sim.block[(at + 4) / 4], *r = sim.block + 0x400 + 0x100 * n;

			(void)sim_ring(n);
			if (order == 0x7c && !sim.ring[n].runs) {
				sim.wrong += (r[0] | r[1] | r[3]) % 64 || !r[1] || r[3] - r[0] >= r[1];
				sim.ring[n].from = sim_us();
				sim.ring[n].done = 0;
				sim.ring[n].runs = 1;
			} else if (order == 0xc) {
				sim.ring[n].runs = 0;
			} else {
				sim.wrong++;	/* an order that it does not know, or a start while it runs */
			}
		}
		if (at == 0x0c10)
			(void)sim_ring(1);
		sim.block[at / 4] = v;
		return;
	}
	if (addr >= 0xf2405200 && addr < 0xf2405400) {
		sim.wrong += !(sim.clocks[0] & 0x02000000) || !(sim.clocks[1] & 0x1000);
		if (addr == 0xf2405200 && (v & 0x20000000) && !(sim.port[0] & 0x20000000)) {
			/* Pin 1.3 belongs to the port and 1.2 and 5.6 do not: only the codec chip listens. */
			sim.wrong += (sim.plain[1] & 0xc) != 4 || !(sim.plain[5] & 0x40);
			for (i = 0; i <= sim.port[0x10] >> 24; i++) {
				unsigned int pair = sim.port[0x40 + i / 2] >> 16 * (i & 1);

				sim.codec[pair & 0x3f] = pair >> 8;
			}
			(void)sim_ring(1);
			sim.bursts++;
			sim.busy = 1;
			sim.busy_until = (unsigned int)sim_us() + 176;
		} else if (addr == 0xf2405200 && !(v & 0x20000000)) {
			sim.port[0] = v;
		}
		sim.port[(addr - 0xf2405200) / 4] = v;
		return;
	}
	switch (addr) {
	case 0xf28040c8: case 0xf28041ac: case 0xf340214c: return;
	case 0xf3400148: sim.divider = (sim.divider & ~(v >> 16)) | (v & v >> 16); return;
	case 0xf3400140: sim.gates |= v; return;
	case 0xf3400144:
		for (n = 0; n < 3; n++)
			sim.wrong += sim.ring[n].runs;
		sim.gates &= ~v; sim.cuts++; return;
	case 0xf3400340: sim.resets |= v; return;
	case 0xf3400344: sim.resets &= ~v; sim.cuts++; return;
	case 0xf2a20024: sim.pll = 1; return;
	case 0xf2a20028: sim.pll = 0; sim.cuts++; return;
	case 0xf2a30034: sim.clocks[0] |= v; return;
	case 0xf2a300b4: sim.clocks[1] |= v; return;
	case 0xf2910134: sim.plain[1] |= v; return;
	case 0xf2910138: sim.plain[1] &= ~v; return;
	case 0xf2910534: sim.plain[5] |= v; return;
	}
	sim.wrong++;
}

#ifdef __KERNEL__
/* The driver in an emulated machine: more than one processor, and the results as parameters of the module. */
static DEFINE_RAW_SPINLOCK(sim_lock);
static unsigned long long sim_us(void) { return ktime_to_us(ktime_get()); }

static short *sim_memory(unsigned int addr)
{
	static short nothing[2];

	for (int i = 0; i < 2; i++) {
		struct snd_pcm_substream *s = sound.stream[i].substream;

		if (s && s->runtime && s->runtime->dma_area && addr - s->runtime->dma_addr < s->runtime->dma_bytes)
			return (short *)(s->runtime->dma_area + (addr - s->runtime->dma_addr));
	}
	nothing[0] = 0;
	return nothing;
}

static unsigned int stall;	/* ms that this machine stands still after it read where a ring is, once */
static u32 sim_rd(u32 addr)
{
	guard(raw_spinlock_irqsave)(&sim_lock);
	u32 v = rd(addr);

	if (stall && (addr & 0xfffff3ff) == 0xf3421014)
		mdelay(xchg(&stall, 0));
	return v;
}
static void sim_wr(u32 addr, u32 value) { guard(raw_spinlock_irqsave)(&sim_lock); wr(addr, value); }
#define rd(addr) sim_rd(addr)
#define wr(addr, value) sim_wr(addr, value)

static int port_find(void) { sim.plain[1] = 0xc; sim.plain[5] = 0x40; return 0; }
static void port_drop(void) { pr_info("sound: left with gates %x after %u cuts\n", sim.gates, sim.cuts); }
static void port_lock(void) {}
static void port_unlock(void) {}

module_param_named(fault, sim.fault, int, 0644);
module_param(stall, uint, 0644);
module_param_named(wrong, sim.wrong, int, 0444);
module_param_named(gates, sim.gates, uint, 0444);	/* this and the next three also say how the machine is when the driver comes */
module_param_named(resets, sim.resets, uint, 0444);
module_param_named(divider, sim.divider, uint, 0444);
module_param_named(pll, sim.pll, uint, 0444);
module_param_named(cuts, sim.cuts, uint, 0444);
module_param_named(amplifiers, sim.codec[0], byte, 0444);
module_param_named(heard, sim.heard, uint, 0644);
module_param_named(breaks, sim.breaks, uint, 0644);
module_param_named(jump, sim.jump, int, 0444);
module_param_named(bursts, sim.bursts, uint, 0444);
#endif
