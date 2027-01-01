// SPDX-License-Identifier: GPL-2.0-only
/*
 * Rothko implementation of the mi_reclaim controls on Android 17.
 * Keep the allocation, swap accounting and emergency reserves in the VM.
 * The foreground hint lasts only for the first, least aggressive scan.
 */
#include <linux/mm.h>
#include <linux/cgroup.h>
#include <linux/init.h>
#include <linux/kobject.h>
#include <linux/ktime.h>
#include <linux/memcontrol.h>
#include <linux/mutex.h>
#include <linux/pid.h>
#include <linux/sched/signal.h>
#include <linux/swap.h>
#include <linux/sysfs.h>
#include <linux/vmstat.h>
#include "internal.h"

#define MI_GLOBAL	1U
#define MI_EFFICIENCY	2U
#define MI_FILE_HINT	4U
#define MI_MAX_PIDS	32
#define MI_BATCH_MB	10U
#define MI_LIMIT_MB	256U
#define MI_PAGES_MB	(1UL << (20 - PAGE_SHIFT))

static unsigned int mi_enable __read_mostly = MI_GLOBAL;
static unsigned int mi_efficiency __read_mostly;
static unsigned long mi_file_threshold __read_mostly;
static DEFINE_MUTEX(mi_event_lock);
static DEFINE_SPINLOCK(mi_pid_lock);
static struct pid *mi_important[MI_MAX_PIDS];
static atomic64_t mi_foreground = ATOMIC64_INIT(0);
static atomic64_t mi_registered = ATOMIC64_INIT(0);
static atomic64_t mi_file_hints = ATOMIC64_INIT(0);
static atomic64_t mi_low_file = ATOMIC64_INIT(0);
static u64 mi_events, mi_pages, mi_last_ns;
static unsigned long mi_last_pages;
static unsigned int mi_last_request;

static bool mi_is_important(void)
{
	struct cgroup *group;
	char name[16];
	unsigned int i;
	int len;

	spin_lock(&mi_pid_lock);
	for (i = 0; i < ARRAY_SIZE(mi_important); i++) {
		if (mi_important[i] && mi_important[i] == task_tgid(current)) {
			spin_unlock(&mi_pid_lock);
			atomic64_inc(&mi_registered);
			return true;
		}
	}
	spin_unlock(&mi_pid_lock);

	rcu_read_lock();
	group = task_cgroup(current, cpuset_cgrp_id);
	len = group ? cgroup_name(group, name, sizeof(name)) : -ENOENT;
	rcu_read_unlock();
	if (len <= 0 || len >= (int)sizeof(name) ||
	    (strcmp(name, "top-app") && strcmp(name, "foreground")))
		return false;
	atomic64_inc(&mi_foreground);
	return true;
}

bool mi_reclaim_file_first(gfp_t gfp, int order)
{
	if (!(READ_ONCE(mi_enable) & MI_EFFICIENCY) ||
	    !(READ_ONCE(mi_efficiency) & MI_FILE_HINT) || order ||
	    !current->mm || (current->flags & (PF_KTHREAD | PF_EXITING)) ||
	    (gfp & GFP_KERNEL) != GFP_KERNEL ||
	    (gfp & (__GFP_HIGH | __GFP_MEMALLOC | __GFP_NOFAIL)) ||
	    fatal_signal_pending(current))
		return false;
	if (global_node_page_state(NR_INACTIVE_FILE) < READ_ONCE(mi_file_threshold)) {
		atomic64_inc(&mi_low_file);
		return false;
	}
	if (!mi_is_important())
		return false;
	atomic64_inc(&mi_file_hints);
	return true;
}

/* The low two bits encode file (1), anon (2) or the normal VM mix (0/3).
 * Decode before checking the bound. Never turn invalid input into reclaim.
 */
static int mi_decode_event(unsigned int raw, unsigned long *pages,
			   unsigned int *opts, int *swappiness)
{
	unsigned int mb = raw & ~3U;
	unsigned int type = raw & 3U;

	if (!mb || mb > MI_LIMIT_MB)
		return -ERANGE;
	*pages = mb * MI_PAGES_MB;
	*opts = MEMCG_RECLAIM_PROACTIVE;
	if (type != 1)
		*opts |= MEMCG_RECLAIM_MAY_SWAP;
	*swappiness = type == 1 ? 0 : type == 2 ? SWAPPINESS_ANON_ONLY : -1;
	return 0;
}

static ssize_t event_store(struct kobject *k, struct kobj_attribute *a,
			   const char *buf, size_t len)
{
	unsigned int raw, opts, loops = 0;
	unsigned long target, total = 0;
	int swappiness, ret;
	u64 start;

	if (memchr(buf, 0, len) || kstrtouint(buf, 0, &raw))
		return -EINVAL;
	ret = mi_decode_event(raw, &target, &opts, &swappiness);
	if (ret)
		return ret;
	if (!mutex_trylock(&mi_event_lock))
		return -EBUSY;
	if (!(mi_enable & MI_GLOBAL) || mem_cgroup_disabled() || !root_mem_cgroup) {
		mutex_unlock(&mi_event_lock);
		return -EACCES;
	}
	start = ktime_get_ns();
	while (total < target && loops++ < DIV_ROUND_UP(MI_LIMIT_MB, MI_BATCH_MB)) {
		unsigned long batch = min(target - total, MI_BATCH_MB * MI_PAGES_MB);
		unsigned long freed;

		if (signal_pending(current) || ktime_get_ns() - start >= NSEC_PER_SEC)
			break;
		freed = try_to_free_mem_cgroup_pages(root_mem_cgroup, batch,
				GFP_KERNEL, opts, swappiness < 0 ? NULL : &swappiness);
		total += freed;
		if (freed < batch / 2 || !freed)
			break;
		cond_resched();
	}
	mi_last_ns = ktime_get_ns() - start;
	mi_last_request = raw;
	mi_last_pages = total;
	mi_pages += total;
	mi_events++;
	mutex_unlock(&mi_event_lock);
	return len;
}

static ssize_t event_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	ssize_t n;

	mutex_lock(&mi_event_lock);
	n = sysfs_emit(buf, "request=%u reclaimed_pages=%lu elapsed_ns=%llu\n",
		       mi_last_request, mi_last_pages, mi_last_ns);
	mutex_unlock(&mi_event_lock);
	return n;
}

static ssize_t info_store(struct kobject *k, struct kobj_attribute *a,
			  const char *buf, size_t len)
{
	char input[80], *arg, *cmd;
	unsigned int val;
	int ret = 0;

	if (!len || len >= sizeof(input) || memchr(buf, 0, len))
		return -EINVAL;
	memcpy(input, buf, len);
	input[len] = 0;
	arg = strim(input);
	cmd = strsep(&arg, " \t");
	mutex_lock(&mi_event_lock);
	if (!arg && !strcmp(cmd, "reset_stats")) {
		mi_last_request = 0;
		mi_last_pages = 0;
		mi_last_ns = mi_events = mi_pages = 0;
		atomic64_set(&mi_foreground, 0);
		atomic64_set(&mi_registered, 0);
		atomic64_set(&mi_file_hints, 0);
		atomic64_set(&mi_low_file, 0);
	} else if (!arg || kstrtouint(skip_spaces(arg), 0, &val)) {
		ret = -EINVAL;
	} else if (!strcmp(cmd, "enable") && val <= (MI_GLOBAL | MI_EFFICIENCY)) {
		WRITE_ONCE(mi_enable, val);
	} else if (!strcmp(cmd, "efficiency") && !(val & ~MI_FILE_HINT)) {
		WRITE_ONCE(mi_efficiency, val);
	} else if (!strcmp(cmd, "fg_file_scan_threshold") &&
		   val >= 16 * MI_PAGES_MB && val <= totalram_pages() / 2) {
		WRITE_ONCE(mi_file_threshold, (unsigned long)val);
	} else {
		ret = -EINVAL;
	}
	mutex_unlock(&mi_event_lock);
	if (ret)
		return ret;
	return len;
}

static ssize_t info_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	ssize_t n;

	mutex_lock(&mi_event_lock);
	n = sysfs_emit(buf, "enable_flags: 0x%x\nefficiency_flags: 0x%x\n"
		       "fg_file_scan_threshold: %lu\nreclaim_times: %llu\n"
		       "total_reclaim_pages: %llu\nfile_scan_count: %lld\n",
		       mi_enable, mi_efficiency, mi_file_threshold, mi_events,
		       mi_pages, (long long)atomic64_read(&mi_file_hints));
	mutex_unlock(&mi_event_lock);
	return n;
}

/* Pin the TGID object, not its number. Prune dead entries on each update. */
static ssize_t pid_store(struct kobject *k, struct kobj_attribute *a,
			 const char *buf, size_t len)
{
	struct pid *id = NULL, *drop[MI_MAX_PIDS];
	bool clear, remove, found = false;
	int nr, i, empty = -1, count = 0, ret = 0;

	if (!len || memchr(buf, 0, len))
		return -EINVAL;
	clear = sysfs_streq(buf, "clear");
	remove = buf[0] == '-';
	if (!clear) {
		if (kstrtoint(buf + remove, 10, &nr) || nr <= 0)
			return -EINVAL;
		id = find_get_pid(nr);
		if (!id)
			return -ESRCH;
	}
	rcu_read_lock();
	spin_lock(&mi_pid_lock);
	for (i = 0; i < MI_MAX_PIDS; i++) {
		struct pid *old = mi_important[i];

		if (old && old == id)
			found = true;
		if (old && (clear || (remove && old == id) ||
			    !pid_task(old, PIDTYPE_TGID))) {
			drop[count++] = old;
			mi_important[i] = NULL;
		}
		if (!mi_important[i] && empty < 0)
			empty = i;
	}
	if (!clear && !remove && !found) {
		if (!pid_task(id, PIDTYPE_TGID))
			ret = -ESRCH;
		else if (empty < 0)
			ret = -ENOSPC;
		else
			mi_important[empty] = get_pid(id);
	}
	spin_unlock(&mi_pid_lock);
	rcu_read_unlock();
	while (count)
		put_pid(drop[--count]);
	put_pid(id);
	if (ret)
		return ret;
	return len;
}

static ssize_t pid_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	int i, n = 0;

	rcu_read_lock();
	spin_lock(&mi_pid_lock);
	for (i = 0; i < MI_MAX_PIDS; i++) {
		struct pid *id = mi_important[i];

		if (id && pid_task(id, PIDTYPE_TGID) && pid_vnr(id))
			n += sysfs_emit_at(buf, n, "%d\n", pid_vnr(id));
	}
	spin_unlock(&mi_pid_lock);
	rcu_read_unlock();
	return n;
}

static ssize_t proc_stats_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	return sysfs_emit(buf, "fg=%lld imp_pid=%lld skip_low_file=%lld\n",
			  (long long)atomic64_read(&mi_foreground),
			  (long long)atomic64_read(&mi_registered),
			  (long long)atomic64_read(&mi_low_file));
}

static ssize_t usage_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	return sysfs_emit(buf,
		"info: enable 0..3 (1 global, 2 efficiency), efficiency 0|4 (file first), "
		"fg_file_scan_threshold <pages>, reset_stats\n"
		"event: 4..256 MiB in multiples of four plus 0=mixed 1=file 2=anon 3=mixed\n"
		"pid: [+]tgid, -tgid, clear\n");
}

static struct kobj_attribute mi_info_attr = __ATTR(info, 0600, info_show, info_store);
static struct kobj_attribute mi_event_attr = __ATTR(event, 0600, event_show, event_store);
static struct kobj_attribute mi_pid_attr = __ATTR(pid, 0600, pid_show, pid_store);
static struct kobj_attribute mi_proc_attr = __ATTR(proc_stats, 0400, proc_stats_show, NULL);
static struct kobj_attribute mi_usage_attr = __ATTR_RO(usage);
static struct attribute *mi_reclaim_attrs[] = {
	&mi_info_attr.attr, &mi_event_attr.attr, &mi_pid_attr.attr,
	&mi_proc_attr.attr, &mi_usage_attr.attr, NULL
};
static const struct attribute_group mi_reclaim_group = {
	.name = "mi_reclaim",
	.attrs = mi_reclaim_attrs,
};

static int __init mi_reclaim_init(void)
{
	WRITE_ONCE(mi_file_threshold, max(16 * MI_PAGES_MB, totalram_pages() / 10));
	return sysfs_create_group(kernel_kobj, &mi_reclaim_group);
}
late_initcall(mi_reclaim_init);
