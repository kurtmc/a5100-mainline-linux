#pragma once
/* What a photo's file says about it: camera, time, light, and the photo itself in small (exif_small). The time is UTC and says so. It is left out if the clock was never set. */
struct exif {
	unsigned char byte[512];
	unsigned int size;		/* 0: no details */
	unsigned int entry, data;	/* where the next ones go */
	unsigned int next;		/* where the place of the second list goes, the one about the small picture */
	const unsigned char *small;	/* a JPEG file, or 0 */
	unsigned int small_size;
};

static void exif_put(unsigned char *to, unsigned int value, int bytes)
{
	for (int i = 0; i < bytes; i++)
		to[i] = value >> 8 * i;
}

static void exif_add(struct exif *e, unsigned int tag, unsigned int type, unsigned int count, unsigned int value)
{
	exif_put(e->byte + e->entry, tag, 2);
	exif_put(e->byte + e->entry + 2, type, 2);
	exif_put(e->byte + e->entry + 4, count, 4);
	exif_put(e->byte + e->entry + 8, value, 4);
	e->entry += 12;
}

/* Text of four characters or more. */
static void exif_text(struct exif *e, unsigned int tag, const char *text)
{
	unsigned int size = strlen(text) + 1;

	exif_add(e, tag, 2, size, e->data);
	memcpy(e->byte + e->data, text, size);
	e->data += (size + 1) & ~1u;
}

static void exif_digits(char *to, unsigned int value, int digits)
{
	while (digits--) {
		to[digits] = '0' + value % 10;
		value /= 10;
	}
}

/* seconds since 1970 to "2026:12:29 07:41:00", with the days of a year counted from 1 March */
static void exif_date(char *to, unsigned int seconds)
{
	unsigned int days = seconds / 86400 + 719468, rest = seconds % 86400, era = days / 146097, day = days % 146097;
	unsigned int year = (day - day / 1460 + day / 36524 - day / 146096) / 365, left = day - (365 * year + year / 4 - year / 100), month = (5 * left + 2) / 153;

	memcpy(to, "0000:00:00 00:00:00", 20);
	exif_digits(to, year + 400 * era + (month > 9), 4);
	exif_digits(to + 5, month > 9 ? month - 9 : month + 3, 2);
	exif_digits(to + 8, left - (153 * month + 2) / 5 + 1, 2);
	exif_digits(to + 11, rest / 3600, 2);
	exif_digits(to + 14, rest / 60 % 60, 2);
	exif_digits(to + 17, rest % 60, 2);
}

/* seconds: the clock. us, iso: 0 if they are not known. */
static void exif_make(struct exif *e, unsigned int seconds, unsigned int us, unsigned int iso)
{
	int dated = seconds > 1600000000;
	unsigned int first = 4 + dated, second = 1 + !!us + !!iso + 2 * dated, at = 8 + 2 + 12 * first + 4;
	char date[20];

	memset(e, 0, sizeof(*e));
	memcpy(e->byte, "II*\0\10\0\0\0", 8);
	exif_put(e->byte + 8, first, 2);
	exif_put(e->byte + at, second, 2);
	e->entry = 10;
	e->next = 10 + 12 * first;
	e->data = at + 2 + 12 * second + 4;
	exif_date(date, seconds);
	exif_text(e, 0x10f, "SONY");
	exif_text(e, 0x110, "ILCE-5100");
	exif_text(e, 0x131, "mainline Linux");
	if (dated)
		exif_text(e, 0x132, date);
	exif_add(e, 0x8769, 4, 1, at);
	e->entry = at + 2;
	if (us) {
		exif_add(e, 0x829a, 5, 1, e->data);
		exif_put(e->byte + e->data, us, 4);
		exif_put(e->byte + e->data + 4, 1000000, 4);
		e->data += 8;
	}
	if (iso)
		exif_add(e, 0x8827, 3, 1, iso);
	exif_add(e, 0x9000, 7, 4, 0x30333230);
	if (dated) {
		exif_text(e, 0x9003, date);
		exif_text(e, 0x9011, "+00:00");
	}
	e->size = e->data;
}

/* Add the photo in small, a JPEG file of its own. Programs that show many photos take it instead of the whole one. The file has room for about 64000 bytes in total. */
static void exif_small(struct exif *e, const unsigned char *jpeg, unsigned int size)
{
	unsigned int at = e->size;

	if (!e->size || !size || size > 60000 || e->size + 42 > sizeof(e->byte))
		return;
	exif_put(e->byte + e->next, at, 4);
	exif_put(e->byte + at, 3, 2);
	e->entry = at + 2;
	exif_add(e, 0x103, 3, 1, 6);
	exif_add(e, 0x201, 4, 1, at + 42);
	exif_add(e, 0x202, 4, 1, size);
	e->size = at + 42;
	e->small = jpeg;
	e->small_size = size;
}
