/* The command line: turns arguments into a request and prints the replies. */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "protocol.h"
#include "supervisor.h"

#define MIB (1024ULL * 1024ULL)

static volatile sig_atomic_t interrupted;

static void on_interrupt(int sig)
{
	(void)sig;
	interrupted = 1;
}

static int usage(void)
{
	fputs("usage:\n"
	      "  microcrate supervisor\n"
	      "  microcrate start <id> <rootfs> <program> [options] [-- args...]\n"
	      "  microcrate run   <id> <rootfs> <program> [options] [-- args...]\n"
	      "  microcrate exec  <id> <program> [-- args...]\n"
	      "  microcrate ps\n"
	      "  microcrate logs <id>\n"
	      "  microcrate stop <id>\n"
	      "\noptions:\n"
	      "  --soft-mib N   warn above this much memory (default 40)\n"
	      "  --hard-mib N   kill above this much memory (default 64)\n"
	      "  --enforcer E   auto, module, cgroup or none (default auto)\n"
	      "  --nice N       CPU priority, -20 to 19 (default 0)\n"
	      "  --cpu N        stay on one CPU\n"
	      "  --cpus N       use at most this much CPU time, such as 0.5\n"
	      "  --overlay      share the rootfs; changes are dropped at exit\n"
	      "  --host-net     share the host's network\n", stderr);
	return 2;
}

static int number(const char *text, long min, long max, long *out)
{
	char *end;

	errno = 0;
	*out = strtol(text, &end, 10);
	return errno || end == text || *end || *out < min || *out > max ? -1 : 0;
}

static int cpus(const char *text, uint32_t *milli)
{
	char *end;
	double n = strtod(text, &end);

	if (end == text || *end || !(n >= 0.01 && n <= 1024))
		return -1;
	*milli = (uint32_t)(n * 1000 + 0.5);
	return 0;
}

static int add_arg(struct request *r, const char *arg)
{
	size_t len = strlen(arg) + 1;

	if (len > ARGS_MAX - r->args_len)
		return -1;
	memcpy(r->args + r->args_len, arg, len);
	r->args_len += (uint32_t)len;
	return 0;
}

/* argv: <program> [-- args...] */
static int parse_exec(struct request *r, int argc, char **argv)
{
	if (argv[0][0] != '/' || (argc > 1 && strcmp(argv[1], "--") != 0))
		return usage();
	for (int i = 0; i < argc; i++)
		if (i != 1 && add_arg(r, argv[i]) < 0) {
			fprintf(stderr, "too many arguments\n");
			return 2;
		}
	return 0;
}

/* argv: <id> <rootfs> <program> [options] [-- args...] */
static int parse_start(struct request *r, int argc, char **argv)
{
	static const char *const enforcers[] = { "auto", "module", "cgroup", "none" };
	long soft = -1, hard = 64, n;

	r->cpu = -1;
	if (argc < 3)
		return usage();
	if (!realpath(argv[1], r->rootfs)) {
		fprintf(stderr, "%s: %s\n", argv[1], strerror(errno));
		return 1;
	}
	if (argv[2][0] != '/') {
		fprintf(stderr, "give the program's full path inside the rootfs, such as /bin/sh\n");
		return 2;
	}
	if (add_arg(r, argv[2]) < 0)
		return usage();

	for (int i = 3; i < argc; i++) {
		const char *opt = argv[i], *value = i + 1 < argc ? argv[i + 1] : "";

		if (strcmp(opt, "--") == 0) {
			while (++i < argc)
				if (add_arg(r, argv[i]) < 0) {
					fprintf(stderr, "too many arguments\n");
					return 2;
				}
			break;
		}
		if (strcmp(opt, "--host-net") == 0) {
			r->host_net = 1;
			continue;
		}
		if (strcmp(opt, "--overlay") == 0) {
			r->overlay = 1;
			continue;
		}
		i++;
		if (strcmp(opt, "--soft-mib") == 0 && number(value, 1, 1L << 30, &n) == 0) {
			soft = n;
		} else if (strcmp(opt, "--hard-mib") == 0 && number(value, 1, 1L << 30, &n) == 0) {
			hard = n;
		} else if (strcmp(opt, "--nice") == 0 && number(value, -20, 19, &n) == 0) {
			r->nice = (int32_t)n;
		} else if (strcmp(opt, "--cpu") == 0 && number(value, 0, 1023, &n) == 0) {
			r->cpu = (int32_t)n;
		} else if (strcmp(opt, "--cpus") == 0 && cpus(value, &r->cpu_milli) == 0) {
			continue;
		} else if (strcmp(opt, "--enforcer") == 0) {
			uint32_t e = 0;
			while (e < 4 && strcmp(value, enforcers[e]))
				e++;
			if (e == 4) {
				fprintf(stderr, "unknown enforcer: %s\n", value);
				return 2;
			}
			r->enforcer = e;
		} else {
			fprintf(stderr, "bad option or value: %s %s\n", opt, value);
			return 2;
		}
	}
	if (soft < 0)
		soft = hard < 40 ? hard : 40;
	if (soft > hard) {
		fprintf(stderr, "the soft limit must not exceed the hard limit\n");
		return 2;
	}
	r->soft_bytes = (uint64_t)soft * MIB;
	r->hard_bytes = (uint64_t)hard * MIB;
	return 0;
}

static int send_request(const struct request *r)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);

	if (fd < 0 || socket_path(addr.sun_path, sizeof(addr.sun_path)) < 0 ||
	    connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		fprintf(stderr, "cannot reach the supervisor at %s: %s\n", state_dir(), strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	struct iovec iov = { (void *)(uintptr_t)r, sizeof(*r) };
	union { char buf[CMSG_SPACE(3 * sizeof(int))]; struct cmsghdr align; } ctl = { 0 };
	struct msghdr m = { .msg_iov = &iov, .msg_iovlen = 1 };

	if (r->command == CMD_EXEC) {
		const int io[3] = { STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO };

		m.msg_control = ctl.buf;
		m.msg_controllen = sizeof(ctl.buf);
		struct cmsghdr *c = CMSG_FIRSTHDR(&m);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(io));
		memcpy(CMSG_DATA(c), io, sizeof(io));
	}
	if (sendmsg(fd, &m, MSG_NOSIGNAL) != (ssize_t)sizeof(*r)) {
		perror("send");
		close(fd);
		return -1;
	}
	return fd;
}

static ssize_t receive(int fd, struct reply *r, int *passed)
{
	struct iovec iov = { r, sizeof(*r) };
	union { char buf[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } ctl;
	struct msghdr m = {
		.msg_iov = &iov, .msg_iovlen = 1, .msg_control = ctl.buf, .msg_controllen = sizeof(ctl.buf),
	};
	ssize_t n = recvmsg(fd, &m, MSG_CMSG_CLOEXEC);
	struct cmsghdr *c = n > 0 ? CMSG_FIRSTHDR(&m) : NULL;

	*passed = -1;
	if (c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
		memcpy(passed, CMSG_DATA(c), sizeof(int));
	return n;
}

static void print_file(int fd)
{
	char buf[65536];
	ssize_t n;

	while ((n = read(fd, buf, sizeof(buf))) > 0)
		if (fwrite(buf, 1, (size_t)n, stdout) != (size_t)n)
			break;
	close(fd);
}

static int talk(const struct request *req)
{
	static struct reply r;
	sigset_t blocked, open_mask;
	int fd = send_request(req), log;

	if (fd < 0)
		return 1;
	/* Signals may only land inside ppoll. Otherwise one could slip in just
	 * before we block, and be noticed far too late. */
	sigemptyset(&blocked);
	sigaddset(&blocked, SIGINT);
	sigaddset(&blocked, SIGTERM);
	sigprocmask(SIG_BLOCK, &blocked, &open_mask);
	for (;;) {
		struct pollfd ready = { .fd = fd, .events = POLLIN };

		if (ppoll(&ready, 1, NULL, &open_mask) < 0) {
			if (interrupted && req->command == CMD_EXEC) {
				close(fd); /* the supervisor ends the program */
				return 130;
			}
			if (interrupted) { /* Ctrl+C on `run` stops the container */
				static struct request stop = { .command = CMD_STOP };
				int s;

				interrupted = 0;
				memcpy(stop.id, req->id, sizeof(stop.id));
				if ((s = send_request(&stop)) >= 0)
					close(s);
			}
			continue;
		}
		ssize_t n = receive(fd, &r, &log);
		if (n <= 0) {
			fprintf(stderr, "lost the supervisor\n");
			return 1;
		}
		if (log >= 0)
			print_file(log);
		if (r.text[0]) /* keep program output clean: status goes to stderr */
			fprintf(req->command == CMD_RUN || r.status ? stderr : stdout, "%s\n", r.text);
		if (r.final)
			break;
	}
	close(fd);
	return r.status;
}

int main(int argc, char **argv)
{
	static struct request r;
	const char *cmd = argc > 1 ? argv[1] : "";
	int status;

	if (strcmp(cmd, "supervisor") == 0)
		return argc == 2 ? supervisor_main() : usage();
	if (strcmp(cmd, "ps") == 0 && argc == 2) {
		r.command = CMD_PS;
		return talk(&r);
	}
	if (argc < 3)
		return usage();
	if (strlen(argv[2]) >= sizeof(r.id)) {
		fprintf(stderr, "that id is too long\n");
		return 2;
	}
	strcpy(r.id, argv[2]);

	if (strcmp(cmd, "logs") == 0 && argc == 3) {
		r.command = CMD_LOGS;
	} else if (strcmp(cmd, "stop") == 0 && argc == 3) {
		r.command = CMD_STOP;
	} else if (strcmp(cmd, "start") == 0 || strcmp(cmd, "run") == 0) {
		if ((status = parse_start(&r, argc - 2, argv + 2)))
			return status;
		r.command = cmd[0] == 's' ? CMD_START : CMD_RUN;
	} else if (strcmp(cmd, "exec") == 0 && argc > 3) {
		if ((status = parse_exec(&r, argc - 3, argv + 3)))
			return status;
		r.command = CMD_EXEC;
	} else {
		return usage();
	}
	if (r.command == CMD_RUN || r.command == CMD_EXEC) {
		struct sigaction sa = { .sa_handler = on_interrupt }; /* no SA_RESTART */
		sigaction(SIGINT, &sa, NULL);
		sigaction(SIGTERM, &sa, NULL);
	}
	return talk(&r);
}
