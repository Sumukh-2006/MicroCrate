#include "logpipe.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

static void push(struct logpipe *p, struct log_stream *s, const char *data, size_t len)
{
	pthread_mutex_lock(&p->lock);
	/* Waiting here is the back-pressure: the container's pipe fills up and its
	 * writes block, instead of output being dropped. */
	while (p->count == RING_SLOTS)
		pthread_cond_wait(&p->not_full, &p->lock);

	struct chunk *c = &p->ring[(p->head + p->count) % RING_SLOTS];
	c->stream = s;
	c->len = len;
	if (len)
		memcpy(c->data, data, len);
	p->count++;
	pthread_cond_signal(&p->not_empty);
	pthread_mutex_unlock(&p->lock);
}

static int pop(struct logpipe *p, struct chunk *out)
{
	pthread_mutex_lock(&p->lock);
	while (p->count == 0 && !p->closing)
		pthread_cond_wait(&p->not_empty, &p->lock);
	if (p->count == 0) {
		pthread_mutex_unlock(&p->lock);
		return 0;
	}

	const struct chunk *c = &p->ring[p->head];
	out->stream = c->stream;
	out->len = c->len;
	memcpy(out->data, c->data, c->len);
	p->head = (p->head + 1) % RING_SLOTS;
	p->count--;
	pthread_cond_signal(&p->not_full);
	pthread_mutex_unlock(&p->lock);
	return 1;
}

static void *read_output(void *arg)
{
	struct log_stream *s = arg;
	char buf[CHUNK_SIZE];

	for (;;) {
		ssize_t n = read(s->in_fd, buf, sizeof(buf));
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		push(s->pipe, s, buf, (size_t)n);
	}
	close(s->in_fd);
	push(s->pipe, s, NULL, 0);
	return NULL;
}

static void *write_logs(void *arg)
{
	struct logpipe *p = arg;
	struct chunk c;

	while (pop(p, &c)) {
		struct log_stream *s = c.stream;

		if (c.len == 0) {
			close(s->out_fd);
			/* The chunks came through one queue, so everything before this
			 * marker is written. Hand the stream back to its owner. */
			while (write(p->notify_fd, &s, sizeof(s)) < 0 && errno == EINTR)
				;
			continue;
		}
		for (size_t done = 0; done < c.len;) {
			ssize_t n = write(s->out_fd, c.data + done, c.len - done);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0) {
				s->lost += c.len - done;
				break;
			}
			done += (size_t)n;
		}
	}
	return NULL;
}

int logpipe_open(struct logpipe *p, int notify_fd)
{
	memset(p, 0, sizeof(*p));
	p->notify_fd = notify_fd;
	pthread_mutex_init(&p->lock, NULL);
	pthread_cond_init(&p->not_empty, NULL);
	pthread_cond_init(&p->not_full, NULL);
	errno = pthread_create(&p->writer, NULL, write_logs, p);
	return errno ? -1 : 0;
}

int logpipe_attach(struct logpipe *p, struct log_stream *s, int in_fd, int out_fd)
{
	s->pipe = p;
	s->in_fd = in_fd;
	s->out_fd = out_fd;
	s->lost = 0;
	errno = pthread_create(&s->reader, NULL, read_output, s);
	return errno ? -1 : 0;
}

void logpipe_close(struct logpipe *p)
{
	pthread_mutex_lock(&p->lock);
	p->closing = 1;
	pthread_cond_signal(&p->not_empty);
	pthread_mutex_unlock(&p->lock);
	pthread_join(p->writer, NULL);

	pthread_cond_destroy(&p->not_full);
	pthread_cond_destroy(&p->not_empty);
	pthread_mutex_destroy(&p->lock);
}
