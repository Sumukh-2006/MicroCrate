#ifndef SUPERVISOR_H
#define SUPERVISOR_H

/* Everything lives here: the socket, the lock and logs/. */
const char *state_dir(void);
int socket_path(char *buf, unsigned long len);

int supervisor_main(void);

#endif
