#ifndef CONTAINER_H
#define CONTAINER_H

#include <sys/types.h>

#include "protocol.h"

/* What the new process needs. Everything is prepared before the clone, because
 * the supervisor has threads: the child must not call malloc or stdio. */
struct launch {
	const struct request *req;
	char *argv[ARGS_MAX / 2 + 1];
	int log_fd;    /* becomes stdout and stderr */
	int gate_fd;   /* read end: opens once limits are in place */
	int report_fd; /* write end: a struct launch_error, or closed by exec */
	int cgroup_fd; /* start inside this cgroup, or -1 */
	const char *layer; /* mount point for the writable layer, or NULL */
	char layer_opts[64];
	char overlay_opts[PATH_MAX + 64];
};

/* One more program inside a container that is already running. */
struct entry {
	char *argv[ARGS_MAX / 2 + 1];
	int io[3];     /* the caller's stdin, stdout and stderr */
	int report_fd;
	int pidfd;     /* the container's init */
	int cgroup_fd;
	int nice, cpu;
};

struct launch_error {
	int err;
	char step[60];
};

/* Clones the container's init. It waits on gate_fd before doing anything. */
pid_t container_clone(const struct launch *l);

/* Returns a helper process that exits with the program's exit code. Killing the
 * helper kills the program. */
pid_t container_enter(const struct entry *e);

#endif
