/* Many containers write at once; every byte must reach the right file, in order.
 * Built with ThreadSanitizer, which also reports any data race. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "../src/logpipe.h"

#define STREAMS 8
#define LINES 20000

static struct logpipe logs;
static struct log_stream streams[STREAMS];

static void *produce(void *arg)
{
	FILE *f = arg;

	for (int i = 0; i < LINES; i++)
		fprintf(f, "line %d\n", i);
	fclose(f);
	return NULL;
}

int main(void)
{
	char dir[] = "/tmp/logpipe.XXXXXX", path[64], line[64], want[64];
	pthread_t threads[STREAMS];
	int notify[2], bad = 0;

	if (!mkdtemp(dir) || pipe(notify) < 0 || logpipe_open(&logs, notify[1]) < 0)
		return 2;
	for (int i = 0; i < STREAMS; i++) {
		int p[2];

		snprintf(path, sizeof(path), "%s/%d", dir, i);
		if (pipe(p) < 0 ||
		    logpipe_attach(&logs, &streams[i], p[0], open(path, O_CREAT | O_WRONLY, 0600)) < 0)
			return 2;
		pthread_create(&threads[i], NULL, produce, fdopen(p[1], "w"));
	}
	for (int i = 0; i < STREAMS; i++) {
		struct log_stream *s;

		if (read(notify[0], &s, sizeof(s)) != sizeof(s))
			return 2;
		pthread_join(s->reader, NULL);
	}
	logpipe_close(&logs);

	for (int i = 0; i < STREAMS; i++) {
		snprintf(path, sizeof(path), "%s/%d", dir, i);
		pthread_join(threads[i], NULL);
		FILE *f = fopen(path, "r");
		int n = 0;

		while (f && fgets(line, sizeof(line), f)) {
			snprintf(want, sizeof(want), "line %d\n", n++);
			bad += __builtin_strcmp(line, want) != 0;
		}
		bad += n != LINES;
		if (f)
			fclose(f);
		unlink(path);
	}
	rmdir(dir);
	printf("%s: %d streams, %d lines each\n", bad ? "FAILED" : "ok", STREAMS, LINES);
	return bad != 0;
}
