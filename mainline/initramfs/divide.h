#pragma once
/* The camera's processor has no instruction for a division, and these programs have no library that does it. */
static unsigned int divide(unsigned int a, unsigned int b)
{
	unsigned int result = 0;

	for (int bit = 31; bit >= 0; bit--)
		if (a >> bit >= b) {
			a -= b << bit;
			result |= 1u << bit;
		}
	return result;
}
