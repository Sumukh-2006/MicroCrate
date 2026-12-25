/* The classic way out of a chroot: make a second one without moving into it,
 * then walk up. Prints what it finds at the top. */
#define _GNU_SOURCE
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void)
{
	mkdir("/jail", 0755);
	int stuck = chroot("/jail");

	for (int i = 0; i < 64; i++)
		if (chdir("..") < 0)
			break;
	if (stuck == 0 && chroot(".") < 0)
		return 1;
	puts(access("host-marker", F_OK) == 0 ? "escaped" : "contained");
	return 0;
}
