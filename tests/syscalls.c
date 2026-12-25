/* Tries calls the filter must block, and one it must not break. Prints a word
 * for each surprise, or "filtered". */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/sched.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

static int ran;
static void *thread(void *arg) { ran = 1; return arg; }

#define EXPECT(name, err, call) \
	do { errno = 0; if ((call) != -1 || errno != (err)) { printf("%s ", name); bad = 1; } } while (0)

int main(void)
{
	pthread_t t;
	int bad = 0;

	/* These need no capability, so only the filter can stop them. */
	EXPECT("unshare", EPERM, syscall(SYS_unshare, CLONE_NEWUSER));
	EXPECT("keyctl", EPERM, syscall(SYS_keyctl, 0, -3, 1));
	EXPECT("io_uring", EPERM, syscall(SYS_io_uring_setup, 1, NULL));
	EXPECT("tiocsti", EPERM, ioctl(0, TIOCSTI, "x"));
	EXPECT("clone3", ENOSYS, syscall(SYS_clone3, NULL, 0));
	long pid = syscall(SYS_clone, CLONE_NEWUSER | SIGCHLD, 0, 0, 0, 0);
	if (pid == 0)
		_exit(0);
	if (pid > 0) {
		printf("clone ");
		bad = 1;
	}
	/* libc tries clone3 first and has to fall back. */
	if (pthread_create(&t, NULL, thread, NULL) || pthread_join(t, NULL) || !ran) {
		printf("threads ");
		bad = 1;
	}
	puts(bad ? "" : "filtered");
	return bad;
}
