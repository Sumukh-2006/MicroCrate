/* Allocates and touches memory, step by step.
 * Usage: memory_hog [chunk_mib] [sleep_ms] [total_mib]
 * Without a total it never stops. With one, it holds the memory and waits. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	size_t chunk = argc > 1 ? strtoul(argv[1], NULL, 10) : 8;
	unsigned sleep_ms = argc > 2 ? (unsigned)atoi(argv[2]) : 1000;
	size_t total = argc > 3 ? strtoul(argv[3], NULL, 10) : 0, held = 0;

	while (!total || held < total) {
		char *p = malloc(chunk << 20);

		if (!p)
			return 1;
		memset(p, 'A', chunk << 20); /* untouched pages would not count */
		held += chunk;
		printf("holding %zu MiB\n", held);
		fflush(stdout);
		usleep(sleep_ms * 1000);
	}
	pause();
	return 0;
}
