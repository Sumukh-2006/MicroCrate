/* Container output on its way to disk: one reader thread per container, a
 * bounded buffer, and a single writer thread. */
#ifndef LOGPIPE_H
#define LOGPIPE_H

#include <pthread.h>
#include <stddef.h>

#define CHUNK_SIZE 4096
#define RING_SLOTS 64

struct logpipe;

struct log_stream {
	struct logpipe *pipe;
	int in_fd;  /* closed by the reader at end of file */
	int out_fd; /* closed by the writer after the last byte */
	size_t lost; /* bytes the disk refused; read it only once drained */
	pthread_t reader;
};

struct chunk {
	struct log_stream *stream;
	size_t len; /* 0 marks the end of the stream */
	char data[CHUNK_SIZE];
};

struct logpipe {
	pthread_mutex_t lock;
	pthread_cond_t not_empty, not_full;
	size_t head, count;
	int closing;
	int notify_fd; /* gets a struct log_stream * once that stream is on disk */
	pthread_t writer;
	struct chunk ring[RING_SLOTS];
};

int logpipe_open(struct logpipe *p, int notify_fd);
int logpipe_attach(struct logpipe *p, struct log_stream *s, int in_fd, int out_fd);
void logpipe_close(struct logpipe *p); /* every stream must have drained */

#endif
