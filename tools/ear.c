/*
 * The other end of the emulated sound card (snd-aloop): what is played on its first device is recorded on the second one, and the other way round. Runs beside Android in the emulated camera.
 * ear hear SECONDS FILE.wav [CHANNELS]   records what Android plays, until then or SIGINT. The speaker then has so many channels (2). Prints "from US": the kernel's clock at the first number, in us
 * ear say SECONDS HZ [HZ]                a tone for the microphones, or one for the left and one for the right
 */
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "../mainline/android/pcm.h"

static volatile sig_atomic_t stop;

static void enough(int s) { stop = 1; }

static void check(int e, const char *what)
{
	if (!e) return;
	printf("%s: %s\n", what, strerror(-e));
	exit(1);
}

static void head(FILE *f, unsigned channels, unsigned bytes)
{
	const uint32_t h[] = { 0x46464952, bytes + 36, 0x45564157, 0x20746d66, 16, channels << 16 | 1, RATE, RATE * channels * 2, 16 << 16 | channels * 2, 0x61746164, bytes };

	fwrite(h, sizeof h, 1, f);
}

int main(int n, char **a)
{
	static short data[BLOCK * 2];
	struct pcm p = { 0 };
	int heard = 0, blocks = n > 3 ? atof(a[2]) * RATE / BLOCK : 0;

	setvbuf(stdout, NULL, _IONBF, 0);
	if (n > 3 && !strcmp(a[1], "hear")) {
		unsigned channels = n > 4 ? atoi(a[4]) : 2;
		FILE *f = fopen(a[3], "w");
		check(f ? pcm_open(&p, "/dev/snd/pcmC0D1c", 0, channels, 200) : -errno, "hear");
		head(f, channels, 0);
		signal(SIGINT, enough);
		check(ioctl(p.fd, SNDRV_PCM_IOCTL_START) ? -errno : 0, "start");
		printf("from %lld\n", nanoseconds() / 1000);
		for (; heard < blocks && !stop; heard++) {
			check(pcm_move(&p, 0, data, BLOCK), "read");
			fwrite(data, channels * 2, BLOCK, f);
		}
		rewind(f);
		head(f, channels, heard * BLOCK * channels * 2);
		fclose(f);
		printf("%u gaps\n", p.gaps);
	} else if (n > 3 && !strcmp(a[1], "say")) {
		double hz[2] = { atof(a[3]), atof(a[n > 4 ? 4 : 3]) };
		check(pcm_open(&p, "/dev/snd/pcmC0D1p", 1, 2, 50), "say");
		for (int i = 0, t = 0; i < blocks; i++) {
			for (int k = 0; k < BLOCK; k++, t++) for (int c = 0; c < 2; c++) data[k * 2 + c] = 8000 * sin(2 * M_PI * hz[c] * t / RATE);
			check(pcm_move(&p, 1, data, BLOCK), "write");
		}
		printf("said, %u gaps\n", p.gaps);
	} else return puts("see the comment at the top of tools/ear.c"), 1;
	return 0;
}
