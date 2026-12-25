// SPDX-License-Identifier: GPL-2.0
/*
 * MicroCrate memory monitor.
 *
 * Samples the resident memory of whole containers. Crossing the soft limit logs
 * one warning; crossing the hard limit kills the container.
 *
 * Three decisions matter here:
 *
 *  - A watch holds a reference to a struct pid, not a pid number. Looking a
 *    number up later is wrong twice over: numbers get reused, and find_vpid()
 *    resolves them in the PID namespace of whichever task is current. From a
 *    timer, that can be a task inside a container, where the lookup fails.
 *
 *  - Memory is summed over every process in the container's PID namespace, so
 *    a container cannot escape its limit by forking.
 *
 *  - Sampling runs from a workqueue, in process context, so the list can be
 *    protected by an ordinary mutex and interrupts stay enabled.
 */
#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/capability.h>
#include <linux/fs.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/pid.h>
#include <linux/pid_namespace.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

#include "monitor_ioctl.h"

static unsigned int interval_ms = 100;
module_param(interval_ms, uint, 0444);
MODULE_PARM_DESC(interval_ms, "Time between memory samples (default 100)");

struct watch {
	struct list_head node;
	struct file *owner; /* the open device that registered it */
	struct pid *init;   /* counted reference */
	struct mc_watch info;
	u64 sum; /* scratch, used during one sampling pass */
};

static LIST_HEAD(watches);
static DEFINE_MUTEX(lock); /* protects the list and every watch on it */

static void sample(struct work_struct *work);
static DECLARE_DELAYED_WORK(sampler, sample);

/* Is this task in the PID namespace that `init` started, or one nested in it? */
static bool in_container(struct task_struct *task, struct pid *init)
{
	struct pid *pid = task_pid(task);

	return pid && pid->level >= init->level &&
	       pid->numbers[init->level].ns == ns_of_pid(init);
}

static u64 task_rss(struct task_struct *task)
{
	u64 bytes = 0;

	/* task_lock keeps task->mm alive without taking a reference, which would
	 * need mmput(), and that can sleep. */
	task_lock(task);
	if (task->mm)
		bytes = (u64)get_mm_rss(task->mm) << PAGE_SHIFT;
	task_unlock(task);
	return bytes;
}

static void check(struct watch *w)
{
	struct mc_watch *i = &w->info;

	i->rss_bytes = w->sum;
	i->peak_bytes = max(i->peak_bytes, w->sum);

	if (w->sum > i->soft_bytes && !(i->flags & MC_SOFT_HIT)) {
		i->flags |= MC_SOFT_HIT;
		pr_warn("soft limit: id=%s rss=%llu limit=%llu\n", i->id, w->sum,
			i->soft_bytes);
	}
	if (w->sum > i->hard_bytes && !(i->flags & MC_KILLED)) {
		/* Set the flag first: once the signal is out, the runtime may ask why
		 * its container died. Killing the init ends the whole namespace. */
		i->flags |= MC_KILLED;
		pr_warn("hard limit: id=%s rss=%llu limit=%llu, killed\n", i->id,
			w->sum, i->hard_bytes);
		kill_pid(w->init, SIGKILL, 1);
	}
}

static void sample(struct work_struct *work)
{
	struct task_struct *task;
	struct watch *w;

	mutex_lock(&lock);
	list_for_each_entry(w, &watches, node)
		w->sum = 0;

	rcu_read_lock();
	for_each_process(task) {
		list_for_each_entry(w, &watches, node) {
			if (in_container(task, w->init))
				w->sum += task_rss(task);
		}
	}
	rcu_read_unlock();

	list_for_each_entry(w, &watches, node)
		check(w);

	/* Stay idle when there is nothing to watch. */
	if (!list_empty(&watches))
		schedule_delayed_work(&sampler, msecs_to_jiffies(interval_ms));
	mutex_unlock(&lock);
}

static void drop(struct watch *w)
{
	list_del(&w->node);
	put_pid(w->init);
	kfree(w);
}

static struct watch *find(struct file *owner, const char *id)
{
	struct watch *w;

	list_for_each_entry(w, &watches, node)
		if (w->owner == owner && !strcmp(w->info.id, id))
			return w;
	return NULL;
}

static long add(struct file *owner, struct mc_watch *req)
{
	struct watch *w;
	long err = 0;

	if (!req->id[0] || !req->hard_bytes || req->soft_bytes > req->hard_bytes)
		return -EINVAL;

	w = kzalloc(sizeof(*w), GFP_KERNEL);
	if (!w)
		return -ENOMEM;

	/* Resolved here because `current` is the runtime, so the number means what
	 * the runtime thinks it means. */
	w->init = find_get_pid(req->pid);
	if (!w->init) {
		kfree(w);
		return -ESRCH;
	}
	/* Only accept a namespace's first process. Anything else would add up, and
	 * possibly kill, processes that are not in a container. */
	if (w->init->level == 0 || pid_nr_ns(w->init, ns_of_pid(w->init)) != 1) {
		put_pid(w->init);
		kfree(w);
		return -EINVAL;
	}

	w->owner = owner;
	w->info = *req;
	w->info.flags = 0;
	w->info.rss_bytes = 0;
	w->info.peak_bytes = 0;

	mutex_lock(&lock);
	if (find(owner, req->id)) {
		put_pid(w->init);
		kfree(w);
		err = -EEXIST;
	} else {
		list_add_tail(&w->node, &watches);
		mod_delayed_work(system_wq, &sampler, 0);
	}
	mutex_unlock(&lock);
	return err;
}

static long mc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *user = (void __user *)arg;
	struct mc_watch req;
	struct watch *w;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (cmd != MC_REGISTER && cmd != MC_QUERY && cmd != MC_UNREGISTER)
		return -ENOTTY;
	if (copy_from_user(&req, user, sizeof(req)))
		return -EFAULT;
	req.id[MC_ID_LEN - 1] = '\0';

	if (cmd == MC_REGISTER)
		return add(file, &req);

	mutex_lock(&lock);
	w = find(file, req.id);
	if (w) {
		req = w->info;
		if (cmd == MC_UNREGISTER)
			drop(w);
	}
	mutex_unlock(&lock);

	if (!w)
		return -ENOENT;
	return copy_to_user(user, &req, sizeof(req)) ? -EFAULT : 0;
}

/* If the runtime dies, its watches go with it. */
static int mc_release(struct inode *inode, struct file *file)
{
	struct watch *w, *next;

	mutex_lock(&lock);
	list_for_each_entry_safe(w, next, &watches, node)
		if (w->owner == file)
			drop(w);
	mutex_unlock(&lock);
	return 0;
}

static const struct file_operations mc_fops = {
	.owner = THIS_MODULE, /* an open device blocks rmmod */
	.unlocked_ioctl = mc_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
	.release = mc_release,
};

static struct miscdevice mc_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "microcrate",
	.fops = &mc_fops,
	.mode = 0600,
};

static int __init mc_init(void)
{
	if (!interval_ms)
		return -EINVAL;
	return misc_register(&mc_device);
}

static void __exit mc_exit(void)
{
	/* Nothing has the device open any more, so the list is empty. Only a last
	 * sampling pass can still be pending. */
	misc_deregister(&mc_device);
	cancel_delayed_work_sync(&sampler);
}

module_init(mc_init);
module_exit(mc_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MicroCrate container memory monitor");
