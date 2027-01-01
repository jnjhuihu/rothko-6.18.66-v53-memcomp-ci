// SPDX-License-Identifier: GPL-2.0-only
/* Aggregate KG6 counters only. No task identifiers, application names or paths. */
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/rothko_mi6.h>

atomic64_t mi6_counts[MI6_EVENTS];
bool mi6_scene = IS_ENABLED(CONFIG_ROTHKO_MI_MEM_ENGINE);
bool mi6_exit = IS_ENABLED(CONFIG_ROTHKO_MI_PROC_EXIT);
bool mi6_binder = IS_ENABLED(CONFIG_ROTHKO_MI_BINDER_PRIO);
bool mi6_pool = IS_ENABLED(CONFIG_ROTHKO_MI_MEMPOOL);
bool mi6_retry = IS_ENABLED(CONFIG_ROTHKO_MI_ASYNC_RECLAIM);

#ifdef CONFIG_ROTHKO_MI_MEM_ENGINE
module_param_named(mi_mem_engine, mi6_scene, bool, 0644);
#endif
#ifdef CONFIG_ROTHKO_MI_PROC_EXIT
module_param_named(mi_proc_exit, mi6_exit, bool, 0644);
#endif
#ifdef CONFIG_ROTHKO_MI_BINDER_PRIO
module_param_named(binder_prio, mi6_binder, bool, 0644);

static int mi6_link_set(const char *val, const struct kernel_param *kp)
{
	unsigned int mode;
	int ret = kstrtouint(val, 10, &mode);

	return ret ? ret : mi6_metis_set_mode(mode);
}

static const struct kernel_param_ops mi6_link_ops = {
	.set = mi6_link_set,
	.get = param_get_uint,
};
module_param_cb(metis_link_mode, &mi6_link_ops, &mi6_metis_mode, 0644);
MODULE_PARM_DESC(metis_link_mode, "Metis link gates: 0 off, 1 on, 2 follow last system requests");
#endif
#ifdef CONFIG_ROTHKO_MI_MEMPOOL
static int mi6_pool_set(const char *value, const struct kernel_param *kp)
{
	int ret = param_set_bool(value, kp);

	if (!ret)
		mi_pool_toggle();
	return ret;
}

static const struct kernel_param_ops mi6_pool_ops = {
	.set = mi6_pool_set,
	.get = param_get_bool,
};
module_param_cb(mi_mempool, &mi6_pool_ops, &mi6_pool, 0644);
#endif
#ifdef CONFIG_ROTHKO_MI_ASYNC_RECLAIM
module_param_named(mi_async_reclaim, mi6_retry, bool, 0644);
#endif

#if defined(CONFIG_ROTHKO_MI_BINDER_PRIO) || defined(CONFIG_ROTHKO_MI_MEMPOOL)
#include "mi_services.h"
#endif

static int mi6_show(struct seq_file *m, void *data)
{
	static const char * const names[] = {
		"scene_start", "watermark_hits", "exit_nice", "binder_hints",
		"pool_refill", "pool_hits", "pool_drain", "pool_pages",
		"retry_queued", "retry_completed", "retry_reclaimed", "retry_full",
		"limit_updates", "boost_updates", "service_registrations",
		"binder_graphics", "pool_graphics",
		"reserve_pid_writes", "metis_gate_writes", "retry_rmap_busy",
	};
	unsigned int i;

	BUILD_BUG_ON(ARRAY_SIZE(names) != MI6_EVENTS);
	for (i = 0; i < MI6_EVENTS; ++i)
		seq_printf(m, "%s=%lld\n", names[i], atomic64_read(&mi6_counts[i]));
#ifdef CONFIG_ROTHKO_MI_BINDER_PRIO
	seq_printf(m, "metis_link_mode=%u\nmetis_requested_mask=%u\n",
		   READ_ONCE(mi6_metis_mode), mi6_metis_requested());
	seq_printf(m, "allocator_ready=%d\ncomposer_ready=%d\nmali_ready=%d\n",
		   !!mi6_id_get(&mi_ids[MI_GALLOC]), !!mi6_id_get(&mi_ids[MI_COMPOSER]),
		   !!mi6_id_get(&mi_ids[MI_MALI]));
#endif
#ifdef CONFIG_ROTHKO_MI_MEMPOOL
	seq_printf(m, "pool_allocator_ready=%d\n", !!mi6_id_get(&mi_ids[MI_POOL_ALLOC]));
#endif
	return 0;
}

static int __init mi6_init(void)
{
	return proc_create_single("mi6_status", 0444, NULL, mi6_show) ? 0 : -ENOMEM;
}
module_init(mi6_init);
MODULE_LICENSE("GPL");
