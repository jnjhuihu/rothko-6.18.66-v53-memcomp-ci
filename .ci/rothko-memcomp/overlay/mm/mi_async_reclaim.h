/* SPDX-License-Identifier: GPL-2.0-only */
/* MiCode piano-w-oss mi_async_reclaim, KG6 adaptation private to vmscan.
 * No extra folio flag bits. Only the restricted file case is unambiguous.
 */
#define MI_RETRY_MAX 256U
static LIST_HEAD(mi_retry_list);
static DEFINE_SPINLOCK(mi_retry_lock);
static DECLARE_WAIT_QUEUE_HEAD(mi_retry_wait);
static unsigned int mi_retry_nr;
static struct task_struct *mi_retry_task;

static bool mi_retry_eligible(struct folio *folio, struct scan_control *sc)
{
	return READ_ONCE(mi6_retry) && READ_ONCE(mi_retry_task) &&
	       current != READ_ONCE(mi_retry_task) && !sc->target_mem_cgroup &&
	       !sc->proactive && sc->may_unmap && !sc->order &&
	       folio_is_file_lru(folio) && !folio_test_anon(folio) &&
	       !folio_test_large(folio) && !folio_test_dirty(folio) &&
	       !folio_test_writeback(folio) && !folio_test_mlocked(folio) &&
	       !folio_test_unevictable(folio) && !folio_test_lru(folio) &&
	       !folio_test_active(folio) && !folio_test_private(folio);
}

/* On success the producer transfers exactly its isolation reference and
 * must never access this folio again. On failure normal putback owns it.
 */
static bool mi_retry_enqueue(struct folio *folio)
{
	unsigned long flags;
	bool accepted = false;

	spin_lock_irqsave(&mi_retry_lock, flags);
	if (READ_ONCE(mi6_retry) && mi_retry_nr < MI_RETRY_MAX) {
		list_add_tail(&folio->lru, &mi_retry_list);
		mi_retry_nr++;
		mi6_count(MI6_QUEUED);
		accepted = true;
	} else {
		mi6_count(MI6_BUSY);
	}
	spin_unlock_irqrestore(&mi_retry_lock, flags);
	if (accepted)
		wake_up_interruptible(&mi_retry_wait);
	return accepted;
}

static int mi_retry_worker(void *arg)
{
	set_user_nice(current, 10);
	set_freezable();
	while (!kthread_should_stop()) {
		struct folio *folio;
		unsigned long flags, freed = 0;
		LIST_HEAD(batch);
		struct reclaim_stat stat;
		struct scan_control sc = {
			.gfp_mask = GFP_NOFS,
			.may_unmap = 1,
			.no_demotion = 1,
			.priority = DEF_PRIORITY,
		};

		wait_event_freezable(mi_retry_wait,
			READ_ONCE(mi_retry_nr) || kthread_should_stop());
		if (kthread_should_stop())
			break;
		spin_lock_irqsave(&mi_retry_lock, flags);
		if (!mi_retry_nr) {
			spin_unlock_irqrestore(&mi_retry_lock, flags);
			continue;
		}
		folio = lru_to_folio(&mi_retry_list);
		list_move(&folio->lru, &batch);
		mi_retry_nr--;
		spin_unlock_irqrestore(&mi_retry_lock, flags);

		if (READ_ONCE(mi6_retry) && !folio_test_dirty(folio) &&
		    !folio_test_writeback(folio) && !folio_test_active(folio) &&
		    folio_evictable(folio)) {
			unsigned int saved = memalloc_noreclaim_save();

			/* The generic KG6 reclaim_pages() ignores references.
			 * Retry with normal reference checks and no swap or writeback.
			 */
			freed = shrink_folio_list(&batch, folio_pgdat(folio), &sc,
						  &stat, false, NULL);
			memalloc_noreclaim_restore(saved);
		}
		while (!list_empty(&batch)) {
			folio = lru_to_folio(&batch);
			list_del(&folio->lru);
			folio_putback_lru(folio);
		}
		atomic64_add(freed, &mi6_counts[MI6_FREED]);
		mi6_count(MI6_RETRIED);
		cond_resched();
	}
	return 0;
}

static int __init mi_async_init(void)
{
	struct task_struct *t = kthread_run(mi_retry_worker, NULL, "kshrink_lruvecd");

	if (IS_ERR(t))
		return PTR_ERR(t);
	WRITE_ONCE(mi_retry_task, t);
	return 0;
}
late_initcall(mi_async_init);
