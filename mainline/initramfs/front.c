/*
 * front look            the clocks of the wheel's counter and of the controller's port, and the counter. Only reads, and only what has a clock.
 * front wheel SECONDS   prints every step of the control wheel. Starts the counter if it does not run
 * front ask COUNT [MS]  exchanges the two idle messages with the power controller COUNT times, MS apart (20), and prints what changes in its answers. Stops at the first answer of another kind
 * front lines           how the controller's two lines to the processor (0.12: it has something, 3.17: a photo is on) move during two cycles with these messages. The shutter needs them (shutter.h)
 */
#include "registers.h"

static unsigned short rd16(unsigned int a) { return *(volatile unsigned short *)((volatile char *)at(a & ~3u) + (a & 2)); }
static void wr16(unsigned int a, unsigned short v) { *(volatile unsigned short *)((volatile char *)at(a & ~3u) + (a & 2)) = v; }
static void front_wait(unsigned int us)
{
	unsigned int from = now_us();

	while (now_us() - from <= us)
		;
}
#include "front.h"

int main(int argc, char **argv)
{
	unsigned int n = argc > 2 ? strtoul(argv[2], 0, 10) : 0, begin = now_us();
	const char *what = argc > 1 ? argv[1] : "";

	if (!strcmp(what, "look")) {
		printf("clocks %08x, resets %08x\n", rd(FRONT_CLOCKS + 0x30), rd(FRONT_CLOCKS + 0xb0));
		if (wheel_clocked())
			printf("wheel: runs %x, count %u\n", rd16(WHEEL_RUN), rd16(WHEEL_COUNT));
		return 0;
	}
	if (!strcmp(what, "wheel") && n && n <= 600) {
		int ran = wheel_start(), steps, place = 0;
		unsigned short last = rd16(WHEEL_COUNT), seen = last;

		printf("the counter %s, count %u\n", ran ? "ran already" : "was started", last);
		for (; (now_us() - begin) / 1000000 < n; usleep(5000)) {
			unsigned short now = rd16(WHEEL_COUNT);

			if (now == seen)
				continue;
			seen = now;
			steps = wheel_steps(now, &last);
			place += steps;
			printf("%u ms: count %u, %d steps, now at %d\n", (now_us() - begin) / 1000, now, steps, place);
		}
		return 0;
	}
	if (!strcmp(what, "lines")) {
		static struct { unsigned int us, a, b; } seen[60];
		unsigned int count = 0, looks = 0;
		int child, status;

		rd(0xf2910010); rd(0xf2910310);
		child = fork();
		if (!child) {
			usleep(2000);
			for (int i = 0; i < 2; i++, usleep(19000)) {
				unsigned int from = now_us() - begin, middle;
				int bad = front_transfer(front_ask, (unsigned int[FRONT_WORDS]){ 0 });

				middle = now_us() - begin;
				front_wait(900);
				printf("message 21 from %u to %u us, %d, message 31 from %u,", from, middle, bad, now_us() - begin);
				bad = front_transfer(front_second, (unsigned int[FRONT_WORDS]){ 0 });
				printf(" to %u us, %d\n", now_us() - begin, bad);
			}
			_exit(0);
		}
		for (; now_us() - begin < 30000; looks++) {
			unsigned int us = now_us() - begin, a = rd(0xf2910010) >> 12 & 1, b = rd(0xf2910310) >> 17 & 1;

			if (count < 60 && (!count || seen[count - 1].a != a || seen[count - 1].b != b)) {
				seen[count].us = us;
				seen[count].a = a;
				seen[count++].b = b;
			}
		}
		waitpid(child, &status, 0);
		for (unsigned int i = 0; i < count; i++)
			printf("%u us: 0.12 %u, 3.17 %u\n", seen[i].us, seen[i].a, seen[i].b);
		printf("%u looks\n", looks);
		return 0;
	}
	if (!strcmp(what, "ask") && n && n <= 60000) {
		unsigned int every = argc > 3 ? strtoul(argv[3], 0, 10) * 1000 : 20000, before[FRONT_WORDS] = { 0 }, reply[FRONT_WORDS], other[FRONT_WORDS];

		if (every < 20000)
			return 2;
		for (unsigned int i = 0; i < n; i++) {
			struct front_state s;
			unsigned int from = now_us();
			int bad = front_transfer(front_ask, reply), kind;

			front_wait(900);
			bad |= front_transfer(front_second, other);
			kind = bad ? bad : front_read(reply, &s);
			/* the first answer was made ready for somebody else's last message */
			if (kind && !(i == 0 && front_sum(reply) == reply[31] >> 16)) {
				printf("%u: not what was expected (%d), kind %02x. Nothing more is sent\n", i, kind, reply[0] & 255);
				for (unsigned int w = 0; w < FRONT_WORDS; w++)
					printf("%08x%c", reply[w], w % 8 == 7 ? '\n' : ' ');
				return 3;
			}
			for (unsigned int b = 0; b < 126; b++)
				if (!kind && front_byte(reply, b) != front_byte(before, b))
					printf("%u ms: byte %u is %02x\n", (now_us() - begin) / 1000, b, front_byte(reply, b));
			if (!kind) {
				memcpy(before, reply, sizeof(before));
				if (!i || i == 1)
					printf("battery %u%%, source %u\n", s.percent, s.source);
			}
			while (now_us() - from < every)
				usleep(500);
		}
		return 0;
	}
	return 2;
}
