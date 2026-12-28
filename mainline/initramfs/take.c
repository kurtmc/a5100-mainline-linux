/* The camera's end of "camsh.py send": take FILE < serial port. Records: a length and that many bytes, or a length with the top bit set for that many zeros, 0 for the end. Prints the length and a checksum of the file. */
typedef unsigned int u32;
static unsigned char b[1 << 20] __attribute__((aligned(4)));
static void get(void *to, u32 n) { for (char *p = to; n;) { long k = read(0, p, n); if (k <= 0) { printf("read %ld\n", k); exit(1); } p += k; n -= k; } }
int main(int argc, char **argv)
{
	int fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0644); u32 n, sum = 1, sum2 = 0; long long all = 0;

	if (argc != 2 || fd < 0) return printf("cannot write\n"), 1;
	for (;;) {
		get(&n, 4); if (!n) break;
		int zero = n >> 31; n &= ~0u >> 1; if (zero) memset(b, 0, sizeof(b));
		while (n) {
			u32 k = n < sizeof(b) ? n : sizeof(b);
			if (!zero) get(b, k);
			for (u32 i = 0; i < k / 4; i++) { sum += ((u32 *)b)[i]; sum2 += sum; }
			for (u32 done = 0; done < k;) { long w = write(fd, b + done, k - done); if (w <= 0) { printf("write %ld after %lld\n", w, all); return 1; } done += w; }
			n -= k; all += k;
		}
	}
	close(fd); printf("%lld %08x%08x\n", all, sum, sum2);
	return 0;
}
