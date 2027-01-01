// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020-2022 Oplus. All rights reserved.
 * Adapted from klarnet2009/dada-closed-modules 3c6328d3485a,
 * ported/dynamic_readahead/dynamic_readahead.c. 6.18 / MT6989.
 */
#include <linux/bitmap.h>
#include <linux/cgroup.h>
#include <linux/cred.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/pagemap.h>
#include <linux/sched.h>
#include <linux/sched/rt.h>
#include <linux/vmstat.h>
#include <trace/hooks/mm.h>
#include "internal.h"

#define FA_UID_BASE	10000U
#define FA_UID_COUNT	512U

static bool enable __read_mostly = true;
static bool ra_close_large_folio_enable __read_mostly;
static bool ra_ready __read_mostly;
static DECLARE_BITMAP(fault_around_bitmap, FA_UID_COUNT);
static bool have_exclusions __read_mostly;
static atomic64_t ra_cuts = ATOMIC64_INIT(0);
static atomic64_t mmap_cuts = ATOMIC64_INIT(0);
static atomic64_t fa_skips = ATOMIC64_INIT(0);
static atomic64_t erofs_skips = ATOMIC64_INIT(0);

static bool pressure_background(void)
{
	struct cgroup *group;
	struct zone *zone;
	unsigned long high = 0;
	char name[sizeof("background") + 1];
	int len;

	if (!READ_ONCE(ra_ready) || !READ_ONCE(enable) ||
	    READ_ONCE(current->policy) != SCHED_NORMAL ||
	    (current->flags & PF_KTHREAD) || rt_task(current))
		return false;
	for_each_populated_zone(zone)
		high += high_wmark_pages(zone);
	if (global_zone_page_state(NR_FREE_PAGES) >= high)
		return false;

	rcu_read_lock();
	group = task_cgroup(current, cpuset_cgrp_id);
	len = group ? cgroup_name(group, name, sizeof(name)) : -ENOENT;
	rcu_read_unlock();
	return len == sizeof("background") - 1 && !strcmp(name, "background");
}

unsigned long rothko_ra_cap(unsigned long window, unsigned long limit,
			    unsigned long requested)
{
	if (!requested || limit != window || limit <= 8 ||
	    requested >= limit || !pressure_background())
		return limit;
	atomic64_inc(&ra_cuts);
	return max(requested, max(8UL, limit / 2));
}

/* Only shrink a default window containing the fault. Keep the VMA lower
 * bound and any existing end boundary, including near offset zero.
 */
static void adjust_readaround(void *unused, unsigned int pages, pgoff_t offset,
			      pgoff_t *start, unsigned int *size, unsigned int *async)
{
	unsigned int half;
	pgoff_t shift;

	if (pages <= 8 || *size != pages || *async != pages / 4 ||
	    offset < *start || offset - *start >= pages || !pressure_background())
		return;
	half = max(8U, pages / 2);
	shift = offset - *start;
	shift -= min_t(pgoff_t, shift, half / 2);
	*start += min_t(pgoff_t, shift, pages - half);
	*size = half;
	*async = half / 4;
	atomic64_inc(&mmap_cuts);
}

static void erofs_bypass(void *unused, struct readahead_control *rac,
			 struct file_ra_state *ra, int order, gfp_t *gfp, bool *bypass)
{
	if (!READ_ONCE(ra_ready) || !READ_ONCE(enable) ||
	    !READ_ONCE(ra_close_large_folio_enable) || *bypass)
		return;
	if (rac && rac->mapping && rac->mapping->host &&
	    rac->mapping->host->i_sb &&
	    rac->mapping->host->i_sb->s_magic == EROFS_SUPER_MAGIC_V1) {
		*bypass = true;
		atomic64_inc(&erofs_skips);
	}
}

/* Keep the owner's 512 app slots distinct from system and work-profile
 * UIDs. Do not enable fault-around if another policy disabled it.
 */
static void adjust_fault_around(void *unused, struct vm_fault *vmf, bool *around)
{
	u32 uid;

	if (!READ_ONCE(have_exclusions) || !READ_ONCE(enable) ||
	    !READ_ONCE(ra_ready) || !*around)
		return;
	uid = __kuid_val(current_uid());
	if (uid >= FA_UID_BASE && uid - FA_UID_BASE < FA_UID_COUNT &&
	    test_bit(uid - FA_UID_BASE, fault_around_bitmap)) {
		*around = false;
		atomic64_inc(&fa_skips);
	}
}

static int fa_set(const char *val, const struct kernel_param *kp)
{
	unsigned int uid, i;
	int ret = kstrtouint(val, 10, &uid);

	if (ret)
		return ret;
	if (!uid) {
		WRITE_ONCE(have_exclusions, false);
		for (i = 0; i < FA_UID_COUNT; i++)
			clear_bit(i, fault_around_bitmap);
		return 0;
	}
	if (uid < FA_UID_BASE)
		return -EINVAL;
	if (uid - FA_UID_BASE >= FA_UID_COUNT)
		return -ENOSPC;
	set_bit(uid - FA_UID_BASE, fault_around_bitmap);
	WRITE_ONCE(have_exclusions, true);
	return 0;
}

static int fa_get(char *buf, const struct kernel_param *kp)
{
	unsigned int i;
	int len = 0;

	for (i = 0; i < FA_UID_COUNT; i++)
		if (test_bit(i, fault_around_bitmap))
			len += scnprintf(buf + len, PAGE_SIZE - len, "%u\n", FA_UID_BASE + i);
	return len;
}

static int ra_stats_get(char *buf, const struct kernel_param *kp)
{
	return scnprintf(buf, PAGE_SIZE,
			 "ready=%u read_cuts=%lld mmap_cuts=%lld fault_skips=%lld erofs_skips=%lld\n",
			 READ_ONCE(ra_ready), (long long)atomic64_read(&ra_cuts),
			 (long long)atomic64_read(&mmap_cuts), (long long)atomic64_read(&fa_skips),
			 (long long)atomic64_read(&erofs_skips));
}

static const struct kernel_param_ops fa_ops = { .set = fa_set, .get = fa_get };
static const struct kernel_param_ops ra_stats_ops = { .get = ra_stats_get };
MODULE_PARM_DESC(enable, "Enable background readahead and selected exclusions");
module_param(enable, bool, 0600);
module_param(ra_close_large_folio_enable, bool, 0600);
module_param_cb(fault_around, &fa_ops, NULL, 0600);
module_param_cb(stats, &ra_stats_ops, NULL, 0400);

static int __init rothko_dynamic_ra_init(void)
{
	int ret;

	ret = register_trace_android_vh_tune_mmap_readaround(adjust_readaround, NULL);
	if (ret)
		return ret;
	ret = register_trace_android_vh_page_cache_ra_order_bypass(erofs_bypass, NULL);
	if (ret)
		goto drop_mmap;
	ret = register_trace_android_vh_should_fault_around(adjust_fault_around, NULL);
	if (ret)
		goto drop_erofs;
	WRITE_ONCE(ra_ready, true);
	return 0;

drop_erofs:
	unregister_trace_android_vh_page_cache_ra_order_bypass(erofs_bypass, NULL);
drop_mmap:
	unregister_trace_android_vh_tune_mmap_readaround(adjust_readaround, NULL);
	return ret;
}
late_initcall(rothko_dynamic_ra_init);
MODULE_LICENSE("GPL");
