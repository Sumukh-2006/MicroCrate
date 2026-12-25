#define _GNU_SOURCE
#include "container.h"
#include "seccomp.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/capability.h>
#include <linux/sched.h>
#include <net/if.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

#define REPORT_FD 3 /* where report_fd lives inside the container */

_Noreturn static void fail(const char *step)
{
	struct launch_error e = { .err = errno };

	strncpy(e.step, step, sizeof(e.step) - 1);
	if (write(REPORT_FD, &e, sizeof(e)) < 0)
		_exit(126);
	_exit(127);
}

#define TRY(call)                    \
	do {                         \
		if ((call) < 0)      \
			fail(#call); \
	} while (0)

/* pivot_root swaps the root mount itself. Unlike chroot, there is no old root
 * left to climb back to. */
static void enter_rootfs(const struct launch *l)
{
	const char *rootfs = l->req->rootfs;

	/* systemd marks / as shared. Without this, our mounts would copy
	 * themselves back to the host. */
	TRY(mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL));
	if (l->layer) {
		/* The writable layer is a tmpfs that only this mount namespace can
		 * see, so the kernel deletes it with the container. Nothing to clean
		 * up, even after a crash. */
		TRY(mount("tmpfs", l->layer, "tmpfs", MS_NOSUID | MS_NODEV, l->layer_opts));
		TRY(chdir(l->layer));
		TRY(mkdir("upper", 0755));
		TRY(mkdir("work", 0755));
		TRY(mkdir("root", 0755));
		TRY(mount("overlay", "root", "overlay", MS_NODEV, l->overlay_opts));
		rootfs = "root";
	} else {
		TRY(mount(rootfs, rootfs, NULL, MS_BIND | MS_REC, NULL)); /* must be a mount */
	}
	TRY(chdir(rootfs));
	TRY(syscall(SYS_pivot_root, ".", ".")); /* stacks the old root on top */
	TRY(umount2(".", MNT_DETACH));
	TRY(chdir("/"));
}

/* Mounted after the pivot, so a symlink in the image cannot aim outside it. */
static void mount_system_dirs(void)
{
	static const struct { const char *path; int minor; } nodes[] = {
		{ "/dev/null", 3 }, { "/dev/zero", 5 }, { "/dev/full", 7 },
		{ "/dev/random", 8 }, { "/dev/urandom", 9 },
	};
	static const char *const locked[] = {
		"/proc/sys", "/proc/sysrq-trigger", "/proc/irq", "/proc/bus",
	};
	const unsigned long safe = MS_NOSUID | MS_NODEV | MS_NOEXEC;

	mkdir("/proc", 0555);
	mkdir("/dev", 0755);
	TRY(mount("proc", "/proc", "proc", safe, NULL));
	TRY(mount("tmpfs", "/dev", "tmpfs", MS_NOSUID | MS_NOEXEC, "mode=755,size=64k"));

	umask(0);
	for (size_t i = 0; i < sizeof(nodes) / sizeof(*nodes); i++)
		TRY(mknod(nodes[i].path, S_IFCHR | 0666, makedev(1, nodes[i].minor)));
	umask(022);

	/* The container's root user is the host's root user, so file permissions
	 * alone would let it reboot the machine through sysrq-trigger. */
	for (size_t i = 0; i < sizeof(locked) / sizeof(*locked); i++) {
		if (mount(locked[i], locked[i], NULL, MS_BIND | MS_REC, NULL) < 0) {
			if (errno == ENOENT)
				continue;
			fail(locked[i]);
		}
		TRY(mount(NULL, locked[i], NULL, MS_BIND | MS_REMOUNT | MS_RDONLY | safe, NULL));
	}
	if (mount("/dev/null", "/proc/kcore", NULL, MS_BIND, NULL) < 0 && errno != ENOENT)
		fail("hide /proc/kcore");
}

static void raise_loopback(void)
{
	struct ifreq ifr = { .ifr_name = "lo", .ifr_flags = IFF_UP };
	int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);

	TRY(s);
	TRY(ioctl(s, SIOCSIFFLAGS, &ifr));
	close(s);
}

static void drop_privileges(void)
{
	const uint64_t keep = 1ULL << CAP_CHOWN | 1ULL << CAP_DAC_OVERRIDE |
			      1ULL << CAP_FOWNER | 1ULL << CAP_FSETID | 1ULL << CAP_KILL |
			      1ULL << CAP_SETGID | 1ULL << CAP_SETUID |
			      1ULL << CAP_NET_BIND_SERVICE;
	struct __user_cap_header_struct head = { .version = _LINUX_CAPABILITY_VERSION_3 };
	struct __user_cap_data_struct caps[2];

	/* The bounding set limits what any later exec can regain. */
	for (int c = 0; c < 64 && prctl(PR_CAPBSET_READ, c, 0, 0, 0) >= 0; c++)
		if (!(keep & 1ULL << c))
			TRY(prctl(PR_CAPBSET_DROP, c, 0, 0, 0));

	for (int i = 0; i < 2; i++) {
		caps[i].effective = caps[i].permitted = (uint32_t)(keep >> 32 * i);
		caps[i].inheritable = 0;
	}
	TRY(syscall(SYS_capset, &head, caps));
	TRY(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0));
	TRY(seccomp_install());
}

_Noreturn static void exec_program(char *const argv[])
{
	static char *const env[] = {
		"PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
		"HOME=/root", "TERM=dumb", NULL,
	};
	sigset_t none;

	/* Both survive exec, so put them back to normal. */
	signal(SIGPIPE, SIG_DFL);
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);

	execve(argv[0], argv, env);
	fail(argv[0]);
}

/*
 * PID 1 in the container. The kernel gives this process two special jobs:
 * adopting orphans, and ending the whole namespace when it exits. It also
 * ignores signals it has no handler for, which is why running the program itself
 * as PID 1 makes `stop` useless. So stay as a small init and pass signals on.
 */
_Noreturn static void run_init(pid_t main_pid, const sigset_t *all)
{
	for (;;) {
		int sig = sigwaitinfo(all, NULL);
		int status;
		pid_t pid;

		if (sig > 0 && sig != SIGCHLD)
			kill(main_pid, sig);
		while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
			if (pid == main_pid)
				_exit(WIFEXITED(status) ? WEXITSTATUS(status)
							: 128 + WTERMSIG(status));
	}
}

static void set_priority(int nice, int cpu)
{
	if (cpu >= 0) {
		cpu_set_t set;

		CPU_ZERO(&set);
		CPU_SET(cpu, &set);
		TRY(sched_setaffinity(0, sizeof(set), &set));
	}
	TRY(setpriority(PRIO_PROCESS, 0, nice));
}

static pid_t clone_into(uint64_t flags, int cgroup_fd)
{
	struct clone_args args = { .flags = flags, .exit_signal = SIGCHLD };

	if (cgroup_fd >= 0) {
		args.flags |= CLONE_INTO_CGROUP; /* never runs outside its limits */
		args.cgroup = (uint64_t)cgroup_fd;
	}
	return (pid_t)syscall(SYS_clone3, &args, sizeof(args));
}

_Noreturn static void container_main(const struct launch *l)
{
	const struct request *r = l->req;
	sigset_t all;
	char go;

	/* Die with the supervisor. The read covers the case where it is already
	 * gone: the gate closes without a byte. */
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	if (read(l->gate_fd, &go, 1) != 1)
		_exit(126);

	/* Move the descriptors we need to 0-3, then close the rest, so nothing of
	 * the supervisor's leaks in. All sources are above 3; see supervisor.c. */
	int null = open("/dev/null", O_RDONLY | O_CLOEXEC);
	if (dup3(l->report_fd, REPORT_FD, O_CLOEXEC) < 0)
		_exit(126);
	TRY(null);
	TRY(dup2(null, STDIN_FILENO));
	TRY(dup2(l->log_fd, STDOUT_FILENO));
	TRY(dup2(l->log_fd, STDERR_FILENO));
	TRY(syscall(SYS_close_range, REPORT_FD + 1, ~0U, 0));

	TRY(setsid());
	TRY(sethostname(r->id, strlen(r->id)));
	set_priority(r->nice, r->cpu);
	if (!r->host_net)
		raise_loopback();
	enter_rootfs(l);
	mount_system_dirs();
	drop_privileges();

	/* Block first: a blocked signal waits for sigwaitinfo, even for PID 1. */
	sigfillset(&all);
	sigprocmask(SIG_SETMASK, &all, NULL);

	/* A raw clone. fork() would take libc locks that one of the supervisor's
	 * threads may have been holding when we were copied. */
	long pid = syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0);
	TRY(pid);
	if (pid == 0)
		exec_program(l->argv);
	close(REPORT_FD);
	run_init((pid_t)pid, &all);
}

pid_t container_clone(const struct launch *l)
{
	pid_t pid = clone_into(CLONE_NEWPID | CLONE_NEWNS | CLONE_NEWUTS | CLONE_NEWIPC |
			       (l->req->host_net ? 0 : CLONE_NEWNET), l->cgroup_fd);
	if (pid == 0)
		container_main(l);
	return pid;
}

/*
 * Joining a PID namespace only affects children, so it takes two processes: a
 * helper that joins, and a child of the helper that is truly inside.
 */
_Noreturn static void helper_main(const struct entry *e)
{
	enum { PIDFD = REPORT_FD + 1, CGROUP };
	int status;

	/* The helper never calls exec, so nothing closes its copies of the
	 * supervisor's descriptors for us. Sources are above CGROUP. */
	if (dup3(e->report_fd, REPORT_FD, O_CLOEXEC) < 0)
		_exit(126);
	TRY(dup3(e->pidfd, PIDFD, O_CLOEXEC));
	if (e->cgroup_fd >= 0)
		TRY(dup3(e->cgroup_fd, CGROUP, O_CLOEXEC));
	else
		close(CGROUP);
	for (int i = 0; i < 3; i++)
		TRY(dup2(e->io[i], i));
	TRY(syscall(SYS_close_range, CGROUP + 1, ~0U, 0));

	TRY(setns(PIDFD, CLONE_NEWPID | CLONE_NEWNS | CLONE_NEWUTS | CLONE_NEWIPC | CLONE_NEWNET));
	pid_t pid = clone_into(0, e->cgroup_fd >= 0 ? CGROUP : -1);
	TRY(pid);
	if (pid == 0) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		TRY(setsid()); /* no controlling terminal */
		set_priority(e->nice, e->cpu);
		drop_privileges();
		exec_program(e->argv);
	}

	/* Let go of the caller's pipes, so they close when the program ends. */
	TRY(syscall(SYS_close_range, 0, ~0U, 0));
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			_exit(126);
	_exit(WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
}

pid_t container_enter(const struct entry *e)
{
	pid_t pid = clone_into(0, -1);
	if (pid == 0)
		helper_main(e);
	return pid;
}
