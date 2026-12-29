/* loopdirect: read and write the files behind the loop devices without keeping a second copy of them in memory. Android's file systems lie in files on the memory card, and Linux keeps their unpacked contents already. */
int main(void)
{
	char name[] = "/dev/loop0";

	for (int i = 0; i < 8; i++) {
		int fd;

		name[9] = '0' + i;
		fd = open(name, O_RDWR);
		if (fd < 0)
			fd = open(name, O_RDONLY);
		if (fd < 0)
			continue;
		if (!ioctl(fd, 0x4C08 /* LOOP_SET_DIRECT_IO */, 1))
			printf("%s: direct\n", name);
		else if (errno != ENXIO)	/* not in use */
			printf("%s: error %d\n", name, errno);
		close(fd);
	}
	return 0;
}
