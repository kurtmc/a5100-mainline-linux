/* keys SECONDS: print every button-related change. Reads converter unit 1 (0xf2407000) and the GPIO banks through /dev/mem. */
#define ADC 0xf2407000
#define GPIO 0xf2910000

static int fd;

static volatile unsigned int *map(unsigned long addr, unsigned long size)
{
	char *p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, addr);

	if (p == MAP_FAILED)
		exit(1);
	return (volatile unsigned int *)p;
}

static long long now_ms(void)
{
	struct timeval t;

	gettimeofday(&t, 0);
	return t.tv_sec * 1000ll + t.tv_usec / 1000;
}

int main(int argc, char **argv)
{
	int shown[12], prev[12], pins[16];

	fd = open("/dev/mem", O_RDWR | O_SYNC, 0);
	volatile unsigned int *adc = map(ADC, 4096), *gpio = map(GPIO, 8192);
	long long begin = now_ms(), end = begin + 1000ll * (argc > 1 ? atoi(argv[1]) : 10);

	adc[0x44 / 4] = 0xff00;
	adc[0x48 / 4] = 0x2f;
	adc[0x08 / 4] = 1;
	adc[0x00 / 4] = 0xfff;
	for (int first = 1; first || now_ms() < end; first = 0) {
		adc[0x04 / 4] = 1;
		usleep(10000);
		int t = now_ms() - begin;
		for (int i = 0; i < 12; i++) {
			int v = adc[0x14 / 4 + i];
			/* two equal readings in a row, well away from the last one shown */
			if (first || (abs(v - prev[i]) < 8 && abs(v - shown[i]) > 24)) {
				printf("%d adc %d %d\n", t, i, v);
				shown[i] = v;
			}
			prev[i] = v;
		}
		for (int i = 0; i < 16; i++) {
			int v = gpio[(i << 8 | 0x10) / 4];
			for (int b = 0; !first && b < 32; b++)
				if ((v ^ pins[i]) >> b & 1)
					printf("%d pin %d.%d %d\n", t, i, b, v >> b & 1);
			pins[i] = v;
		}
		fflush(stdout);
	}
	return 0;
}
