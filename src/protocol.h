/* Messages between the command line and the supervisor. The socket is
 * SOCK_SEQPACKET, so each message arrives whole or not at all. */
#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <limits.h>
#include <stdint.h>

#include "../kernel/monitor_ioctl.h"

#define ARGS_MAX 4096
#define TEXT_MAX 16384

enum command { CMD_START = 1, CMD_RUN, CMD_PS, CMD_LOGS, CMD_STOP };

enum enforcer { ENFORCE_AUTO, ENFORCE_MODULE, ENFORCE_CGROUP, ENFORCE_NONE };

struct request {
	uint32_t command;
	uint32_t enforcer;
	int32_t nice;
	int32_t cpu;      /* pin to this CPU, or -1 */
	uint32_t host_net;
	uint32_t args_len;
	uint64_t soft_bytes;
	uint64_t hard_bytes;
	char id[MC_ID_LEN];
	char rootfs[PATH_MAX];
	char args[ARGS_MAX]; /* program and arguments, each NUL-terminated */
};

/* `run` gets two replies, everything else gets one. A log file travels as an
 * open descriptor, so a slow reader never holds up the supervisor. */
struct reply {
	int32_t status;
	uint32_t final;
	char text[TEXT_MAX];
};

#endif
