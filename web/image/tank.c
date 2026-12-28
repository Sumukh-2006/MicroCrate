/* Holds as many MiB as the file /want says, and keeps following it. */
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define MAX 64
#define MIB (1 << 20)

int main(void)
{
	char *held = mmap(NULL, MAX * MIB, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	int have = 0;

	if (held == MAP_FAILED)
		return 1;
	for (;;) {
		FILE *f = fopen("/want", "r");
		int want = have;

		if (f) {
			if (fscanf(f, "%d", &want) != 1 || want < 0 || want > MAX)
				want = have;
			fclose(f);
		}
		if (have < want) { /* one at a time, so that you can watch it rise */
			memset(held + have++ * MIB, 'A', MIB); /* untouched pages would not count */
			usleep(20000);
			continue;
		}
		if (have > want)
			madvise(held + want * MIB, (have - want) * MIB, MADV_DONTNEED);
		have = want;
		usleep(40000);
	}
}
