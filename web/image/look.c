/* Lists every ordinary process on the machine as JSON, for the page to draw:
 * [pid on the host, pid inside its container, resident KiB, container, command]. */
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int slurp(const char *pid, const char *file, char *buf, int size)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%.12s/%s", pid, file);
	int fd = open(path, O_RDONLY), n = fd < 0 ? -1 : (int)read(fd, buf, (size_t)size - 1);

	if (fd >= 0)
		close(fd);
	buf[n < 0 ? 0 : n] = '\0';
	return n;
}

int main(void)
{
	DIR *proc = opendir("/proc");
	int first = 1;

	if (!proc)
		return 1;
	putchar('[');
	for (struct dirent *d; (d = readdir(proc));) {
		char cmd[128], buf[4096], crate[40] = "";
		unsigned long size = 0, resident = 0;

		if (!isdigit((unsigned char)d->d_name[0]))
			continue;
		int n = slurp(d->d_name, "cmdline", cmd, sizeof(cmd));
		if (n <= 0) /* a kernel thread, or gone */
			continue;
		for (int i = 0; i < n - 1; i++)
			if (cmd[i] == '"' || cmd[i] == '\\' || (unsigned char)cmd[i] < ' ' || (unsigned char)cmd[i] > '~')
				cmd[i] = cmd[i] == '"' || cmd[i] == '\\' ? '\'' : ' ';
		slurp(d->d_name, "statm", buf, sizeof(buf));
		sscanf(buf, "%lu %lu", &size, &resident);
		slurp(d->d_name, "cgroup", buf, sizeof(buf));
		sscanf(buf, "0::/microcrate/%39[A-Za-z0-9_-]", crate);
		slurp(d->d_name, "status", buf, sizeof(buf));
		char *in = strstr(buf, "NSpid:"), *end = in ? strchr(in, '\n') : NULL, *last;
		if (!end)
			continue;
		*end = '\0';
		last = strrchr(in, '\t');
		printf("%s[%s,%d,%lu,\"%s\",\"%s\"]", first ? "" : ",", d->d_name, last ? atoi(last) : 0,
		       resident * 4, crate, cmd);
		first = 0;
	}
	puts("]");
	return 0;
}
