// SPDX-License-Identifier: GPL-2.0-only
/*
 * Memory portion of mi_kernel_monitor, based on MiCode
 * Xiaomi_Kernel_OpenSource 9e766bdbc268, drivers/xiaomi/mi_kernel_monitor/mm/mem.c.
 * Local monotonic timestamps avoid sharing vendor hook storage. No per-task
 * allocations, task pointers, user data or stack traces are retained.
 */
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/rothko_metis.h>
#include <linux/rothko_os4.h>
#include <linux/sched/rt.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>

enum trace_mem_class { TM_VIP, TM_RT, TM_OTH, TM_CLASSES };
static const char * const tm_groups[] = { "vip", "rt", "oth" };
static const char * const tm_names[] = {
	"direct_reclaim", "slowpath_alloc", "swapin", "swap_writepage"
};
static const char * const tm_suffix[] = {
	"min_cnt", "l_cnt", "m_cnt", "h_cnt", "f_cnt", "avg_ms", "avg_us", "max_ms"
};

struct tm_record {
	u64 count[5], total_us, max_us;
};

static struct tm_record tm_records[TM_CLASSES][ROTHKO_MEM_OPS];
static DEFINE_RAW_SPINLOCK(tm_lock);
static atomic64_t tm_wakes = ATOMIC64_INIT(0);
static atomic64_t tm_misses = ATOMIC64_INIT(0);
static bool tm_ready __read_mostly;
static bool tm_enabled __read_mostly = true;
module_param_named(enabled, tm_enabled, bool, 0600);

static int tm_class(void)
{
#ifdef ROTHKO_TASK_POLICY
	if (READ_ONCE(metis_vip(current)) ||
	    (READ_ONCE(metis_fbt(current)) & (METIS_VIP | METIS_VVIP)))
		return TM_VIP;
#endif
	return rt_task(current) ? TM_RT : TM_OTH;
}

static void tm_update(struct tm_record *r, u64 us)
{
	unsigned int bin = (us >= 1000) + (us >= 8000) +
			   (us >= 15000) + (us >= 30000);

	r->count[bin]++;
	r->total_us += us;
	r->max_us = max(r->max_us, us);
}

u64 rothko_mem_start(void)
{
	return READ_ONCE(tm_ready) && READ_ONCE(tm_enabled) ? ktime_get_ns() : 0;
}

void rothko_mem_finish(enum rothko_mem_op op, u64 start)
{
	unsigned long flags;
	u64 end;

	if (!start || !READ_ONCE(tm_enabled))
		return;
	end = ktime_get_ns();
	if (end < start)
		return;
	if (!raw_spin_trylock_irqsave(&tm_lock, flags)) {
		atomic64_inc(&tm_misses);
		return;
	}
	tm_update(&tm_records[tm_class()][op], (end - start) / NSEC_PER_USEC);
	raw_spin_unlock_irqrestore(&tm_lock, flags);
}

void rothko_mem_wakeup(void)
{
	if (READ_ONCE(tm_ready) && READ_ONCE(tm_enabled))
		atomic64_inc(&tm_wakes);
}

static int tm_lat_show(struct seq_file *m, void *unused)
{
	u64 totals[ROTHKO_MEM_OPS] = {};
	unsigned long flags;
	int i, j, k;

	for (i = 0; i < TM_CLASSES; i++) {
		for (j = 0; j < ROTHKO_MEM_OPS; j++) {
			struct tm_record r;
			char key[64];
			u64 n = 0, data[ARRAY_SIZE(tm_suffix)];

			raw_spin_lock_irqsave(&tm_lock, flags);
			r = tm_records[i][j];
			raw_spin_unlock_irqrestore(&tm_lock, flags);
			for (k = 0; k < 5; k++) {
				data[k] = r.count[k];
				n += r.count[k];
			}
			totals[j] += n;
			data[6] = n ? r.total_us / n : 0;
			data[5] = data[6] / 1000;
			data[7] = r.max_us / 1000;
			for (k = 0; k < ARRAY_SIZE(tm_suffix); k++) {
				scnprintf(key, sizeof(key), "%s_%s_lat_%s",
					  tm_groups[i], tm_names[j], tm_suffix[k]);
				seq_printf(m, "%-32s: %llu\n", key, data[k]);
			}
		}
	}
	seq_printf(m, "%-32s: %lld\n", "kswapd_cnt", (long long)atomic64_read(&tm_wakes));
	seq_printf(m, "%-32s: %llu\n", "direct_reclaim_cnt", totals[ROTHKO_MEM_DIRECT]);
	seq_printf(m, "%-32s: %llu\n", "slowpath_cnt", totals[ROTHKO_MEM_SLOW]);
	seq_printf(m, "%-32s: %llu\n", "swapin_cnt", totals[ROTHKO_MEM_IN]);
	seq_printf(m, "%-32s: %llu\n", "swap_writepage_cnt", totals[ROTHKO_MEM_OUT]);
	seq_printf(m, "%-32s: %lld\n", "dropped_cnt", (long long)atomic64_read(&tm_misses));
	return 0;
}

static ssize_t tm_enable_read(struct file *file, char __user *buf, size_t count,
			      loff_t *ppos)
{
	return simple_read_from_buffer(buf, count, ppos,
				       READ_ONCE(tm_enabled) ? "1\n" : "0\n", 2);
}

static ssize_t tm_enable_write(struct file *file, const char __user *buf,
			       size_t count, loff_t *ppos)
{
	bool on;
	int ret = kstrtobool_from_user(buf, count, &on);

	if (ret)
		return ret;
	WRITE_ONCE(tm_enabled, on);
	return count;
}

static ssize_t tm_reset_write(struct file *file, const char __user *buf,
			      size_t count, loff_t *ppos)
{
	unsigned long flags;
	bool reset;
	int ret = kstrtobool_from_user(buf, count, &reset);

	if (ret)
		return ret;
	if (reset) {
		raw_spin_lock_irqsave(&tm_lock, flags);
		memset(tm_records, 0, sizeof(tm_records));
		atomic64_set(&tm_wakes, 0);
		atomic64_set(&tm_misses, 0);
		raw_spin_unlock_irqrestore(&tm_lock, flags);
	}
	return count;
}

static const struct proc_ops tm_enable_ops = {
	.proc_read = tm_enable_read,
	.proc_write = tm_enable_write,
	.proc_lseek = default_llseek,
};
static const struct proc_ops tm_reset_ops = {
	.proc_write = tm_reset_write,
};

static int __init rothko_trace_mem_init(void)
{
	struct proc_dir_entry *root, *dir;

	root = proc_mkdir("mi_kernel", NULL);
	if (!root)
		return -ENOMEM;
	dir = proc_mkdir("trace_mem", root);
	if (!dir || !proc_create_single("lat_info", 0444, dir, tm_lat_show) ||
	    !proc_create("enable", 0600, dir, &tm_enable_ops) ||
	    !proc_create("reset", 0200, dir, &tm_reset_ops)) {
		proc_remove(root);
		return -ENOMEM;
	}
	WRITE_ONCE(tm_ready, true);
	return 0;
}
late_initcall(rothko_trace_mem_init);
MODULE_LICENSE("GPL");
