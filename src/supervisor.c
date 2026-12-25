/*
 * The supervisor: one thread, one epoll loop, no signal handlers.
 *
 * Signals arrive through a signalfd like any other event, so container records
 * are only ever touched from this thread and need no lock. Waiting is always a
 * deadline or a descriptor, never a sleep, so one client cannot hold up another.
 *
 * A container is finished when two things have happened, in either order: its
 * init was reaped, and its last output reached the disk.
 */
#define _GNU_SOURCE
#include "supervisor.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "container.h"
#include "limits.h"
#include "logpipe.h"
#include "protocol.h"

#define STOP_GRACE_MS 2000
#define MIB (1024.0 * 1024.0)

struct container {
	struct log_stream log; /* first, so a stream pointer is a container pointer */
	struct container *next;
	char id[MC_ID_LEN];
	pid_t pid;
	int64_t started_ms, ended_ms;
	dev_t root_dev;
	ino_t root_ino;
	uint64_t soft_bytes, hard_bytes;
	enum enforcer enforcer;
	struct usage usage;
	int reaped, drained, wait_status;
	int stop_requested;
	int64_t kill_at_ms; /* 0 when no stop is pending */
	int run_client;     /* waiting for our exit status, or -1 */
	int overlay, nice, cpu;
};

/* An `exec` in progress. */
struct session {
	struct session *next;
	pid_t helper;
	int client; /* -1 once the client has gone */
};

static struct {
	int epoll, listener, signals, drained[2], module, cgroups;
	int stopping;
	struct container *containers;
	struct session *sessions;
	struct logpipe logs;
} S;

static int64_t now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

const char *state_dir(void)
{
	const char *dir = getenv("MICROCRATE_DIR");
	return dir && *dir ? dir : "/run/microcrate";
}

int socket_path(char *buf, unsigned long len)
{
	int n = snprintf(buf, len, "%s/control.sock", state_dir());
	return n > 0 && (unsigned long)n < len ? 0 : -1;
}

/* ---- replies ---- */

static int watch(int fd)
{
	struct epoll_event e = { .events = EPOLLIN, .data.fd = fd };
	return epoll_ctl(S.epoll, EPOLL_CTL_ADD, fd, &e);
}

static void send_reply(int client, struct reply *r, int pass_fd)
{
	struct iovec iov = { r, offsetof(struct reply, text) + strlen(r->text) + 1 };
	union { char buf[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } ctl = { 0 };
	struct msghdr m = { .msg_iov = &iov, .msg_iovlen = 1 };

	if (pass_fd >= 0) {
		m.msg_control = ctl.buf;
		m.msg_controllen = sizeof(ctl.buf);
		struct cmsghdr *c = CMSG_FIRSTHDR(&m);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(int));
		memcpy(CMSG_DATA(c), &pass_fd, sizeof(int));
	}
	/* A client that left or stopped reading is not our problem. */
	(void)!sendmsg(client, &m, MSG_NOSIGNAL | MSG_DONTWAIT);
}

__attribute__((format(printf, 4, 5)))
static void answer(int client, int status, int final, const char *fmt, ...)
{
	struct reply r = { .status = status, .final = (uint32_t)final };
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(r.text, sizeof(r.text), fmt, ap);
	va_end(ap);
	send_reply(client, &r, -1);
}

/* ---- container records ---- */

static int finished(const struct container *c)
{
	return c->reaped && c->drained;
}

static struct container *find(const char *id)
{
	for (struct container *c = S.containers; c; c = c->next)
		if (strcmp(c->id, id) == 0)
			return c;
	return NULL;
}

static void forget(struct container *gone)
{
	for (struct container **p = &S.containers; *p; p = &(*p)->next)
		if (*p == gone) {
			*p = gone->next;
			free(gone);
			return;
		}
}

static int exit_code(const struct container *c)
{
	return WIFEXITED(c->wait_status) ? WEXITSTATUS(c->wait_status)
					 : 128 + WTERMSIG(c->wait_status);
}

static const char *state_name(const struct container *c)
{
	if (!finished(c))
		return c->stop_requested ? "stopping" : "running";
	if (c->usage.killed) /* the limiter says so; we do not guess from SIGKILL */
		return "memory-limit";
	if (c->stop_requested)
		return "stopped";
	return WIFEXITED(c->wait_status) ? "exited" : "killed";
}

static void refresh_usage(struct container *c, int final)
{
	if (c->enforcer == ENFORCE_MODULE)
		module_usage(S.module, c->id, final, &c->usage);
	else if (S.cgroups)
		cgroup_usage(c->id, &c->usage);
}

static int open_log(const char *id, int flags)
{
	char path[PATH_MAX];

	if ((size_t)snprintf(path, sizeof(path), "%s/logs/%s.log", state_dir(), id) >= sizeof(path)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return open(path, flags | O_CLOEXEC | O_NOFOLLOW, 0600);
}

static void finish_if_done(struct container *c)
{
	if (!finished(c))
		return;

	c->ended_ms = now_ms();
	fprintf(stderr, "%s: %s, code %d\n", c->id, state_name(c), exit_code(c));
	if (c->log.lost)
		fprintf(stderr, "%s: %zu bytes of output could not be written\n", c->id, c->log.lost);

	if (c->run_client >= 0) {
		struct reply r = { .status = exit_code(c), .final = 1 };
		int log = open_log(c->id, O_RDONLY);

		snprintf(r.text, sizeof(r.text), "%s: %s, code %d", c->id, state_name(c), exit_code(c));
		send_reply(c->run_client, &r, log);
		if (log >= 0)
			close(log);
		close(c->run_client);
		c->run_client = -1;
	}
}

static void begin_stop(struct container *c)
{
	if (c->reaped || c->stop_requested)
		return;
	c->stop_requested = 1;
	c->kill_at_ms = now_ms() + STOP_GRACE_MS;
	kill(c->pid, SIGTERM); /* not reaped yet, so the pid cannot have been reused */
}

/* ---- start ---- */

static int valid_id(const char id[MC_ID_LEN])
{
	size_t n = strnlen(id, MC_ID_LEN);

	/* An id becomes a file name and a cgroup name. */
	return n > 0 && n < MC_ID_LEN && id[0] != '-' &&
	       strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == n;
}

static int valid_args(const struct request *r)
{
	return r->args_len > 0 && r->args_len <= ARGS_MAX && r->args[0] != '\0' &&
	       r->args[r->args_len - 1] == '\0';
}

static void split_args(struct request *r, char **argv)
{
	for (char *a = r->args; a < r->args + r->args_len; a += strlen(a) + 1)
		*argv++ = a;
}

/* Exec closes the report pipe without a word. Anything else sends the step that
 * failed, which this returns, with errno set. */
static const char *await_exec(int report, struct launch_error *e)
{
	ssize_t n;

	while ((n = read(report, e, sizeof(*e))) < 0 && errno == EINTR)
		;
	if (n != (ssize_t)sizeof(*e))
		return NULL;
	errno = e->err;
	return e->step;
}

static const char *check(struct request *r, struct stat *root)
{
	if (!valid_args(r))
		return "bad program arguments";
	if (strnlen(r->rootfs, PATH_MAX) == PATH_MAX || r->rootfs[0] != '/')
		return "bad rootfs path";
	if (r->nice < -20 || r->nice > 19 || r->cpu < -1 || r->cpu >= 1024 || r->enforcer > ENFORCE_NONE)
		return "option out of range";
	if (r->cpu_milli && (r->cpu_milli < 10 || r->cpu_milli > 1024000))
		return "option out of range";
	if (r->overlay && strpbrk(r->rootfs, ",:\\"))
		return "an overlay path cannot contain a comma, colon or backslash";
	if (r->hard_bytes == 0 || r->soft_bytes > r->hard_bytes)
		return "the soft limit must not exceed the hard limit";
	if (stat(r->rootfs, root) < 0 || !S_ISDIR(root->st_mode))
		return "rootfs is not a directory";

	struct stat host;
	if (stat("/", &host) == 0 && host.st_dev == root->st_dev && host.st_ino == root->st_ino)
		return "refusing to use the host's own root";

	struct container *c = find(r->id);
	if (c && !finished(c))
		return "a container with this id is still running";
	for (c = S.containers; c; c = c->next)
		if (!finished(c) && c->root_dev == root->st_dev && c->root_ino == root->st_ino &&
		    !(c->overlay && r->overlay))
			return "another container is using this rootfs";

	if (r->cpu_milli && !S.cgroups)
		return "a CPU cap needs cgroups, which are not available here";
	if (r->enforcer == ENFORCE_AUTO)
		r->enforcer = S.module >= 0 ? ENFORCE_MODULE : ENFORCE_CGROUP;
	/* Never start without the limit that was asked for. */
	if (r->enforcer == ENFORCE_MODULE && S.module < 0)
		return "the kernel module is not loaded";
	if (r->enforcer == ENFORCE_CGROUP && !S.cgroups)
		return "no way to limit memory here: load the module, or pass --enforcer none";
	return NULL;
}

static void close_if_open(int fd)
{
	if (fd >= 0)
		close(fd);
}

/* Returns the new container, or NULL with a message in `why`. */
static struct container *launch(struct request *r, char *why, size_t why_len)
{
	struct stat root;
	const char *problem = check(r, &root);
	if (problem) {
		snprintf(why, why_len, "%s", problem);
		return NULL;
	}

	struct container *c = calloc(1, sizeof(*c)), *old = find(r->id);
	struct launch *l = calloc(1, sizeof(*l));
	int out[2] = { -1, -1 }, gate[2] = { -1, -1 }, report[2] = { -1, -1 };
	int log = -1, cgroup = -1;
	pid_t pid = -1;
	const char *step = "allocate";

	if (!c || !l)
		goto fail;
	split_args(r, l->argv);

	step = "create pipes";
	if (pipe2(out, O_CLOEXEC) < 0 || pipe2(gate, O_CLOEXEC) < 0 || pipe2(report, O_CLOEXEC) < 0)
		goto fail;
	step = "create log file";
	if ((log = open_log(r->id, O_WRONLY | O_CREAT | O_TRUNC)) < 0)
		goto fail;
	step = "create cgroup";
	if (S.cgroups && (cgroup = cgroup_create(r, r->enforcer == ENFORCE_CGROUP)) < 0)
		goto fail;

	l->req = r;
	l->log_fd = out[1];
	l->gate_fd = gate[0];
	l->report_fd = report[1];
	l->cgroup_fd = cgroup;
	char layer[PATH_MAX];
	if (r->overlay) {
		snprintf(layer, sizeof(layer), "%s/layer", state_dir());
		l->layer = layer;
		/* The kernel module does not see files kept in memory, so cap them. */
		snprintf(l->layer_opts, sizeof(l->layer_opts), "mode=755,size=%" PRIu64, r->hard_bytes);
		snprintf(l->overlay_opts, sizeof(l->overlay_opts),
			 "lowerdir=%s,upperdir=upper,workdir=work", r->rootfs);
	}
	step = "clone";
	if ((pid = container_clone(l)) < 0)
		goto fail;
	close(gate[0]), gate[0] = -1;
	close(report[1]), report[1] = -1;
	close(out[1]), out[1] = -1; /* or the reader would never see end of file */

	step = "register with the kernel module";
	if (r->enforcer == ENFORCE_MODULE && module_watch(S.module, r, pid) < 0)
		goto fail;

	/* The limits are in place, so open the gate. */
	struct launch_error e;
	step = "start";
	if (write(gate[1], "", 1) != 1)
		goto fail;
	const char *failed = await_exec(report[0], &e);
	if (failed) {
		step = failed;
		goto fail;
	}

	strcpy(c->id, r->id);
	c->pid = pid;
	c->started_ms = now_ms();
	c->root_dev = root.st_dev;
	c->root_ino = root.st_ino;
	c->soft_bytes = r->soft_bytes;
	c->hard_bytes = r->hard_bytes;
	c->enforcer = r->enforcer;
	c->overlay = (int)r->overlay;
	c->nice = r->nice;
	c->cpu = r->cpu;
	c->run_client = -1;
	step = "start log thread";
	if (logpipe_attach(&S.logs, &c->log, out[0], log) < 0)
		goto fail;

	if (old)
		forget(old);
	c->next = S.containers;
	S.containers = c;
	close(gate[1]);
	close(report[0]);
	close_if_open(cgroup);
	free(l);
	return c;

fail:
	snprintf(why, why_len, "%s: %s", step, strerror(errno));
	if (pid > 0) {
		struct usage unused;

		kill(pid, SIGKILL);
		waitpid(pid, NULL, 0);
		if (r->enforcer == ENFORCE_MODULE)
			module_usage(S.module, r->id, 1, &unused);
	}
	for (int i = 0; i < 2; i++) {
		close_if_open(out[i]);
		close_if_open(gate[i]);
		close_if_open(report[i]);
	}
	close_if_open(log);
	if (cgroup >= 0) {
		close(cgroup);
		cgroup_remove(r->id);
	}
	free(l);
	free(c);
	return NULL;
}

/* ---- exec ---- */

/* Returns 0 if the session started, or -1 with a message in `why`. */
static int enter(int client, struct request *r, const int io[3], char *why, size_t why_len)
{
	struct container *c = find(r->id);
	const char *step = NULL;

	if (!c || c->reaped)
		step = "it is not running";
	else if (!valid_args(r))
		step = "bad program arguments";
	else if (io[0] < 0 || io[1] < 0 || io[2] < 0)
		step = "the client did not send its input and output";
	if (step) {
		snprintf(why, why_len, "%s", step);
		return -1;
	}

	struct session *s = calloc(1, sizeof(*s));
	struct entry *e = calloc(1, sizeof(*e));
	struct launch_error err;
	int report[2] = { -1, -1 };
	pid_t pid = -1;

	step = "allocate";
	if (!s || !e)
		goto fail;
	split_args(r, e->argv);
	memcpy(e->io, io, sizeof(e->io));
	e->nice = c->nice;
	e->cpu = c->cpu;
	e->cgroup_fd = e->pidfd = -1;
	step = "create pipe";
	if (pipe2(report, O_CLOEXEC) < 0)
		goto fail;
	e->report_fd = report[1];
	step = "open the container"; /* not reaped yet, so the pid is still its own */
	if ((e->pidfd = (int)syscall(SYS_pidfd_open, c->pid, 0)) < 0 ||
	    (S.cgroups && (e->cgroup_fd = cgroup_open(c->id)) < 0))
		goto fail;
	step = "clone";
	if ((pid = container_enter(e)) < 0)
		goto fail;
	close(report[1]), report[1] = -1;
	if ((step = await_exec(report[0], &err)))
		goto fail;

	/* If the client goes away, so does its program. */
	step = "watch the client";
	if (watch(client) < 0)
		goto fail;
	s->helper = pid;
	s->client = client;
	s->next = S.sessions;
	S.sessions = s;
	close(report[0]);
	close(e->pidfd);
	close_if_open(e->cgroup_fd);
	free(e);
	return 0;

fail:
	snprintf(why, why_len, "%s: %s", step, strerror(errno));
	if (pid > 0) {
		kill(pid, SIGKILL);
		waitpid(pid, NULL, 0);
	}
	close_if_open(report[0]);
	close_if_open(report[1]);
	if (e) {
		close_if_open(e->pidfd);
		close_if_open(e->cgroup_fd);
	}
	free(e);
	free(s);
	return -1;
}

static void end_session(pid_t helper, int status)
{
	for (struct session **p = &S.sessions; *p; p = &(*p)->next) {
		struct session *s = *p;

		if (s->helper != helper)
			continue;
		if (s->client >= 0) {
			answer(s->client, WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status),
			       1, "%s", "");
			close(s->client);
		}
		*p = s->next;
		free(s);
		return;
	}
}

/* Returns 1 if this descriptor belonged to an `exec` client, which has left. */
static int client_left(int client)
{
	for (struct session *s = S.sessions; s; s = s->next)
		if (s->client == client) {
			close(client);
			s->client = -1;
			kill(s->helper, SIGKILL);
			return 1;
		}
	return 0;
}

/* ---- commands ---- */

static void list(int client)
{
	static const char *const names[] = { "auto", "module", "cgroup", "none" };
	struct reply r = { .final = 1 };
	size_t used = 0;

#define ADD(...) \
	do { \
		int n_ = snprintf(r.text + used, sizeof(r.text) - used, __VA_ARGS__); \
		used = n_ < 0 || used + (size_t)n_ >= sizeof(r.text) ? sizeof(r.text) - 1 : used + (size_t)n_; \
	} while (0)

	ADD("%-16s %-8s %-13s %-5s %8s %8s %8s %8s  %s", "ID", "PID", "STATE", "CODE",
	    "AGE", "MEM", "PEAK", "LIMIT", "ENFORCER");
	for (struct container *c = S.containers; c; c = c->next) {
		char code[8] = "-";
		int done = finished(c);

		if (!c->reaped)
			refresh_usage(c, 0);
		if (done)
			snprintf(code, sizeof(code), "%d", exit_code(c));
		ADD("\n%-16s %-8d %-13s %-5s %7.1fs %7.1fM %7.1fM %7.1fM  %s", c->id, c->pid,
		    state_name(c), code, (double)((done ? c->ended_ms : now_ms()) - c->started_ms) / 1000.0,
		    c->reaped ? 0.0 : (double)c->usage.bytes / MIB, (double)c->usage.peak / MIB,
		    (double)c->hard_bytes / MIB, names[c->enforcer]);
	}
#undef ADD
	send_reply(client, &r, -1);
}

/* Returns 1 if the connection must stay open. */
static int handle(int client, struct request *r, const int io[3])
{
	struct container *c;
	char why[256];

	if (r->command == CMD_PS) {
		list(client);
		return 0;
	}
	if (!valid_id(r->id)) {
		answer(client, 1, 1, "an id needs 1 to %d letters, digits, - or _", MC_ID_LEN - 1);
		return 0;
	}

	switch (r->command) {
	case CMD_START:
	case CMD_RUN:
		if (S.stopping) {
			answer(client, 1, 1, "the supervisor is shutting down");
			return 0;
		}
		c = launch(r, why, sizeof(why));
		if (!c) {
			answer(client, 1, 1, "cannot start %s: %s", r->id, why);
			return 0;
		}
		fprintf(stderr, "%s: started, pid %d\n", c->id, c->pid);
		answer(client, 0, r->command == CMD_START, "%s: started, pid %d", c->id, c->pid);
		if (r->command == CMD_START)
			return 0;
		c->run_client = client;
		return 1;
	case CMD_EXEC:
		if (enter(client, r, io, why, sizeof(why)) < 0) {
			answer(client, 1, 1, "cannot exec in %s: %s", r->id, why);
			return 0;
		}
		return 1;
	case CMD_STOP:
		c = find(r->id);
		if (!c) {
			answer(client, 1, 1, "no container called %s", r->id);
		} else if (c->reaped) {
			answer(client, 0, 1, "%s: already %s", c->id, state_name(c));
		} else {
			begin_stop(c);
			answer(client, 0, 1, "%s: stopping", c->id);
		}
		return 0;
	case CMD_LOGS: {
		struct reply ok = { .final = 1 };
		int log = find(r->id) ? open_log(r->id, O_RDONLY) : -1;

		if (log < 0) {
			answer(client, 1, 1, "no logs for %s", r->id);
			return 0;
		}
		send_reply(client, &ok, log);
		close(log);
		return 0;
	}
	default:
		answer(client, 1, 1, "unknown command");
		return 0;
	}
}

/* ---- events ---- */

static void on_connect(void)
{
	int client = accept4(S.listener, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (client >= 0 && watch(client) < 0)
		close(client);
}

static void on_client(int client)
{
	static struct request r;
	union { char buf[CMSG_SPACE(3 * sizeof(int))]; struct cmsghdr align; } ctl;
	struct iovec iov = { &r, sizeof(r) };
	struct msghdr m = {
		.msg_iov = &iov, .msg_iovlen = 1, .msg_control = ctl.buf,
		/* CMSG_LEN, not CMSG_SPACE: the padding has room for a fourth descriptor. */
		.msg_controllen = CMSG_LEN(3 * sizeof(int)),
	};
	int io[3] = { -1, -1, -1 };

	if (client_left(client))
		return;
	ssize_t n = recvmsg(client, &m, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
	struct cmsghdr *c = n > 0 ? CMSG_FIRSTHDR(&m) : NULL;

	if (c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
		memcpy(io, CMSG_DATA(c), c->cmsg_len - CMSG_LEN(0));
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return;
	epoll_ctl(S.epoll, EPOLL_CTL_DEL, client, NULL);
	if (n != (ssize_t)sizeof(r)) {
		if (n > 0)
			answer(client, 1, 1, "malformed request");
		close(client);
	} else if (!handle(client, &r, io)) {
		close(client);
	}
	for (int i = 0; i < 3; i++)
		close_if_open(io[i]);
}

static void reap(void)
{
	int status;
	pid_t pid;

	/* Signals of one kind merge, so one SIGCHLD can mean several exits. */
	while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
		end_session(pid, status);
		for (struct container *c = S.containers; c; c = c->next)
			if (c->pid == pid && !c->reaped) {
				c->reaped = 1;
				c->wait_status = status;
				c->kill_at_ms = 0;
				refresh_usage(c, 1);
				if (S.cgroups)
					cgroup_remove(c->id);
				finish_if_done(c);
				break;
			}
	}
}

static void on_signal(void)
{
	struct signalfd_siginfo si;

	while (read(S.signals, &si, sizeof(si)) == sizeof(si)) {
		if (si.ssi_signo == SIGCHLD) {
			reap();
			continue;
		}
		fprintf(stderr, S.stopping ? "killing containers\n" : "shutting down\n");
		for (struct container *c = S.containers; c; c = c->next) {
			begin_stop(c);
			if (S.stopping && !c->reaped) /* asked twice: stop waiting */
				kill(c->pid, SIGKILL);
		}
		S.stopping = 1;
	}
}

static void on_drained(void)
{
	struct log_stream *s;

	if (read(S.drained[0], &s, sizeof(s)) != sizeof(s))
		return;
	struct container *c = (struct container *)s;
	pthread_join(s->reader, NULL);
	c->drained = 1;
	finish_if_done(c);
}

/* Kills containers past their grace period and returns the wait for the next. */
static int run_deadlines(void)
{
	int64_t now = now_ms(), next = -1;

	for (struct container *c = S.containers; c; c = c->next) {
		if (!c->kill_at_ms)
			continue;
		if (c->kill_at_ms <= now) {
			fprintf(stderr, "%s: did not stop in time, killing it\n", c->id);
			c->kill_at_ms = 0;
			kill(c->pid, SIGKILL);
		} else if (next < 0 || c->kill_at_ms - now < next) {
			next = c->kill_at_ms - now;
		}
	}
	return (int)next;
}

static int all_finished(void)
{
	for (struct container *c = S.containers; c; c = c->next)
		if (!finished(c))
			return 0;
	return S.sessions == NULL;
}

/* ---- setup ---- */

static int listen_on_socket(void)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX };

	if (socket_path(addr.sun_path, sizeof(addr.sun_path)) < 0) {
		errno = ENAMETOOLONG;
		return -1;
	}
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0)
		return -1;
	unlink(addr.sun_path); /* we hold the lock, so this one is stale */
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 32) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int die(const char *what)
{
	perror(what);
	return 1;
}

int supervisor_main(void)
{
	char path[PATH_MAX];
	sigset_t set;

	if (geteuid() != 0) {
		fprintf(stderr, "the supervisor needs root\n");
		return 1;
	}
	umask(022);
	/* Only root may enter this directory, and so reach the socket. */
	if ((mkdir(state_dir(), 0700) < 0 && errno != EEXIST) || chmod(state_dir(), 0700) < 0)
		return die(state_dir());
	snprintf(path, sizeof(path), "%s/logs", state_dir());
	if (mkdir(path, 0700) < 0 && errno != EEXIST)
		return die(path);
	snprintf(path, sizeof(path), "%s/layer", state_dir());
	if (mkdir(path, 0700) < 0 && errno != EEXIST)
		return die(path);
	snprintf(path, sizeof(path), "%s/lock", state_dir());
	int lock = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) < 0) {
		fprintf(stderr, "another supervisor is already running\n");
		return 1;
	}

	/* Before any thread exists, so that every thread inherits it. */
	sigemptyset(&set);
	sigaddset(&set, SIGCHLD);
	sigaddset(&set, SIGINT);
	sigaddset(&set, SIGTERM);
	sigprocmask(SIG_BLOCK, &set, NULL);
	signal(SIGPIPE, SIG_IGN);

	if ((S.signals = signalfd(-1, &set, SFD_CLOEXEC | SFD_NONBLOCK)) < 0)
		return die("signalfd");
	if ((S.epoll = epoll_create1(EPOLL_CLOEXEC)) < 0)
		return die("epoll");
	if (pipe2(S.drained, O_CLOEXEC) < 0)
		return die("pipe");
	if (logpipe_open(&S.logs, S.drained[1]) < 0)
		return die("log thread");
	if ((S.listener = listen_on_socket()) < 0)
		return die("control socket");
	if (watch(S.listener) < 0 || watch(S.signals) < 0 || watch(S.drained[0]) < 0)
		return die("epoll_ctl");
	S.module = module_open();
	S.cgroups = cgroup_setup() == 0;
	fprintf(stderr, "ready: kernel module %s, cgroups %s, state in %s\n",
		S.module >= 0 ? "yes" : "no", S.cgroups ? "yes" : "no", state_dir());

	while (!S.stopping || !all_finished()) {
		struct epoll_event ev[16];
		int n = epoll_wait(S.epoll, ev, 16, run_deadlines());

		for (int i = 0; i < n; i++) {
			int fd = ev[i].data.fd;

			if (fd == S.listener)
				on_connect();
			else if (fd == S.signals)
				on_signal();
			else if (fd == S.drained[0])
				on_drained();
			else
				on_client(fd);
		}
	}

	logpipe_close(&S.logs);
	while (S.containers)
		forget(S.containers);
	if (S.cgroups)
		cgroup_teardown();
	close_if_open(S.module);
	socket_path(path, sizeof(path));
	unlink(path);
	fprintf(stderr, "stopped cleanly\n");
	return 0;
}
