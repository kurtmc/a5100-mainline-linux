/* What libjpeg.so makes of pictures, for android_jpeg.py: jpeg_bench TASK COUNT. TASK is save SAMPLING QUALITY PASSES or load SAMPLING QUALITY SCALE KIND METHOD: a picture from arithmetic is coded, and for "load" read again.
 * Prints a checksum of all bytes that came out. getppid() before the part that is measured. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <jpeglib.h>
enum { W = 370, H = 270 };	/* no multiple of 16, so that the edges are tried too */
static unsigned sum = 1; static void add(const void *p, size_t n) { for (const unsigned char *b = p; n--; b++) sum = (sum ^ *b) * 16777619; }
static unsigned char picture[H][W * 4];
static unsigned rnd = 7; static unsigned next(void) { return rnd = rnd * 1103515245 + 12345; }
/* Smooth, with sharp edges, and in one corner noise */
static void paint(int n)
{
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		unsigned char *p = picture[y] + 4 * x; int k = (x / 29 + y / 23 + n) % 5;
		p[0] = x * 255 / W ^ (k == 1 ? 255 : 0); p[1] = k == 2 ? 255 : y * 255 / H; p[2] = k == 3 ? 0 : (x + y) / 3; p[3] = 255;
		if (x > W * 3 / 4 && y > H / 2) p[0] = next() >> 16, p[1] = next() >> 16, p[2] = next() >> 16;
	}
}
static unsigned char *save(int sampling, int quality, int passes, unsigned long *size)
{
	struct jpeg_compress_struct c; struct jpeg_error_mgr e; unsigned char *out = 0; *size = 0;
	c.err = jpeg_std_error(&e); jpeg_create_compress(&c); jpeg_mem_dest(&c, &out, size);
	c.image_width = W; c.image_height = H; c.input_components = 4; c.in_color_space = JCS_EXT_RGBX; jpeg_set_defaults(&c); jpeg_set_quality(&c, quality, TRUE);
	c.comp_info[0].h_samp_factor = sampling / 10; c.comp_info[0].v_samp_factor = sampling % 10;
	c.optimize_coding = passes > 1; if (passes > 2) jpeg_simple_progression(&c); c.dct_method = passes == 4 ? JDCT_IFAST : JDCT_ISLOW;
	jpeg_start_compress(&c, TRUE); while (c.next_scanline < H) { JSAMPROW r = picture[c.next_scanline]; jpeg_write_scanlines(&c, &r, 1); } jpeg_finish_compress(&c); jpeg_destroy_compress(&c);
	return out;
}
static void load(unsigned char *in, unsigned long size, int scale, int kind, int method)
{
	struct jpeg_decompress_struct c; struct jpeg_error_mgr e; static unsigned char row[W * 4 + 64]; JSAMPROW r = row;
	c.err = jpeg_std_error(&e); jpeg_create_decompress(&c); jpeg_mem_src(&c, in, size); jpeg_read_header(&c, TRUE);
	c.scale_num = scale; c.scale_denom = 8; c.out_color_space = kind == 565 ? JCS_RGB565 : kind == 8 ? JCS_GRAYSCALE : JCS_EXT_RGBX; c.dct_method = method & 1 ? JDCT_IFAST : JDCT_ISLOW; c.do_fancy_upsampling = !(method & 2); c.dither_mode = JDITHER_NONE;
	jpeg_start_decompress(&c); int bytes = c.output_width * (kind == 565 ? 2 : kind == 8 ? 1 : 4);
	while (c.output_scanline < c.output_height) { jpeg_read_scanlines(&c, &r, 1); if (kind == 32) for (int x = 3; x < bytes; x += 4) row[x] = 0; add(row, bytes); }	/* the fourth byte has no meaning */
	jpeg_finish_decompress(&c); jpeg_destroy_decompress(&c);
}
int main(int n, char **a)
{
	int v[6] = {0}; for (int i = 2; i < n && i < 8; i++) v[i - 2] = atoi(a[i]);
	unsigned long size; int loads = !strcmp(a[1], "load"), count = loads ? v[5] : v[3];
	for (int i = 0; i < count; i++) {
		paint(i); unsigned char *out;
		if (!loads) syscall(64);
		out = save(v[0], v[1], loads ? 1 : v[2], &size);
		if (loads) syscall(64), load(out, size, v[2], v[3], v[4]); else add(out, size);
		free(out);
	}
	printf("sum %08x size %lu\n", sum, size); return 0;
}
