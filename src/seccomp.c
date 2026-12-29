/*
 * The system call filter: a small BPF program the kernel runs on every call.
 *
 * It is a block list. Most entries already need a capability the container does
 * not have; blocking them as well keeps that kernel code out of reach if a bug
 * ever skips the check. Others, like user namespaces, need no capability at all
 * and are the usual first step of a kernel exploit.
 */
#include "seccomp.h"

#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/sched.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/syscall.h>

#if defined(__x86_64__)
#define ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define ARCH AUDIT_ARCH_AARCH64
#elif defined(__i386__)
#define ARCH AUDIT_ARCH_I386
#else
#error "add this architecture's AUDIT_ARCH value"
#endif

#define NAMESPACES (CLONE_NEWNS | CLONE_NEWCGROUP | CLONE_NEWUTS | CLONE_NEWIPC | \
		    CLONE_NEWUSER | CLONE_NEWPID | CLONE_NEWNET)

#define FIELD(f) ((unsigned)offsetof(struct seccomp_data, f)) /* low half: little endian */
#define LOAD(f) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, FIELD(f))
#define RETURN(what) BPF_STMT(BPF_RET | BPF_K, (what))
#define DENY(err) RETURN(SECCOMP_RET_ERRNO | (err))
/* Run the next instruction only if the test holds. */
#define IF(test, value) BPF_JUMP(BPF_JMP | (test) | BPF_K, (value), 0, 1)
#define SKIP_UNLESS_EQ(value, n) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (value), 0, (n))

static const int blocked[] = {
	/* namespaces and mounts */
	SYS_unshare, SYS_setns, SYS_mount, SYS_umount2, SYS_pivot_root, SYS_open_tree,
	SYS_move_mount, SYS_fsopen, SYS_fsconfig, SYS_fsmount, SYS_fspick, SYS_mount_setattr,
	/* loading code into the kernel */
	SYS_init_module, SYS_finit_module, SYS_delete_module, SYS_kexec_load,
#ifdef SYS_kexec_file_load /* 32-bit x86 has none */
	SYS_kexec_file_load,
#endif
	SYS_bpf,
	/* large attack surface, rarely needed */
	SYS_perf_event_open, SYS_userfaultfd, SYS_io_uring_setup, SYS_io_uring_enter,
	SYS_io_uring_register,
	/* not separated by namespaces */
	SYS_add_key, SYS_request_key, SYS_keyctl, SYS_open_by_handle_at,
	/* the whole machine */
	SYS_reboot, SYS_swapon, SYS_swapoff, SYS_acct, SYS_quotactl, SYS_syslog,
	SYS_settimeofday, SYS_clock_settime, SYS_adjtimex, SYS_clock_adjtime,
#ifdef __x86_64__
	SYS_iopl, SYS_ioperm,
#endif
#ifdef __i386__
	/* older and 64-bit-time versions of the calls above */
	SYS_iopl, SYS_ioperm, SYS_umount, SYS_stime, SYS_clock_settime64, SYS_clock_adjtime64,
#endif
};

int seccomp_install(void)
{
	struct sock_filter head[] = {
		/* Numbers mean different calls on different architectures. */
		LOAD(arch),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ARCH, 1, 0),
		RETURN(SECCOMP_RET_KILL_PROCESS),
		LOAD(nr),
#ifdef __x86_64__
		IF(BPF_JGE, 0x40000000), DENY(ENOSYS), /* x32: the same calls, other numbers */
#endif
		/* clone3 keeps its flags in memory, where a filter cannot look. "Not
		 * implemented" makes libc fall back to clone. */
		IF(BPF_JEQ, SYS_clone3), DENY(ENOSYS),
	};
	struct sock_filter tail[] = {
		SKIP_UNLESS_EQ(SYS_clone, 4),
		LOAD(args[0]),
		IF(BPF_JSET, NAMESPACES), DENY(EPERM),
		RETURN(SECCOMP_RET_ALLOW),
		/* Typing into someone else's terminal, such as the one behind `exec`. */
		SKIP_UNLESS_EQ(SYS_ioctl, 3),
		LOAD(args[1]),
		IF(BPF_JEQ, TIOCSTI), DENY(EPERM),
		RETURN(SECCOMP_RET_ALLOW),
	};
	enum { HEAD = sizeof(head) / sizeof(*head), TAIL = sizeof(tail) / sizeof(*tail),
	       BLOCKED = sizeof(blocked) / sizeof(*blocked) };
	struct sock_filter code[HEAD + 2 * BLOCKED + TAIL];
	unsigned short n = 0;

	for (int i = 0; i < HEAD; i++)
		code[n++] = head[i];
	for (int i = 0; i < BLOCKED; i++) {
		code[n++] = (struct sock_filter)IF(BPF_JEQ, (unsigned)blocked[i]);
		code[n++] = (struct sock_filter)DENY(EPERM);
	}
	for (int i = 0; i < TAIL; i++)
		code[n++] = tail[i];

	struct sock_fprog prog = { .len = n, .filter = code };
	return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0, 0);
}
