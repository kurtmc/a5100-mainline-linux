/*
 * What Sony's software runs at a given moment: at each freeze, every held processor writes down what it was doing. tools/live_profile.py reads it.
 * Only loader.c fills this, the rest needs the size. Sony's camera program and its kernel are both in kernel memory, so the calls can be read from the stack.
 */
#define PROFILE_LOG	0x90fe8000u	/* behind the register shots, up to the staged kernel */
#define PROFILE_SIZE	0x18000u
#define PROFILE_MAGIC	0x464f5250u
#define PROFILE_CALLS	12
#define PROFILE_TASKS	48
struct profile_entry { unsigned int at, cpu, psr, task, pc, lr, r0, r4, call[PROFILE_CALLS]; };	/* at: us after the last sync, bit 31: in the second half. call: words on the stack that look like code */
struct profile {
	unsigned int magic, count, lost, tasks;
	struct { unsigned int task, comm[4]; } name[PROFILE_TASKS];
	struct profile_entry entry[(PROFILE_SIZE - 16 - 20 * PROFILE_TASKS) / sizeof(struct profile_entry)];
};
_Static_assert(sizeof(struct profile) <= PROFILE_SIZE, "the profile is too large");
#define PROFILE_MAX	(sizeof(((struct profile *)0)->entry) / sizeof(struct profile_entry))
