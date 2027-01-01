// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2024 Xiaomi Ltd.
 */
#define pr_fmt(fmt) "shrink_async: " fmt

#include <linux/swap.h>
#include <linux/memcontrol.h>
#include <linux/kthread.h>
#include <linux/sched/signal.h>
#include <linux/mmzone.h>
#include <linux/node.h>
#include <linux/jiffies.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/gfp.h>
#include <linux/types.h>
#include <linux/cpufreq.h>
#include <linux/freezer.h>
#include <linux/wait.h>
#include <linux/errno.h>
#include <linux/time.h>
#include <linux/stat.h>
#include <linux/init.h>
#include <linux/sched.h>
#include <linux/sched/loadavg.h>
#include <linux/sched/stat.h>
#include <linux/module.h>
#include <trace/hooks/vmscan.h>


#define SHRINK_SLABD_NAME "kshrink_slabd"
extern unsigned long shrink_slab(gfp_t gfp_mask, int nid,
				 struct mem_cgroup *memcg,
				 int priority);

static int kshrink_slabd_pid;
static struct task_struct *shrink_slabd_tsk = NULL;
static bool async_shrink_slabd_setup = false;
static wait_queue_head_t shrink_slabd_wait;

struct async_slabd_parameter {
	struct mem_cgroup *shrink_slabd_memcg;
	gfp_t shrink_slabd_gfp_mask;
	atomic_t shrink_slabd_runnable;
	int shrink_slabd_nid;
	int priority;
};
static struct async_slabd_parameter asp;
static atomic64_t slabd_queued = ATOMIC64_INIT(0);
static atomic64_t slabd_done = ATOMIC64_INIT(0);
static atomic64_t slabd_skipped = ATOMIC64_INIT(0);
static atomic64_t slabd_inline = ATOMIC64_INIT(0);
static atomic64_t slabd_bypass = ATOMIC64_INIT(0);
static int slabd_show(struct seq_file *m, void *v)
{
	seq_printf(m, "queued=%lld done=%lld skipped=%lld inline_fallback=%lld foreground_bypass=%lld busy=%d\n",
		   atomic64_read(&slabd_queued), atomic64_read(&slabd_done),
		   atomic64_read(&slabd_skipped), atomic64_read(&slabd_inline),
		   atomic64_read(&slabd_bypass), atomic_read(&asp.shrink_slabd_runnable));
	return 0;
}


static bool is_shrink_slabd_task(struct task_struct *tsk)
{
	return tsk->pid == kshrink_slabd_pid;
}

static bool wakeup_shrink_slabd(gfp_t gfp_mask, int nid,
				 struct mem_cgroup *memcg,
				 int priority)
{
	/* Reserve before writing parameters. Hold the cgroup across dispatch. */
	if (atomic_cmpxchg(&asp.shrink_slabd_runnable, 0, -1))
		return false;
	if (!mem_cgroup_tryget_online(memcg)) {
		atomic_set_release(&asp.shrink_slabd_runnable, 0);
		return false;
	}

	asp.shrink_slabd_gfp_mask = gfp_mask;
	asp.shrink_slabd_nid = nid;
	asp.shrink_slabd_memcg = memcg;
	asp.priority = priority;
	atomic64_inc(&slabd_queued);
	atomic_set_release(&asp.shrink_slabd_runnable, 1);

	wake_up_interruptible(&shrink_slabd_wait);

	return true;
}

static void set_async_slabd_cpus(void)
{
	struct cpumask mask;
	struct cpumask *cpumask = &mask;
	pg_data_t *pgdat = NODE_DATA(0);
	unsigned int cpu = 0, cpufreq_max_tmp = 0;
	struct cpufreq_policy *policy_max = NULL;
	static bool set_slabd_cpus_success = false;

	if (likely(set_slabd_cpus_success))
		return;
	for_each_possible_cpu(cpu) {
		struct cpufreq_policy *policy = cpufreq_cpu_get(cpu);

		if (policy == NULL)
			continue;

		if (policy->cpuinfo.max_freq >= cpufreq_max_tmp) {
			cpufreq_max_tmp = policy->cpuinfo.max_freq;
			if (policy_max)
				cpufreq_cpu_put(policy_max);
			policy_max = policy;
		} else {
			cpufreq_cpu_put(policy);
		}
	}
	if (!policy_max)
		return;

	cpumask_copy(cpumask, cpumask_of_node(pgdat->node_id));
	cpumask_andnot(cpumask, cpumask, policy_max->related_cpus);
	cpufreq_cpu_put(policy_max);

	if (!cpumask_empty(cpumask)) {
		set_cpus_allowed_ptr(shrink_slabd_tsk, cpumask);
		set_slabd_cpus_success = true;
	}
}

static int kshrink_slabd_func(void *p)
{
	struct mem_cgroup *memcg;
	gfp_t gfp_mask;
	int nid, priority;
	/*
	 * Tell the memory management that we're a "memory allocator",
	 * and that if we need more memory we should get access to it
	 * regardless (see "__alloc_pages()"). "kswapd" should
	 * never get caught in the normal page freeing logic.
	 *
	 * (Kswapd normally doesn't need memory anyway, but sometimes
	 * you need a small amount of memory in order to be able to
	 * page out something else, and this flag essentially protects
	 * us from recursively trying to free more memory as we're
	 * trying to free the first piece of memory in the first place).
	 */
	current->flags |= PF_MEMALLOC | PF_KSWAPD;
	set_freezable();

	while (!kthread_should_stop()) {
		wait_event_freezable(shrink_slabd_wait,
			atomic_read_acquire(&asp.shrink_slabd_runnable) == 1 ||
			kthread_should_stop());
		if (atomic_read_acquire(&asp.shrink_slabd_runnable) != 1)
			continue;

		set_async_slabd_cpus();

		nid = asp.shrink_slabd_nid;
		gfp_mask = asp.shrink_slabd_gfp_mask;
		priority = asp.priority;
		memcg = asp.shrink_slabd_memcg;
		if (node_online(nid) && (!memcg || mem_cgroup_online(memcg))) {
			shrink_slab(gfp_mask, nid, memcg, priority);
			atomic64_inc(&slabd_done);
		} else {
			atomic64_inc(&slabd_skipped);
		}
		mem_cgroup_put(memcg);
		atomic_set_release(&asp.shrink_slabd_runnable, 0);
	}
	current->flags &= ~(PF_MEMALLOC | PF_KSWAPD);

	return 0;
}


static void should_shrink_async(void *data, gfp_t gfp_mask, int nid,
			struct mem_cgroup *memcg, int priority, bool *bypass)
{
	static unsigned long prev_jiffies = 0;
	unsigned long curr_jiffies = 0;
	unsigned long diff_jiffies = 0;

	if (!current_is_kswapd() &&
		!is_shrink_slabd_task(current) &&
		(current->group_leader->signal->oom_score_adj == 0 ||
			(strcmp(current->group_leader->comm, "com.miui.home") == 0))) {
		atomic64_inc(&slabd_bypass);
		*bypass = true;
		return;
	}

	if (unlikely(!async_shrink_slabd_setup)) {
		*bypass = false;
		return;
	}

	curr_jiffies = jiffies;
	diff_jiffies = curr_jiffies - xchg(&prev_jiffies, curr_jiffies);
	if ((long)diff_jiffies < 0)
		diff_jiffies = 0;

	if (is_shrink_slabd_task(current) || (diff_jiffies < HZ*1)) {
		*bypass = false;
	} else {
		*bypass = wakeup_shrink_slabd(gfp_mask, nid, memcg, priority);
		if (!*bypass)
			atomic64_inc(&slabd_inline);
	}
}

static int register_shrink_async_vendor_hooks(void)
{
	int ret = 0;

	ret = register_trace_android_vh_shrink_slab_bypass(should_shrink_async, NULL);
	if (ret != 0) {
		pr_err("register_trace_android_vh_shrink_slab_bypass failed! ret=%d\n", ret);
		goto out;
	}
out:
	return ret;
}

static void unregister_shrink_async_vendor_hooks(void)
{
	unregister_trace_android_vh_shrink_slab_bypass(should_shrink_async, NULL);

	return;
}


static int __init shrink_async_init(void)
{
	int ret = 0;

	init_waitqueue_head(&shrink_slabd_wait);

	shrink_slabd_tsk = kthread_run(kshrink_slabd_func, NULL, SHRINK_SLABD_NAME);
	if (IS_ERR_OR_NULL(shrink_slabd_tsk)) {
		pr_err("Failed to start shrink_slabd on node 0\n");
		ret = PTR_ERR(shrink_slabd_tsk);
		shrink_slabd_tsk = NULL;
		return ret;
	}

	kshrink_slabd_pid = shrink_slabd_tsk->pid;
	async_shrink_slabd_setup = true;
	ret = register_shrink_async_vendor_hooks();
	if (ret) {
		async_shrink_slabd_setup = false;
		kthread_stop(shrink_slabd_tsk);
		return ret;
	}
	proc_create_single("kshrink_slabd", 0444, NULL, slabd_show);
	return 0;
}

static void __exit shrink_async_exit(void)
{
	unregister_shrink_async_vendor_hooks();
	tracepoint_synchronize_unregister();
	remove_proc_entry("kshrink_slabd", NULL);
	kthread_stop(shrink_slabd_tsk);
	if (atomic_read(&asp.shrink_slabd_runnable) == 1)
		mem_cgroup_put(asp.shrink_slabd_memcg);

	pr_info("shrink_async exit succeed!\n");

	return;
}

module_init(shrink_async_init);
module_exit(shrink_async_exit);

MODULE_LICENSE("GPL v2");
