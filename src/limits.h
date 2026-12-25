/* Two ways to hold a container to its memory limit: our kernel module, which
 * samples, and cgroup v2, which the kernel checks on every allocation. */
#ifndef LIMITS_H
#define LIMITS_H

#include <stdint.h>
#include <sys/types.h>

#include "protocol.h"

struct usage {
	uint64_t bytes, peak;
	int soft_hit;
	int killed; /* the limiter ended it */
};

int module_open(void); /* device descriptor, or -1 */
int module_watch(int fd, const struct request *r, pid_t pid);
int module_usage(int fd, const char *id, int final, struct usage *u);

int cgroup_setup(void); /* 0 if cgroup v2 can be used */
void cgroup_teardown(void);
int cgroup_create(const struct request *r, int limit_memory); /* directory fd */
int cgroup_open(const char *id); /* directory fd, or -1 */
int cgroup_usage(const char *id, struct usage *u);
void cgroup_remove(const char *id);

#endif
