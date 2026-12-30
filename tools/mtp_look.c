/* A computer's end of MTP, as small as it gets: lists the photos that a device offers and fetches one. For the emulated machine, where the same kernel is camera and computer (tools/usb_test.sh, dummy_hcd).
 * mtp_look NAME FILE    prints every folder and file below DCIM and writes the file NAME to FILE
 * clang --target=armv7a-linux-androideabi33 -static -O2 -o build/mtp_look tools/mtp_look.c    (the NDK's clang) */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum { COMMAND = 1, DATA, RESPONSE };
enum { OPEN_SESSION = 0x1002, GET_STORAGES = 0x1004, GET_HANDLES = 0x1007, GET_INFO = 0x1008, GET_OBJECT = 0x1009, OK = 0x2001, FOLDER = 0x3001 };
struct box { uint32_t length; uint16_t type, code; uint32_t number, p[5]; };

static int usb, in, out;
static uint32_t count;

static unsigned number(const char *dir, const char *name, int base) {
	char path[400], text[32] = "";
	snprintf(path, sizeof path, "%s/%s", dir, name);
	FILE *f = fopen(path, "r");
	if (!f) return 0;
	fgets(text, sizeof text, f);
	fclose(f);
	return strtoul(text, 0, base);
}

/* The interface of class 6 (still image), and its endpoints */
static int find(void) {
	DIR *d = opendir("/sys/bus/usb/devices");
	for (struct dirent *e; d && (e = readdir(d)); ) {
		char path[300], device[300], node[64];
		snprintf(path, sizeof path, "/sys/bus/usb/devices/%s", e->d_name);
		if (!strchr(e->d_name, ':') || number(path, "bInterfaceClass", 16) != 6) continue;
		snprintf(device, sizeof device, "/sys/bus/usb/devices/%.*s", (int)strcspn(e->d_name, ":"), e->d_name);
		snprintf(node, sizeof node, "/dev/bus/usb/%03u/%03u", number(device, "busnum", 10), number(device, "devnum", 10));
		DIR *eps = opendir(path);
		for (struct dirent *x; eps && (x = readdir(eps)); ) {
			char ep[600];
			if (strncmp(x->d_name, "ep_", 3)) continue;
			snprintf(ep, sizeof ep, "%s/%s", path, x->d_name);
			unsigned address = strtoul(x->d_name + 3, 0, 16);
			if ((number(ep, "bmAttributes", 16) & 3) == 2) *(address & 0x80 ? &in : &out) = address;
		}
		unsigned interface = number(path, "bInterfaceNumber", 16);
		usb = open(node, O_RDWR);
		printf("%s, interface %u, endpoints %02x %02x\n", node, interface, in, out);
		return usb >= 0 && !ioctl(usb, USBDEVFS_CLAIMINTERFACE, &interface);
	}
	return 0;
}

static int bulk(int ep, void *data, int length) {
	struct usbdevfs_bulktransfer t = {ep, length, 20000, data};
	int n = ioctl(usb, USBDEVFS_BULK, &t);
	if (n < 0) { perror("bulk"); exit(1); }
	return n;
}

/* One question. What comes back as data goes to buf, or to the file. Returns its length. */
static size_t ask(int code, int params, const uint32_t *p, uint8_t *buf, size_t room, FILE *file) {
	static uint8_t part[16384];
	struct box b = {12 + 4 * params, COMMAND, code, count++};
	size_t got = 0;
	memcpy(b.p, p, 4 * params);
	bulk(out, &b, b.length);
	for (;;) {
		int n = bulk(in, part, sizeof part);
		if (!n) continue;
		struct box *r = (struct box *)part;
		if (r->type == RESPONSE) {
			if (r->code != OK && r->code != 0x201e) { printf("%x answers %x\n", code, r->code); exit(1); }
			return got;
		}
		size_t left = r->length - 12;
		for (uint8_t *at = part + 12; ; at = part) {
			size_t k = part + n - at;
			if (k > left) k = left;
			if (file) fwrite(at, 1, k, file);
			else if (got + k <= room) memcpy(buf + got, at, k);
			got += k, left -= k;
			if (!left) break;
			n = bulk(in, part, sizeof part);
		}
	}
}

static void walk(uint32_t storage, uint32_t folder, const char *path, const char *want, const char *file) {
	static uint8_t info[2048];
	uint32_t *list = malloc(1 << 16);
	size_t n = ask(GET_HANDLES, 3, (uint32_t[]){storage, 0, folder}, (uint8_t *)list, 1 << 16, 0) / 4;
	for (size_t i = 1; i < n; i++) {
		char name[600];
		ask(GET_INFO, 1, &list[i], info, sizeof info, 0);
		int k = snprintf(name, sizeof name, "%s/", path), letters = info[52];
		for (int c = 0; c < letters - 1 && k < 590; c++) name[k++] = info[53 + 2 * c];
		name[k] = 0;
		if (folder == ~0u && strcmp(name, "/DCIM")) continue;
		printf("%10u %s\n", *(uint32_t *)(info + 8), name);
		if ((info[4] | info[5] << 8) == FOLDER) walk(storage, list[i], name, want, file);
		else if (!strcmp(strrchr(name, '/') + 1, want)) {
			FILE *f = fopen(file, "w");
			printf("fetched %zu bytes\n", ask(GET_OBJECT, 1, &list[i], 0, 0, f));
			fclose(f);
		}
	}
	free(list);
}

int main(int argc, char **argv) {
	uint32_t storages[8] = {0};
	if (argc < 3 || !find()) { puts("no MTP device"); return 1; }
	ask(OPEN_SESSION, 1, (uint32_t[]){1}, 0, 0, 0);
	count = 1;
	ask(GET_STORAGES, 0, 0, (uint8_t *)storages, sizeof storages, 0);
	printf("%u storages\n", storages[0]);
	if (storages[0]) walk(storages[1], ~0u, "", argv[1], argv[2]);
	return 0;
}
