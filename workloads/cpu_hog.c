/* Burns CPU for a fixed time and reports how much work it got done.
 * Usage: cpu_hog [seconds]
 *
 * Comparing finish times would say nothing: the run lasts equally long at any
 * priority. The amount of work is what the scheduler decides. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
	double seconds = argc > 1 ? atof(argv[1]) : 10, end = now() + seconds;
	volatile uint64_t x = 1;
	uint64_t rounds = 0;

	while (now() < end) {
		for (int i = 0; i < 10000; i++)
			x = x * 1664525u + 1013904223u;
		rounds++;
	}
	printf("work=%llu\n", (unsigned long long)rounds);
	return 0;
}
