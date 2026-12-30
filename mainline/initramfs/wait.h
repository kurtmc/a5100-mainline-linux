#pragma once
/* Processes that share a number: sleep as long as it is "is", half a second at most, and tell the others that it is another one now. Looking every ms instead costs a twentieth of a core. */
static void sleep_while(volatile void *number, unsigned int is)
{
	long most[2] = { 0, 500000000 };

	syscall(__NR_futex, number, 0 /* FUTEX_WAIT */, is, most);
}
static void wake(volatile void *number) { syscall(__NR_futex, number, 1 /* FUTEX_WAKE */, 100); }
