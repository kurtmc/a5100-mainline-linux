/* The work that Sony's camera software does to start each live view picture, shared by frames.c and the check in the loader module. The includer has rd() and wr(). */
#define EVENTS		14
#define FE_REQUEST	0xfc0100fc
#define FE_STATUS	0xfc0100f8
#define BANK_BITS	0x01110011	/* the bits that Sony's request replaces */

static const struct event { unsigned int status, bit, clear; } events[EVENTS] = {
	[0] = { 0xfc088904, 1, 0xfc088904 }, [8] = { 0xfc01f018, 0x4000000, 0xfc01f01c }, [9] = { 0xfc0a0014, 1, 0xfc0a0014 }, [10] = { 0xfc0a0020, 1, 0xfc0a0020 },
	[11] = { 0xfc080104, 0xffffffff, 0xfc080104 }, [12] = { 0xfc080110, 1, 0xfc080110 }, [13] = { 0xfc01f018, 0x80000000, 0xfc01f01c },
};

/* The table at fc016fd0: address (fcxxxxxx as 01xxxxxx) and value of each write that the hardware makes at the frame sync. */
static const unsigned int start_table[][2] = { { 0xfc016ff0, 0x010a2210 }, { 0xfc016ff4, 1 }, { 0xfc016fe8, 0x0102a00c }, { 0xfc016fec, 0 }, { 0xfc016fe0, 0x0102a00c }, { 0xfc016fe4, 0xfc0 } };
/* Live view timing, mode 21, from Sony's 18ad98 run on the snapshot. Its writes to fc0a2620, fc0a2624 and fc0a2640 depend on the exposure and are left as they are. */
static const unsigned int timing[][2] = {
	{ 0xfc0a2224, 0x25d }, { 0xfc0a2238, 0x3ffe3ffe }, { 0xfc0a223c, 0x3ffe3ffe }, { 0xfc0a2240, 0 }, { 0xfc0a2244, 0x1f9025c }, { 0xfc0a2250, 0x3ffe3ffe }, { 0xfc0a2254, 0x3ffe3ffe },
	{ 0xfc0a2258, 0 }, { 0xfc0a225c, 0x1f9025c }, { 0xfc0a22c0, 0 },
}, timing2[][2] = {
	{ 0xfc0a2304, 0 }, { 0xfc0a230c, 0 }, { 0xfc0a2320, 0x267025c }, { 0xfc0a2324, 0x6590267 }, { 0xfc0a2338, 0x3fdc3ffe }, { 0xfc0a233c, 0x3fdc3ffe }, { 0xfc0a2340, 0 }, { 0xfc0a2344, 0x1f9025c },
	{ 0xfc0a2348, 0 }, { 0xfc0a234c, 0x1f9025c }, { 0xfc0a2350, 0 }, { 0xfc0a2354, 0x1f9025c }, { 0xfc0a2358, 0x3fdc3ffe }, { 0xfc0a235c, 0x3fdc3ffe }, { 0xfc0a2378, 0x1c }, { 0xfc0a237c, 0x1f70259 },
	{ 0xfc0a23bc, 0x25c0000 }, { 0xfc0a2c14, 1 }, { 0xfc0a2c1c, 0 }, { 0xfc0a2c20, 0x3ffe3ffe }, { 0xfc0a2c44, 0x3ffe3ffe }, { 0xfc0a2c4c, 0 },
};

#define SET(list) for (unsigned int i = 0; i < sizeof(list) / sizeof(list[0]); i++) wr(list[i][0], list[i][1])
static void arm(int again)
{
	if (again)
		SET(timing);
	SET(start_table);
	wr(0xfc080104, 0x10);
	wr(0xfc080108, rd(0xfc080108) | 0x10);
	if (again)
		SET(timing2);
}

static void disarm(void)
{
	wr(0xfc080108, rd(0xfc080108) & ~0x10u);
	for (unsigned int i = 0; i < 6; i++)
		wr(start_table[i][0], 0);
}
