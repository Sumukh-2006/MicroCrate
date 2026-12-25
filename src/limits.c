#define _GNU_SOURCE
#include "limits.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <linux/magic.h>
#include <unistd.h>

#define CGROUP_FS "/sys/fs/cgroup"
#define CGROUP_ROOT CGROUP_FS "/microcrate"
#define MAX_PIDS "512"

/* ---- kernel module ---- */

int module_open(void)
{
	return open(MC_DEVICE, O_RDWR | O_CLOEXEC);
}

int module_watch(int fd, const struct request *r, pid_t pid)
{
	struct mc_watch w = {
		.pid = pid, .soft_bytes = r->soft_bytes, .hard_bytes = r->hard_bytes,
	};

	memcpy(w.id, r->id, sizeof(w.id));
	return ioctl(fd, MC_REGISTER, &w);
}

int module_usage(int fd, const char *id, int final, struct usage *u)
{
	struct mc_watch w = { 0 };

	strncpy(w.id, id, sizeof(w.id) - 1);
	if (ioctl(fd, final ? MC_UNREGISTER : MC_QUERY, &w) < 0)
		return -1;
	u->bytes = w.rss_bytes;
	u->peak = w.peak_bytes;
	u->soft_hit = !!(w.flags & MC_SOFT_HIT);
	u->killed = !!(w.flags & MC_KILLED);
	return 0;
}

/* ---- cgroup v2 ---- */

static int put(int dir, const char *file, const char *value)
{
	int fd = openat(dir, file, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t n = write(fd, value, strlen(value));
	int err = errno;
	close(fd);
	errno = err;
	return n < 0 ? -1 : 0;
}

/* Reads a number, or the number after `key` in a file of "key value" lines. */
static uint64_t get(int dir, const char *file, const char *key)
{
	char buf[1024];
	int fd = openat(dir, file, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return 0;
	buf[n] = '\0';

	const char *at = buf;
	if (key) {
		size_t len = strlen(key);
		while (at && !(strncmp(at, key, len) == 0 && at[len] == ' ')) {
			at = strchr(at, '\n');
			at = at ? at + 1 : NULL;
		}
		if (!at)
			return 0;
		at += len;
	}
	return strtoull(at, NULL, 10);
}

int cgroup_open(const char *id)
{
	char path[sizeof(CGROUP_ROOT) + MC_ID_LEN + 1];

	snprintf(path, sizeof(path), CGROUP_ROOT "/%s", id);
	return open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

/* Removes empty groups, such as those a crashed supervisor left behind. The
 * kernel refuses to remove one that still has processes in it. */
static void sweep(void)
{
	DIR *dir = opendir(CGROUP_ROOT);
	struct dirent *e;

	if (!dir)
		return;
	while ((e = readdir(dir)))
		if (e->d_type == DT_DIR && e->d_name[0] != '.')
			unlinkat(dirfd(dir), e->d_name, AT_REMOVEDIR);
	closedir(dir);
}

int cgroup_setup(void)
{
	struct statfs fs;

	if (statfs(CGROUP_FS, &fs) < 0 || fs.f_type != CGROUP2_SUPER_MAGIC)
		return -1;
	if (put(AT_FDCWD, CGROUP_FS "/cgroup.subtree_control", "+memory +pids +cpu") < 0)
		return -1;
	if (mkdir(CGROUP_ROOT, 0755) < 0 && errno != EEXIST)
		return -1;
	sweep();
	return put(AT_FDCWD, CGROUP_ROOT "/cgroup.subtree_control", "+memory +pids +cpu");
}

void cgroup_teardown(void)
{
	sweep();
	rmdir(CGROUP_ROOT);
}

int cgroup_create(const struct request *r, int limit_memory)
{
	char path[sizeof(CGROUP_ROOT) + MC_ID_LEN + 1], value[32];

	snprintf(path, sizeof(path), CGROUP_ROOT "/%s", r->id);
	if (mkdir(path, 0755) < 0 && errno != EEXIST)
		return -1;
	int dir = cgroup_open(r->id);
	if (dir < 0)
		return -1;

	/* CPU time is shared between cgroups first and tasks second, so a nice
	 * value has to be applied to the group to count against other containers. */
	snprintf(value, sizeof(value), "%d", r->nice);
	int bad = put(dir, "pids.max", MAX_PIDS) < 0 || put(dir, "cpu.weight.nice", value) < 0;

	if (r->cpu_milli) { /* microseconds of CPU time per 100 ms */
		snprintf(value, sizeof(value), "%u 100000", r->cpu_milli * 100);
		bad |= put(dir, "cpu.max", value) < 0;
	}
	if (limit_memory) {
		snprintf(value, sizeof(value), "%" PRIu64, r->hard_bytes);
		bad |= put(dir, "memory.max", value) < 0;
		bad |= put(dir, "memory.oom.group", "1") < 0; /* all or nothing */
		if (put(dir, "memory.swap.max", "0") < 0 && errno != ENOENT)
			bad = 1;
	}
	if (bad) {
		int err = errno;
		close(dir);
		rmdir(path);
		errno = err;
		return -1;
	}
	return dir;
}

int cgroup_usage(const char *id, struct usage *u)
{
	int dir = cgroup_open(id);
	if (dir < 0)
		return -1;
	u->bytes = get(dir, "memory.current", NULL);
	uint64_t peak = get(dir, "memory.peak", NULL); /* Linux 5.19 and later */
	u->peak = peak ? peak : u->bytes > u->peak ? u->bytes : u->peak;
	u->killed = get(dir, "memory.events", "oom_kill") > 0;
	close(dir);
	return 0;
}

void cgroup_remove(const char *id)
{
	char path[sizeof(CGROUP_ROOT) + MC_ID_LEN + 1];

	snprintf(path, sizeof(path), CGROUP_ROOT "/%s", id);
	rmdir(path);
}
