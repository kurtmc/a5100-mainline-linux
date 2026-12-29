/*
 * Four threads that all ask Android for its service manager: android_race LIBRARY ROUNDS, inside Android. With Waydroid's libhidlbase.so it crashes at once, see android_fixes.py.
 * clang --target=armv7a-linux-androideabi33 -mcpu=cortex-a5 -mfpu=vfpv3-d16 -fno-strict-aliasing -o android_race android_race.c
 */
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

enum { THREADS = 4 };
static void (*get)(void **out, int host);	/* returns an sp<IServiceManager> */
static void (*release)(void *object, const void *owner);	/* RefBase::decStrong */
static volatile int ready;
static int rounds;

static void *work(void *unused)
{
	__sync_fetch_and_add(&ready, 1);
	while (ready < THREADS)
		;
	for (int i = 0; i < rounds; i++) {
		void *found = NULL;

		get(&found, 0);
		if (found)
			release((char *)found + ((long **)found)[0][-3], &found);	/* RefBase is a virtual base class: its place is before the table of functions */
	}
	return NULL;
}

int main(int argc, char **argv)
{
	void *library = argc == 3 ? dlopen(argv[1], RTLD_NOW) : NULL, *utils = dlopen("libutils.so", RTLD_NOW), *found = NULL;
	pthread_t threads[THREADS];

	get = library ? dlsym(library, "_ZN7android8hardware24defaultServiceManager1_2Eb") : NULL;
	release = utils ? dlsym(utils, "_ZNK7android7RefBase9decStrongEPKv") : NULL;
	if (!get || !release)
		return printf("no such library or function\n"), 2;
	rounds = atoi(argv[2]);
	get(&found, 0);
	printf("service manager %s\n", found ? "found" : "NOT FOUND");
	fflush(stdout);
	for (int i = 0; i < THREADS; i++)
		pthread_create(&threads[i], NULL, work, NULL);
	for (int i = 0; i < THREADS; i++)
		pthread_join(threads[i], NULL);
	printf("%d calls from each of %d threads, no crash\n", rounds, THREADS);
	return !found;
}
