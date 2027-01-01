// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2024 Xiaomi Inc.
 * MiCode bixi-v-oss drivers/mihw/unionpower, adapted for rothko.
 * Bounded five-frame histories, no per-frame allocations or permanent thread.
 */
#include <linux/compat.h>
#include <linux/cred.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/kobject.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/sysfs.h>
#include <linux/time64.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

struct mi_frame_msg {
	__u32 pid, start;
	__u64 frame_time, frame_id;
	__s64 frame_interval;
	struct timespec64 current_timespec;
};
#define BUFFER_QUEUE _IOW('g', 1, struct mi_frame_msg)
#define BUFFER_VSYNC _IOW('g', 5, struct mi_frame_msg)
static_assert(sizeof(struct mi_frame_msg) == 48);

struct mi_frame {
	u64 id;
	s64 ts, interval;
	bool valid;
};
struct mi_stream {
	struct mi_frame frames[5];
	unsigned int next, good;
	unsigned long expires, last_queue;
	pid_t pid, tgid;
	bool jank;
};
static struct mi_stream streams[16];
static DEFINE_MUTEX(frame_lock);
static struct kobject *mi_up;
static bool frame_jank;
static bool monitor = true;
module_param_named(FRAME_MONITOR_ENABLE, monitor, bool, 0644);
static u64 queues, late_frames, vsyncs;

static void mi_frame_expire(struct work_struct *work);
static DECLARE_DELAYED_WORK(expiry, mi_frame_expire);

static void mi_frame_refresh(void)
{
	unsigned long now = jiffies, delay = HZ;
	bool jank = false;
	int i;

	for (i = 0; i < ARRAY_SIZE(streams); i++) {
		struct mi_stream *s = &streams[i];

		if (!s->pid)
			continue;
		if (time_after_eq(now, s->expires) || !READ_ONCE(monitor)) {
			memset(s, 0, sizeof(*s));
			continue;
		}
		if (s->jank && time_after_eq(now, s->last_queue + msecs_to_jiffies(100)))
			s->jank = false;
		if (s->jank) {
			jank = true;
			delay = min(delay, s->last_queue + msecs_to_jiffies(100) - now);
		}
	}
	if (jank)
		mod_delayed_work(system_wq, &expiry, delay);
	if (frame_jank != jank) {
		WRITE_ONCE(frame_jank, jank);
		sysfs_notify(mi_up, NULL, "frame_jank");
	}
}

static void mi_frame_expire(struct work_struct *work)
{
	mutex_lock(&frame_lock);
	mi_frame_refresh();
	mutex_unlock(&frame_lock);
}

static long mi_union_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct mi_frame_msg msg;
	struct mi_stream *s = NULL, *unused = NULL;
	struct mi_frame *frame;
	s64 ts;
	int i;

	if (cmd != BUFFER_VSYNC && cmd != BUFFER_QUEUE)
		return -ENOTTY;
	if (!READ_ONCE(monitor))
		return 0;
	if (copy_from_user(&msg, (void __user *)arg, sizeof(msg)))
		return -EFAULT;
	if (!msg.pid || msg.pid > INT_MAX || !timespec64_valid_strict(&msg.current_timespec))
		return -EINVAL;
	if (cmd == BUFFER_VSYNC) {
		if (current->pid != msg.pid)
			return -EPERM;
		if (msg.frame_interval < 3000000 || msg.frame_interval > 100000000)
			return -ERANGE;
	}
	ts = timespec64_to_ns(&msg.current_timespec);
	mutex_lock(&frame_lock);
	for (i = 0; i < ARRAY_SIZE(streams); i++) {
		struct mi_stream *p = &streams[i];

		if (!p->pid || time_after_eq(jiffies, p->expires)) {
			unused = p;
			continue;
		}
		if (current->tgid != p->tgid)
			continue;
		if (p->pid == msg.pid || (cmd == BUFFER_QUEUE && msg.pid == current->pid)) {
			s = p;
			if (p->pid == msg.pid)
				break;
		}
	}
	if (!s && unused && cmd == BUFFER_VSYNC) {
		s = unused;
		memset(s, 0, sizeof(*s));
		s->pid = msg.pid;
		s->tgid = current->tgid;
	}
	if (!s)
		goto out;
	if (cmd == BUFFER_VSYNC) {
		frame = &s->frames[s->next];
		s->next = (s->next + 1) % ARRAY_SIZE(s->frames);
		*frame = (struct mi_frame){ msg.frame_id, ts, msg.frame_interval, true };
		vsyncs++;
	} else {
		for (i = 0; i < ARRAY_SIZE(s->frames); i++) {
			frame = &s->frames[i];
			if (!frame->valid || frame->id != msg.frame_id || ts < frame->ts)
				continue;
			frame->valid = false;
			s->last_queue = jiffies;
			queues++;
			if (ts - frame->ts >= frame->interval) {
				s->jank = true;
				s->good = 0;
				late_frames++;
			} else if (s->jank && ++s->good >= 3) {
				s->jank = false;
			}
			break;
		}
		if (i == ARRAY_SIZE(s->frames))
			goto out;
	}
	s->expires = jiffies + msecs_to_jiffies(100);
out:
	mi_frame_refresh();
	mutex_unlock(&frame_lock);
	return 0;
}

static const struct proc_ops mi_union_ops = {
	.proc_ioctl = mi_union_ioctl,
#ifdef CONFIG_COMPAT
	.proc_compat_ioctl = mi_union_ioctl,
#endif
};

static ssize_t frame_jank_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%d\n", READ_ONCE(frame_jank));
}

static ssize_t frame_stats_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	ssize_t ret;

	mutex_lock(&frame_lock);
	ret = sysfs_emit(buf, "vsync=%llu queue=%llu late=%llu\n", vsyncs, queues, late_frames);
	mutex_unlock(&frame_lock);
	return ret;
}

static struct kobj_attribute frame_jank_attr = __ATTR_RO(frame_jank);
static struct kobj_attribute frame_stats_attr = __ATTR_RO(frame_stats);
static struct attribute *mi_frame_attrs[] = {
	&frame_jank_attr.attr, &frame_stats_attr.attr, NULL
};
static const struct attribute_group mi_frame_group = { .attrs = mi_frame_attrs };

static int __init mi_union_init(void)
{
	struct proc_dir_entry *dir, *node;
	int ret;

	mi_up = kobject_create_and_add("unionpower", NULL);
	if (!mi_up)
		return -ENOMEM;
	ret = sysfs_create_group(mi_up, &mi_frame_group);
	if (ret)
		goto put;
	dir = proc_mkdir("unionpower", NULL);
	node = dir ? proc_create("ioctl", 0660, dir, &mi_union_ops) : NULL;
	if (node) {
		proc_set_user(node, KUIDT_INIT(1000), KGIDT_INIT(1003));
		return 0;
	}
	proc_remove(dir);
	sysfs_remove_group(mi_up, &mi_frame_group);
	ret = -ENOMEM;
put:
	kobject_put(mi_up);
	return ret;
}
device_initcall(mi_union_init);
MODULE_LICENSE("GPL");
