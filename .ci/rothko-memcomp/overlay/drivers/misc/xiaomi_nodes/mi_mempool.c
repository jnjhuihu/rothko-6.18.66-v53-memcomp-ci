// SPDX-License-Identifier: GPL-2.0-only
/* MiCode bixi-v-oss mi-perf/mi_mempool, adapted to the KG6 frozen-page
 * allocator. Single-node, order zero. The reserve owns ordinary referenced
 * pages until the final handoff. Do not use struct page union fields.
 */
#include <linux/cred.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/page_ref.h>
#include <linux/proc_fs.h>
#include <linux/rothko_mi6.h>
#include <linux/sched/signal.h>
#include <linux/shrinker.h>
#include <linux/vmstat.h>
#include <linux/workqueue.h>
#include <trace/hooks/mm.h>

#define MI_POOL_MAX 2048U
#define MI_REFILL_BATCH 64U
static struct page *mi_pages[MI_POOL_MAX];
static unsigned int mi_nr;
static unsigned long mi_pause;
static DEFINE_SPINLOCK(mi_pool_lock);

static bool mi_pool_match(unsigned int uid, const char *name, int adj)
{
	if (uid == 1000 && !strcmp(name, "system_server"))
		return adj <= -900;
	if ((uid == 1000 || uid == 1003) && adj <= -900 &&
	    (!strcmp(name, "surfaceflinger") || !strncmp(name, "composer", 8)))
		return true;
	if (uid >= 100000 || adj > 0)
		return false;
	return !strcmp(name, "com.miui.home") || !strcmp(name, ".globallauncher") ||
	       !strcmp(name, "ndroid.systemui");
}

static struct page *mi_pool_take(bool recall)
{
	struct page *page = NULL;
	unsigned long flags;

	spin_lock_irqsave(&mi_pool_lock, flags);
	if (recall)
		mi_pause = jiffies + 5 * HZ;
	if (mi_nr && (recall || READ_ONCE(mi6_pool))) {
		page = mi_pages[--mi_nr];
		mi_pages[mi_nr] = NULL;
		atomic64_dec(&mi6_counts[MI6_STOCK]);
	}
	spin_unlock_irqrestore(&mi_pool_lock, flags);
	return page;
}

static bool mi_pool_allowed(gfp_t mask, int order, int mt)
{
	/* Match allocator preparation, zone, tagging and migration type. */
	return !order && mt == MIGRATE_UNMOVABLE &&
		(mask & __GFP_DIRECT_RECLAIM) &&
		!(mask & (__GFP_DMA | __GFP_DMA32 | __GFP_HIGHMEM |
			  __GFP_THISNODE | __GFP_MOVABLE | __GFP_RECLAIMABLE |
			  __GFP_MEMALLOC | __GFP_ZEROTAGS | __GFP_SKIP_ZERO |
			  __GFP_SKIP_KASAN | __GFP_NOFAIL | __GFP_HIGH));
}

static void mi_mempool_alloc_reclaim(void *unused, gfp_t mask, int order,
				     int flags, int mt, struct page **out)
{
	struct page *page;
	struct task_struct *leader;
	bool registered;
	char name[TASK_COMM_LEN];

	if (!READ_ONCE(mi6_pool) || *out || !READ_ONCE(mi_nr) ||
	    !mi_pool_allowed(mask, order, mt) ||
	    (current->flags & (PF_KTHREAD | PF_EXITING | PF_MEMALLOC)))
		return;
	leader = current->group_leader;
	get_task_comm(name, leader);
	registered = mi6_registered(MI_POOL_ALLOC, current);
	if (!registered && !mi_pool_match(__kuid_val(current_uid()), name,
			   READ_ONCE(current->signal->oom_score_adj)))
		return;
	page = mi_pool_take(false);
	if (!page)
		return;
	/* KG6 sets the caller's initial reference after __alloc_pages_slowpath.
	 * Never export an extra reference or hand out a shared page.
	 */
	if (unlikely(!page_ref_freeze(page, 1))) {
		__free_page(page);
		mi6_count(MI6_DRAIN);
		return;
	}
	*out = page;
	mi6_count(MI6_HIT);
	if (registered)
		mi6_count(MI6_POOL_GPU);
}

static unsigned long mi_pool_count(struct shrinker *s, struct shrink_control *sc)
{
	unsigned int n = READ_ONCE(mi_nr);

	return n ? n : SHRINK_EMPTY;
}

static unsigned long mi_pool_drain(unsigned long budget)
{
	unsigned long i;

	for (i = 0; i < budget; i++) {
		struct page *page = mi_pool_take(true);

		if (!page)
			break;
		__free_page(page);
		mi6_count(MI6_DRAIN);
	}
	return i;
}

static unsigned long mi_pool_scan(struct shrinker *s, struct shrink_control *sc)
{
	return mi_pool_drain(sc->nr_to_scan);
}

static void mi_refill_work(struct work_struct *work);
static DECLARE_DELAYED_WORK(mi_refill, mi_refill_work);
static bool mi_pool_ready;

void mi_pool_toggle(void)
{
	if (READ_ONCE(mi_pool_ready))
		mod_delayed_work(system_wq, &mi_refill, 0);
}

static void mi_refill_work(struct work_struct *work)
{
	unsigned int i;
	unsigned long flags;
	bool again = false;

	if (!READ_ONCE(mi6_pool)) {
		if (READ_ONCE(mi_nr))
			mi_pool_drain(MI_POOL_MAX);
		return;
	}
	for (i = 0; i < MI_REFILL_BATCH; i++) {
		struct page *page;
		struct zone *zone;

		if (READ_ONCE(mi_nr) >= MI_POOL_MAX ||
		    time_before(jiffies, READ_ONCE(mi_pause)))
			break;
		/* No direct reclaim, kswapd wakeup or emergency reserves. */
		page = alloc_page((GFP_KERNEL & ~__GFP_RECLAIM) | __GFP_ZERO |
				  __GFP_NOWARN | __GFP_NOMEMALLOC);
		if (!page)
			break;
		zone = page_zone(page);
		if (zone_idx(zone) != ZONE_NORMAL ||
		    zone_page_state(zone, NR_FREE_PAGES) <= high_wmark_pages(zone) + MI_POOL_MAX) {
			__free_page(page);
			break;
		}
		spin_lock_irqsave(&mi_pool_lock, flags);
		if (READ_ONCE(mi6_pool) && mi_nr < MI_POOL_MAX &&
		    time_after_eq(jiffies, mi_pause)) {
			mi_pages[mi_nr++] = page;
			mi6_count(MI6_STOCK);
			mi6_count(MI6_REFILL);
			page = NULL;
		}
		spin_unlock_irqrestore(&mi_pool_lock, flags);
		if (page) {
			__free_page(page);
			break;
		}
	}
	again = i == MI_REFILL_BATCH && READ_ONCE(mi_nr) < MI_POOL_MAX;
	if (READ_ONCE(mi6_pool))
		schedule_delayed_work(&mi_refill, again ? msecs_to_jiffies(300) : 2 * HZ);
	else
		mi_pool_drain(MI_POOL_MAX);
}

static int __init mi_pool_init(void)
{
	struct shrinker *s = shrinker_alloc(0, "mi_mempool");
	int ret;

	if (!s)
		return -ENOMEM;
	mi_pause = jiffies;
	s->count_objects = mi_pool_count;
	s->scan_objects = mi_pool_scan;
	s->seeks = DEFAULT_SEEKS;
	ret = register_trace_android_vh_alloc_pages_reclaim_bypass(
		mi_mempool_alloc_reclaim, NULL);
	if (ret) {
		shrinker_free(s);
		return ret;
	}
	shrinker_register(s);
	WRITE_ONCE(mi_pool_ready, true);
	if (READ_ONCE(mi6_pool))
		mi_pool_toggle();
	return 0;
}
late_initcall(mi_pool_init);
MODULE_LICENSE("GPL");
