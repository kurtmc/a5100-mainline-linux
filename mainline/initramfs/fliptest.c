// SPDX-License-Identifier: GPL-2.0-only
/* Shows pictures in the format of the screen from the memory of the graphics chip, without a copy: fliptest [SECONDS]. Three pictures take turns, a white bar moves over them. The end says how long a turn took. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include "../drivers/sugilite/sugilite_drm.h"

#define W 640
#define H 480
#define MUST(x) do { if ((x) < 0) { printf("fliptest: line %d: %s\n", __LINE__, strerror(errno)); return 1; } } while (0)

static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ll + t.tv_nsec / 1000; }

int main(int argc, char **argv)
{
	int card = open("/dev/dri/card0", O_RDWR), chip = -1, count = 0; uint32_t crtc, connector, fb[3], dumb_fb; uint16_t *at[3]; int64_t end, first = 0, last = 0, least = 1 << 30, most = 0;
	struct drm_mode_modeinfo modes[8]; struct drm_mode_card_res r = { .count_crtcs = 1, .count_connectors = 1, .crtc_id_ptr = (uintptr_t)&crtc, .connector_id_ptr = (uintptr_t)&connector };
	struct drm_mode_get_connector c = { .count_modes = 8, .modes_ptr = (uintptr_t)modes }; struct drm_mode_crtc set = { .count_connectors = 1, .mode_valid = 1, .set_connectors_ptr = (uintptr_t)&connector };

	for (int i = 0; i < 4 && chip < 0; i++) {
		char path[] = "/dev/dri/renderD128", name[16] = ""; struct drm_version v = { .name = name, .name_len = 15 };
		path[sizeof(path) - 2] += i; chip = open(path, O_RDWR);
		if (chip >= 0 && (ioctl(chip, DRM_IOCTL_VERSION, &v) || strcmp(name, "sugilite"))) { close(chip); chip = -1; }
	}
	MUST(card); MUST(chip); MUST(ioctl(card, DRM_IOCTL_MODE_GETRESOURCES, &r)); c.connector_id = connector; MUST(ioctl(card, DRM_IOCTL_MODE_GETCONNECTOR, &c));
	for (int i = 0; i < 3; i++) {
		struct drm_sugilite_gem_new a = { .size = W * H * 2 }; struct drm_prime_handle p = { .flags = O_CLOEXEC | O_RDWR }; struct drm_mode_fb_cmd2 f = { .width = W, .height = H, .pixel_format = DRM_FORMAT_RGBA4444, .pitches = { W * 2 } };
		MUST(ioctl(chip, DRM_IOCTL_SUGILITE_GEM_NEW, &a)); p.handle = a.handle; MUST(ioctl(chip, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p));
		at[i] = mmap(NULL, a.size, PROT_READ | PROT_WRITE, MAP_SHARED, chip, a.offset); if (at[i] == MAP_FAILED) MUST(-1);
		MUST(ioctl(card, DRM_IOCTL_PRIME_FD_TO_HANDLE, &p)); f.handles[0] = p.handle; MUST(ioctl(card, DRM_IOCTL_MODE_ADDFB2, &f)); fb[i] = f.fb_id; printf("picture %d at %x\n", i, a.address);
		for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) at[i][y * W + x] = (y < 160 ? x / 40 << 12 : y < 320 ? x / 40 << 8 : x / 40 << 4) | 15;
	}
	{	/* a picture in ordinary memory cannot be shown like this and has to be refused */
		struct drm_mode_create_dumb d = { .width = W, .height = H, .bpp = 16 }; struct drm_mode_fb_cmd2 f = { .width = W, .height = H, .pixel_format = DRM_FORMAT_RGBA4444 };
		MUST(ioctl(card, DRM_IOCTL_MODE_CREATE_DUMB, &d)); f.handles[0] = d.handle; f.pitches[0] = d.pitch; MUST(ioctl(card, DRM_IOCTL_MODE_ADDFB2, &f)); dumb_fb = f.fb_id;
	}
	set.mode = modes[0]; for (uint32_t i = 0; i < c.count_modes && i < 8; i++) if (modes[i].vdisplay == H) set.mode = modes[i];
	set.crtc_id = crtc; set.fb_id = dumb_fb; printf("ordinary memory: %s\n", ioctl(card, DRM_IOCTL_MODE_SETCRTC, &set) ? "refused" : "SHOWN, which is wrong");
	set.fb_id = fb[0]; MUST(ioctl(card, DRM_IOCTL_MODE_SETCRTC, &set));
	for (end = now() + (argc > 1 ? atoi(argv[1]) : 5) * 1000000ll; now() < end; count++) {
		int i = (count + 1) % 3, x = count * 4 % (W - 24); struct drm_mode_crtc_page_flip flip = { .crtc_id = crtc, .fb_id = fb[i], .flags = DRM_MODE_PAGE_FLIP_EVENT }; char event[64]; int64_t t;
		static int old[3] = { -1, -1, -1 };
		for (int y = 200; y < 280; y++) { if (old[i] >= 0) for (int k = 0; k < 24; k++) at[i][y * W + old[i] + k] = (old[i] + k) / 40 << 8 | 15; for (int k = 0; k < 24; k++) at[i][y * W + x + k] = 0xffff; }
		old[i] = x; MUST(ioctl(card, DRM_IOCTL_MODE_PAGE_FLIP, &flip)); if (poll(&(struct pollfd){ .fd = card, .events = POLLIN }, 1, 1000) != 1) { printf("no answer to a flip\n"); return 1; }
		MUST(read(card, event, sizeof(event))); t = now(); if (last) { if (t - last < least) least = t - last; if (t - last > most) most = t - last; } else first = t; last = t;
	}
	printf("%d pictures, one in %lld us (%lld to %lld)\n", count, (long long)(last - first) / (count - 1), (long long)least, (long long)most);
	return 0;
}
