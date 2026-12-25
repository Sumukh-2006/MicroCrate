/* Shared between the kernel module and the runtime. Fixed-width types keep the
 * layout identical on both sides of the ioctl boundary. */
#ifndef MICROCRATE_MONITOR_IOCTL_H
#define MICROCRATE_MONITOR_IOCTL_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define MC_ID_LEN 32
#define MC_DEVICE "/dev/microcrate"

/* mc_watch.flags, filled in by the kernel */
#define MC_SOFT_HIT 0x1 /* went over the soft limit at least once */
#define MC_KILLED   0x2 /* the module killed it for passing the hard limit */

struct mc_watch {
	char id[MC_ID_LEN];
	__s32 pid; /* the container's init, as seen by the caller */
	__u32 flags;
	__u64 soft_bytes;
	__u64 hard_bytes;
	__u64 rss_bytes;  /* last sample, summed over the whole container */
	__u64 peak_bytes; /* highest sample */
};

#define MC_REGISTER   _IOW('M', 1, struct mc_watch)
#define MC_QUERY      _IOWR('M', 2, struct mc_watch)
#define MC_UNREGISTER _IOWR('M', 3, struct mc_watch) /* returns final numbers */

#endif
