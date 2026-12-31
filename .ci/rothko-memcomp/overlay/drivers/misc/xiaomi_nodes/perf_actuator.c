// SPDX-License-Identifier: GPL-2.0-only
/*
 * CLANNAD / MT6989 related-thread groups. Commands from MiCode's
 * drivers/mihw/include/perf_actuator.h and klarnet2009/dada-closed-modules
 * (3c6328d3485a, ported/rtg/rtg.h and ported/perf_actuator/pa_main.c).
 * Native kernel types only. No WALT layout, vendor task storage or QoS votes.
 */
#include <linux/capability.h>
#include <linux/compat.h>
#include <linux/cpumask.h>
#include <linux/fs.h>
#include <linux/hash.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/rothko_os4.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/sched/signal.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
struct rq;
struct cfs_rq;
#include <trace/hooks/sched.h>

#define RTG_GROUPS	20
#define RTG_BATCH	15
#define RTG_BITS	6
#define RTG_WAYS	8

struct rtg_task_arg { s32 pid, group; };
struct rtg_array_arg { s32 group; u32 nr; s32 pid[RTG_BATCH]; };
struct rtg_group_arg { s32 group; u32 value; };

#define RTG_TASK	_IOW('x', 2, struct rtg_task_arg)
#define RTG_ARRAY	_IOW('x', 0x25, struct rtg_array_arg)
#define RTG_CPUS	_IOW('x', 3, struct rtg_group_arg)
#define RTG_UTIL	_IOW('x', 4, struct rtg_group_arg)
#define RTG_CLEAR	_IOW('x', 7, u32)

struct rtg_slot {
	/* Opaque identity, removed in free_task() before storage is reused. */
	struct task_struct *task;
	u32 group;
};

static struct rtg_slot rtg_table[1U << RTG_BITS][RTG_WAYS];
static struct {
	u32 mask, util;
} rtg_groups[RTG_GROUPS];

static DEFINE_RAW_SPINLOCK(rtg_lock);
unsigned int rothko_rtg_members;
static bool enabled __read_mostly = true;
module_param(enabled, bool, 0600);
module_param_named(members, rothko_rtg_members, uint, 0400);

static bool rtg_valid(u32 group)
{
	return group > 1 && group < RTG_GROUPS;
}

/* With rtg_lock held, prefer an existing slot over a free one. */
static struct rtg_slot *rtg_find(struct task_struct *p, bool insert)
{
	struct rtg_slot *bucket = rtg_table[hash_ptr(p, RTG_BITS)];
	struct rtg_slot *free = NULL;
	unsigned int i;

	for (i = 0; i < RTG_WAYS; i++) {
		if (bucket[i].task == p)
			return &bucket[i];
		if (insert && !bucket[i].task)
			free = &bucket[i];
	}
	return free;
}

static void rtg_set(struct rtg_slot *slot, struct task_struct *p, u32 group)
{
	if (!slot->task && group)
		WRITE_ONCE(rothko_rtg_members, rothko_rtg_members + 1);
	else if (slot->task && !group)
		WRITE_ONCE(rothko_rtg_members, rothko_rtg_members - 1);
	slot->task = group ? p : NULL;
	slot->group = group;
}

static void rtg_free_task(void *unused, struct task_struct *p)
{
	struct rtg_slot *slot;
	unsigned long flags;

	if (likely(!READ_ONCE(rothko_rtg_members)))
		return;
	raw_spin_lock_irqsave(&rtg_lock, flags);
	slot = rtg_find(p, false);
	if (slot)
		rtg_set(slot, NULL, 0);
	raw_spin_unlock_irqrestore(&rtg_lock, flags);
}

/* The wakeup path cannot wait for an ioctl. A miss is ordinary scheduling. */
bool rothko_rtg_preference(struct task_struct *p, u32 *mask, u32 *util)
{
	struct rtg_slot *slot;
	unsigned long flags;
	bool found = false;

	if (!READ_ONCE(enabled) || !raw_spin_trylock_irqsave(&rtg_lock, flags))
		return false;
	slot = rtg_find(p, false);
	if (slot) {
		*mask = rtg_groups[slot->group].mask;
		*util = rtg_groups[slot->group].util;
		found = *mask || *util;
	}
	raw_spin_unlock_irqrestore(&rtg_lock, flags);
	return found;
}

/* Pin every task before lock acquisition. A full hash bucket, bad PID, or
 * disappearing task must not leave a partially applied multi-task command.
 */
static int rtg_assign(s32 group, const s32 *pids, u32 nr)
{
	struct task_struct *tasks[RTG_BATCH] = { };
	struct rtg_slot *changed[RTG_BATCH] = { };
	u32 old[RTG_BATCH] = { };
	unsigned long flags;
	unsigned int i, j;
	int ret = 0;

	if ((group && !rtg_valid(group)) || !nr || nr > RTG_BATCH)
		return -EINVAL;
	for (i = 0; i < nr; i++) {
		if (pids[i] <= 0) {
			ret = -EINVAL;
			goto release;
		}
		tasks[i] = find_get_task_by_vpid(pids[i]);
		if (!tasks[i]) {
			ret = -ESRCH;
			goto release;
		}
		if (READ_ONCE(tasks[i]->flags) & (PF_KTHREAD | PF_EXITING)) {
			ret = -EINVAL;
			goto release;
		}
	}
	raw_spin_lock_irqsave(&rtg_lock, flags);
	for (i = 0; i < nr; i++) {
		struct rtg_slot *slot = rtg_find(tasks[i], group != 0);

		if (!slot) {
			if (!group)
				continue;
			ret = -ENOSPC;
			while (i) {
				i--;
				rtg_set(changed[i], tasks[i], old[i]);
			}
			break;
		}
		changed[i] = slot;
		old[i] = slot->group;
		rtg_set(slot, tasks[i], group);
	}
	raw_spin_unlock_irqrestore(&rtg_lock, flags);
release:
	for (j = 0; j < nr; j++)
		if (tasks[j])
			put_task_struct(tasks[j]);
	return ret;
}

static int rtg_configure(unsigned int cmd, u32 group, u32 value)
{
	unsigned long flags;
	unsigned int i, j;

	if (!rtg_valid(group))
		return -EINVAL;
	if (cmd == RTG_CPUS && (value & ~(u32)cpumask_bits(cpu_possible_mask)[0]))
		return -EINVAL;
	raw_spin_lock_irqsave(&rtg_lock, flags);
	if (cmd == RTG_CPUS) {
		rtg_groups[group].mask = value;
	} else if (cmd == RTG_UTIL) {
		rtg_groups[group].util = min(value, 1024U);
	} else {
		for (i = 0; i < ARRAY_SIZE(rtg_table); i++)
			for (j = 0; j < RTG_WAYS; j++)
				if (rtg_table[i][j].group == group)
					rtg_set(&rtg_table[i][j], NULL, 0);
		rtg_groups[group].mask = 0;
		rtg_groups[group].util = 0;
	}
	raw_spin_unlock_irqrestore(&rtg_lock, flags);
	return 0;
}

static long rtg_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *ptr = (void __user *)arg;
	struct rtg_array_arg array;
	struct rtg_task_arg task;
	struct rtg_group_arg config;
	u32 group;

	if (!capable(CAP_SYS_NICE))
		return -EPERM;
	switch (cmd) {
	case RTG_TASK:
		if (copy_from_user(&task, ptr, sizeof(task)))
			return -EFAULT;
		return rtg_assign(task.group, &task.pid, 1);
	case RTG_ARRAY:
		if (copy_from_user(&array, ptr, sizeof(array)))
			return -EFAULT;
		return rtg_assign(array.group, array.pid, array.nr);
	case RTG_CPUS:
	case RTG_UTIL:
		if (copy_from_user(&config, ptr, sizeof(config)))
			return -EFAULT;
		return rtg_configure(cmd, config.group, config.value);
	case RTG_CLEAR:
		if (get_user(group, (u32 __user *)ptr))
			return -EFAULT;
		return rtg_configure(cmd, group, 0);
	default:
		return -ENOTTY;
	}
}

static const struct file_operations rtg_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = rtg_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = compat_ptr_ioctl,
#endif
};

static struct miscdevice rtg_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "xr_perf_actuator",
	.fops = &rtg_fops,
	.mode = 0600,
};

static int __init rothko_rtg_init(void)
{
	int ret;

	ret = register_trace_android_vh_free_task(rtg_free_task, NULL);
	if (ret)
		return ret;
	ret = misc_register(&rtg_device);
	if (ret)
		unregister_trace_android_vh_free_task(rtg_free_task, NULL);
	return ret;
}
late_initcall(rothko_rtg_init);
MODULE_LICENSE("GPL");