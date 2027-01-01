// SPDX-License-Identifier: GPL-2.0-only
/*
 * HyperOS Launch Boost for rothko (Android 17, 6.18, 4 KiB).
 * Adapted from fanziyun/Sailboat_kernel_5.15 cf4708f6e67654a4251f5cfdfcc99bc9f7255a9b
 * (files/drivers/misc/iorap2.c and iorap2_v3.h, GPL-2.0-only).
 * See also Yawn719/k70-kernel-6.18 c868fafc6dd435dd9aecbf7b4b99e4f3940f7767
 * for the 6.18 hooks, OS4 version line and public code path filter.
 * MiCode/MTK_kernel_device_modules aca93549aa3b88cc2f271818ca7c071efc475e5a
 * drivers/misc/xiaomi/iorap2: mi_lb_def.h, launch_boost_{collect,flush,preread}.c,
 * pte_hot_preread.{c,h}. One device, one capture stream, separate encoders.
 * Cold launch: port add_pid_to_pids(), is_app_collec_pids(),
 * mi_lb_pagecache_collect() and mi_lb_do_compile() from MiCode
 * launch_boost_collect.c (tanzanite-w-oss, blob 3f6c85452d8c).
 * Use pinned identities, two bounded contexts and the KG6 filemap hooks.
 * The V3 ordered-range protocol remains a rothko compatibility extension.
 */
#include <linux/bitmap.h>
#include <linux/compat.h>
#include <linux/sched.h>
#include <linux/sizes.h>
#include <linux/build_bug.h>
#include <linux/cred.h>
#include <linux/dcache.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/jiffies.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/pagemap.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pid.h>
#include <linux/proc_fs.h>
#include <linux/rcupdate.h>
#include <linux/sched/signal.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/user_namespace.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <trace/hooks/mm.h>

#include <linux/pagewalk.h>
#include <linux/hugetlb.h>
#include <linux/sched/mm.h>
#include <linux/sched/task.h>
#include <linux/fadvise.h>
#include <linux/mman.h>
#include <linux/ktime.h>
#include <linux/magic.h>
#include <linux/pgtable.h>
#include <linux/uidgid.h>
#include <linux/vmstat.h>

/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2024-2024 XRing Technologies Co., Ltd.
 *
 * This software is licensed under the terms of the GNU General Public
 * License version 2, as published by the Free Software Foundation, and
 * may be copied, distributed, and modified under those terms.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 */
#define LB_DEV_NAME	"iorap_dev"
#define PREREAD_FILE_SIZE (2048 * 1024 * 1024UL)

#define PREREAD_THREAD_CNT 1

#define MAX_APPS_LIST 100
#define MAX_COLLECT_PIDS 5

#define LB_MAGIC 'L'

#define LB_COLLECT	_IOWR(LB_MAGIC, 0x1, struct lb_owner)
#define LB_PREREAD	_IOWR(LB_MAGIC, 0x2, struct lb_owner)
#define LB_CLEAR	_IOWR(LB_MAGIC, 0x3, struct lb_owner)
#define LB_FLUSH	_IOWR(LB_MAGIC, 0x4, struct lb_owner)
#define LB_STOP	_IOWR(LB_MAGIC, 0x5, struct lb_owner)
#define LB_ABORT	_IOWR(LB_MAGIC, 0x6, struct lb_owner)
#define LB_GET_PREREAD_INFO_SIZE	_IOWR(LB_MAGIC, 0x7, struct lb_owner)
#define LB_GET_PREREAD_INFO   		_IOWR(LB_MAGIC, 0x8, struct lb_owner)
#define LB_GET_APP_NAMES			_IOWR(LB_MAGIC, 0x9, struct lb_owner)

#define LB_PTE_SNAPSHOT	_IOWR(LB_MAGIC, 0x10, struct lb_owner)
#define LB_PTE_PREREAD	_IOWR(LB_MAGIC, 0x11, struct lb_owner)
#define LB_PTE_STOP	_IOWR(LB_MAGIC, 0x12, struct lb_owner)
#define LB_PTE_INTERRUPT	_IOWR(LB_MAGIC, 0x13, struct lb_owner)


enum APP_LAUNCH_CMD {
	APP_LAUNCH_NONE = 0,
	APP_COLLECT_START,
	APP_PREREAD_START,
	APP_LAUNCH_FINISH,
	APP_LAUNCH_ABORT,
	APP_LAUNCH_MAX
};

struct lb_owner {
	unsigned int uid;
	int pid;
	char package_name[256];
};

struct lb_app_list {
	unsigned int app_nums;
	struct lb_owner owner[MAX_APPS_LIST];
};

typedef struct lb_app_preread_file_info {
	struct timespec64 i_mtime;
	unsigned long i_ino;
	loff_t i_size;
	char file_path[256];
	unsigned int bitmap_longs;
	unsigned long bitmaps[];
}app_preread_file_info;

struct lb_app_preread_info {
	struct lb_owner owner;
	unsigned int files;
	unsigned long file_info_buf_size;
	/* followed by variable-sized app_preread_file_info entries */
};

struct lb_app_preread_info_size {
	struct lb_owner owner;
	unsigned long info_size;
};

#define IORAP2_V3_CANCEL LB_ABORT
#define IORAP2_V3_START LB_COLLECT
#define IORAP2_V3_CLEAR LB_CLEAR
#define IORAP2_V3_FINISH LB_STOP
#define IORAP2_V3_GET_SIZE LB_GET_PREREAD_INFO_SIZE
#define IORAP2_V3_GET_RECORD LB_GET_PREREAD_INFO
#define IORAP2_V3_GET_VERSION	0x80044c14U
#define IORAP2_V3_VERSION	0x00030000U
#define IORAP2_V3_NAME_BYTES	256
#define IORAP2_V3_PAGE_SHIFT	12

enum iorap2_v3_mode {
	IORAP2_V3_SEQUENTIAL = 0,
	IORAP2_V3_REAL_TIMING = 1,
};

struct iorap2_v3_collect {
	__le32 uid;
	__le32 pid;
	char package[IORAP2_V3_NAME_BYTES];
};

struct iorap2_v3_query {
	__u8 mode;
	__u8 reserved0[3];
	__le32 uid;
	__le32 reserved1;
	char package[IORAP2_V3_NAME_BYTES];
	__le32 reserved2;
	/* The ioctl command encodes 0x108, not this record's size. */
	__le64 total_bytes;
	__le32 file_count;
	__le32 path_bytes;
	__le32 mtime_bytes;
	__le32 range_count;
	__le32 range_bytes;
	__le32 reserved3;
	__u8 payload[];
};

struct iorap2_v3_seq_file {
	__le32 mtime_sec;
	__u8 metadata[20];
	__le32 page_count;
	__le32 reserved0;
	char path[IORAP2_V3_NAME_BYTES];
	__le32 bitmap_words;
	__le32 reserved1;
	__le64 bitmap[];
};

struct iorap2_v3_range {
	__le16 file_index;
	__le16 reserved;
	__le32 first_page;
	__le32 end_page_exclusive;
};

#define IORAP2_SESSIONS		2
#define IORAP2_RECORDS		12
#define IORAP2_FILES		48
#define IORAP2_EVENTS		2048
#define IORAP2_FILE_PAGES	524288U
#define IORAP2_RECORD_BYTES	SZ_1M
#define MI_LB_COLLECT_TIME	msecs_to_jiffies(2000)
#define MI_LB_UID_TIME		msecs_to_jiffies(512)
#define MI_LB_HOT_SWEEP		(10 * HZ)
#define IORAP2_SIZE_BYTES	offsetof(struct iorap2_v3_query, file_count)

static_assert(PAGE_SHIFT == IORAP2_V3_PAGE_SHIFT);
static_assert(sizeof(struct iorap2_v3_collect) == 0x108);
static_assert(IORAP2_SIZE_BYTES == 0x118);
static_assert(sizeof(struct iorap2_v3_query) == 0x130);
static_assert(offsetof(struct iorap2_v3_seq_file, bitmap) == 0x128);
static_assert(sizeof(struct iorap2_v3_range) == 0xc);
static_assert(sizeof(struct lb_owner) == 0x108);
static_assert(sizeof(struct lb_app_preread_info_size) == 0x110);
static_assert(sizeof(struct lb_app_preread_info) == 0x118);
static_assert(offsetof(app_preread_file_info, bitmaps) == 0x128);
static_assert(LB_GET_PREREAD_INFO_SIZE == 0xc1084c07U);
static_assert(LB_GET_PREREAD_INFO == 0xc1084c08U);

struct iorap2_key {
	kuid_t uid;
	char package[IORAP2_V3_NAME_BYTES];
};

struct iorap2_source {
	struct file *file;
	char path[IORAP2_V3_NAME_BYTES];
	time64_t mtime;
	long mtime_nsec;
	loff_t file_size;
	u32 end_page;
	u32 seq_offset;
	u32 legacy_offset;
	int wire_index;
};

struct iorap2_event {
	u32 first;
	u32 end;
	u16 file;
};

enum mi_lb_identity {
	MI_LB_READY,
	MI_LB_WAIT,
	MI_LB_GONE,
	MI_LB_WRONG,
	MI_LB_TIMEOUT,
};

struct iorap2_capture {
	/* Serialized with filemap callbacks by iorap2_capture_lock. */
	enum mi_lb_identity identity;
	unsigned long verify_until;
	struct iorap2_key key;
	struct pid *pid;
	/* The validated leader occupies the first of MiCode's five slots. */
	struct pid *threads[MAX_COLLECT_PIDS - 1];
	unsigned int nr_threads;
	unsigned long expires;
	unsigned int nr_files;
	unsigned int nr_events;
	u32 pages_left;
	struct iorap2_source files[IORAP2_FILES];
	struct iorap2_event events[IORAP2_EVENTS];
};

struct iorap2_legacy {
	size_t size;
	struct lb_app_preread_info *wire;
};

struct iorap2_record {
	u64 generation;
	size_t size;
	struct iorap2_v3_query *wire;
	struct iorap2_legacy legacy;
};

struct iorap2_client {
	u64 generation;
	struct iorap2_key key;
	bool legacy;
};

static void mi_lb_do_compile(struct work_struct *work);
static DECLARE_DELAYED_WORK(compiler_work, mi_lb_do_compile);
static void mi_lb_verify_work(struct work_struct *work);
static DECLARE_DELAYED_WORK(uid_work, mi_lb_verify_work);
#ifndef MODULE
static void mi_lb_sweep_hot(struct work_struct *work);
static DECLARE_DELAYED_WORK(hot_sweep_work, mi_lb_sweep_hot);
#endif

static DEFINE_MUTEX(iorap2_ioctl_lock);
static DEFINE_SPINLOCK(iorap2_capture_lock);
static struct iorap2_capture *iorap2_active[IORAP2_SESSIONS];
static struct iorap2_record iorap2_records[IORAP2_RECORDS];
static unsigned int iorap2_nr_active;
static u64 iorap2_generation;
static u64 iorap2_starts, start_errors;
static u64 tid_starts, joined_starts, start_not_found, start_uid_mismatch;
static u64 start_invalid, start_busy, start_nomem, start_fault;
static u64 size_v3, size_legacy, preread_ok, preread_failed;
static u64 pte_failed, pte_missed;
static u64 auto_saved, auto_empty, auto_failed, pid_limit, stop_mismatch;
static u64 uid_mismatch_leader, uid_mismatch_thread;
static u64 uid_retry, uid_recovered, uid_retry_gone, uid_retry_failed;
static u64 uid_cancelled, uid_timeout, uid_first_io, uid_checks;
static u64 iorap2_published;
static u64 iorap2_served;
static struct proc_dir_entry *iorap2_proc;
static bool enabled = true;
static bool timed = true;
static u64 queries, misses, empty, expired, served_v3, served_legacy;
module_param(timed, bool, 0600);
MODULE_PARM_DESC(timed, "Use V3 ordered ranges instead of bitmaps for new profiles");

static bool app_uid(kuid_t uid)
{
	u32 appid = __kuid_val(uid) % 100000;

	return appid >= 10000 && appid < 20000;
}

/* Exactly one background limiter lives in mm/dynamic_readahead.c.
 * Re-evaluate the high watermark after changes to mi_wmark. */
static bool mi_lb_has_headroom(void)
{
	struct zone *zone;
	unsigned long high = 0;

	for_each_populated_zone(zone)
		high += high_wmark_pages(zone);
	return global_zone_page_state(NR_FREE_PAGES) > high;
}

static bool iorap2_authorized(void)
{
	kuid_t uid = current_euid();

	return uid_eq(uid, GLOBAL_ROOT_UID) || uid_eq(uid, KUIDT_INIT(1000));
}

static bool iorap2_key_matches(const struct iorap2_key *key, kuid_t uid,
			      const char *package)
{
	return uid_eq(key->uid, uid) && !strcmp(key->package, package);
}

/* Limit profiles to installed code and read-only system images. */
static bool public_code_path(const char *p)
{
	return !IS_ERR(p) && (str_has_prefix(p, "/data/app/") ||
		str_has_prefix(p, "/system/") || str_has_prefix(p, "/system_ext/") ||
		str_has_prefix(p, "/product/") || str_has_prefix(p, "/apex/") ||
		str_has_prefix(p, "/vendor/"));
}

/* Both functions run under iorap2_capture_lock or before publication.
 * Compare struct pid identities so a recycled TID cannot inherit a slot.
 */
static bool is_app_collec_pids(const struct iorap2_capture *capture,
			       struct pid *pid)
{
	unsigned int i;

	if (capture->pid == pid)
		return true;
	for (i = 0; i < capture->nr_threads; i++)
		if (capture->threads[i] == pid)
			return true;
	return false;
}

static void add_pid_to_pids(struct iorap2_capture *capture, struct pid *pid)
{
	if (is_app_collec_pids(capture, pid))
		return;
	if (capture->nr_threads == ARRAY_SIZE(capture->threads)) {
		pid_limit++;
		return;
	}
	capture->threads[capture->nr_threads++] = get_pid(pid);
}

/*
 * A root-owned leader can be in the middle of zygote specialization.
 * Resolve the original PID object, never a later task with the same
 * number. A terminal result is sticky until the slot is detached.
 * The first matching filemap event may confirm the leader immediately,
 * so a slow worker cannot cost us the first eligible page.
 * Caller holds iorap2_capture_lock. No allocation or sleeping here.
 */
static enum mi_lb_identity mi_lb_resolve_locked(struct iorap2_capture *c, bool io)
{
	struct task_struct *task;
	kuid_t uid;

	if (c->identity != MI_LB_WAIT)
		return c->identity;
	if (time_after_eq(jiffies, c->verify_until)) {
		c->identity = MI_LB_TIMEOUT;
		return c->identity;
	}
	rcu_read_lock();
	task = pid_task(c->pid, PIDTYPE_PID);
	if (!task || !pid_alive(task) || task != task->group_leader ||
	    task_pid(task) != c->pid || task_tgid(task) != c->pid) {
		c->identity = MI_LB_GONE;
	} else {
		uid = task_uid(task);
		if (uid_eq(uid, c->key.uid)) {
			c->identity = MI_LB_READY;
			uid_recovered++;
			if (io)
				uid_first_io++;
		} else if (!uid_eq(uid, GLOBAL_ROOT_UID)) {
			c->identity = MI_LB_WRONG;
		}
	}
	rcu_read_unlock();
	return c->identity;
}

static bool mi_lb_accept_locked(struct iorap2_capture *c, struct task_struct *task)
{
	if (c->pid != task_tgid(task) || !is_app_collec_pids(c, task_pid(task)) ||
	    !time_before(jiffies, c->expires))
		return false;
	if (c->identity != MI_LB_READY &&
	    mi_lb_resolve_locked(c, true) != MI_LB_READY)
		return false;
	return uid_eq(c->key.uid, task_uid(task)) &&
	       (task == task->group_leader ||
		uid_eq(c->key.uid, task_uid(task->group_leader)));
}

static void mi_lb_pagecache_collect(struct file *file, u32 first, u32 end)
{
	struct iorap2_capture *capture = NULL;
	struct iorap2_source *src;
	struct iorap2_event *event;
	struct inode *inode;
	unsigned long flags;
	unsigned int i;

	if (!READ_ONCE(iorap2_nr_active) || !READ_ONCE(enabled) || first >= end || !file)
		return;
	inode = file_inode(file);
	if (!S_ISREG(inode->i_mode) || !inode->i_sb ||
	    (inode->i_sb->s_magic != F2FS_SUPER_MAGIC &&
	     inode->i_sb->s_magic != EROFS_SUPER_MAGIC_V1 &&
	     inode->i_sb->s_magic != EXT4_SUPER_MAGIC))
		return;
	spin_lock_irqsave(&iorap2_capture_lock, flags);
	for (i = 0; i < ARRAY_SIZE(iorap2_active); i++) {
		capture = iorap2_active[i];
		if (capture && mi_lb_accept_locked(capture, current) &&
		    uid_eq(capture->key.uid, current_uid()))
			break;
	}
	if (i == ARRAY_SIZE(iorap2_active))
		goto out;
	/* Bound all requested IO, even for a sequential scan. */
	if (!capture->pages_left)
		goto out;
	end = first + min(end - first, capture->pages_left);
	capture->pages_left -= end - first;
	if (capture->nr_events) {
		event = &capture->events[capture->nr_events - 1];
		src = &capture->files[event->file];
		if (src->file == file && first <= event->end && end >= event->first) {
			event->first = min(event->first, first);
			event->end = max(event->end, end);
			src->end_page = max(src->end_page, end);
			goto out;
		}
	}
	if (capture->nr_events == IORAP2_EVENTS)
		goto out;
	for (i = 0; i < capture->nr_files; i++) {
		struct file *saved = capture->files[i].file;

		if (file_inode(saved)->i_sb->s_dev == inode->i_sb->s_dev &&
		    file_inode(saved)->i_ino == inode->i_ino)
			break;
	}
	if (i == IORAP2_FILES)
		goto out;
	src = &capture->files[i];
	if (i == capture->nr_files) {
		get_file(file);
		src->file = file;
		src->mtime = inode_get_mtime_sec(inode);
		src->mtime_nsec = inode_get_mtime_nsec(inode);
		src->file_size = i_size_read(inode);
		capture->nr_files++;
	}
	src->end_page = max(src->end_page, end);
	event = &capture->events[capture->nr_events++];
	event->first = first;
	event->end = end;
	event->file = i;
out:
	spin_unlock_irqrestore(&iorap2_capture_lock, flags);
}

static void iorap2_read(void *unused, struct file *file, loff_t pos, size_t size)
{
	u64 bytes = (u64)IORAP2_FILE_PAGES << IORAP2_V3_PAGE_SHIFT;
	loff_t file_size;
	u64 end;

	if (!READ_ONCE(iorap2_nr_active) || !file || pos < 0 || (u64)pos >= bytes || !size)
		return;
	if (!app_uid(current_uid()))
		return;
	file_size = i_size_read(file_inode(file));
	if (pos >= file_size)
		return;
	bytes = min_t(u64, bytes, file_size);
	end = (u64)pos + min_t(u64, min_t(size_t, size, SZ_1M), bytes - (u64)pos);
	mi_lb_pagecache_collect(file, pos >> IORAP2_V3_PAGE_SHIFT,
		     DIV_ROUND_UP_ULL(end, 1U << IORAP2_V3_PAGE_SHIFT));
}

static void iorap2_fault(void *unused, struct file *file, pgoff_t index)
{
	if (index < IORAP2_FILE_PAGES)
		iorap2_read(unused, file, (loff_t)index << PAGE_SHIFT, PAGE_SIZE);
}

static void iorap2_map(void *unused, struct file *file, pgoff_t orig,
		       pgoff_t first, pgoff_t last, vm_fault_t ret)
{
	if ((ret & VM_FAULT_NOPAGE) && first <= last && first < IORAP2_FILE_PAGES) {
		last = min_t(pgoff_t, last, IORAP2_FILE_PAGES - 1);
		iorap2_read(unused, file, (loff_t)first << PAGE_SHIFT,
			    (last - first + 1) << PAGE_SHIFT);
	}
}

static struct iorap2_capture *iorap2_detach(unsigned int slot)
{
	struct iorap2_capture *capture;
	unsigned long flags;

	spin_lock_irqsave(&iorap2_capture_lock, flags);
	capture = iorap2_active[slot];
	if (capture) {
		iorap2_active[slot] = NULL;
		WRITE_ONCE(iorap2_nr_active, iorap2_nr_active - 1);
	}
	spin_unlock_irqrestore(&iorap2_capture_lock, flags);
	return capture;
}

static void iorap2_free_capture(struct iorap2_capture *capture)
{
	unsigned int i;

	if (!capture)
		return;
	/* Detached, so no hook can now change the final state. */
	switch (capture->identity) {
	case MI_LB_WAIT:
		uid_cancelled++;
		break;
	case MI_LB_GONE:
		uid_retry_gone++;
		break;
	case MI_LB_WRONG:
	case MI_LB_TIMEOUT:
		uid_retry_failed++;
		if (capture->identity == MI_LB_TIMEOUT)
			uid_timeout++;
		break;
	default:
		break;
	}
	for (i = 0; i < capture->nr_files; i++)
		fput(capture->files[i].file);
	for (i = 0; i < capture->nr_threads; i++)
		put_pid(capture->threads[i]);
	put_pid(capture->pid);
	kvfree(capture);
}

/*
 * MiCode tanzanite-w-oss, pte_hot_preread.c. Keep the hot-page classifier,
 * locked PMD scan and one-shot replay. Bound records before taking any PTL.
 * The application mm is pinned with mmgrab, not a permanent mm_users ref.
 */
#ifndef MODULE
#define MPS_MAX_RUNS 256
#define MPS_HOT_LIMIT 2048
#define MPS_SLOTS 8
struct mi_hot_run {
	unsigned long addr, end, ino;
	dev_t dev;
	pgoff_t pgoff;
};

struct pte_record {
	struct mm_struct *rec_mm;
	struct iorap2_key key;
	int pid;
	bool running, interrupted;
	unsigned long expires;
	u64 deadline;
	unsigned int nr_active, nr_refer_young, nr_referenced, nr_young;
	unsigned int nr_file, nr_anon, nr_runs, nr_pages, visited;
	struct mi_hot_run runs[MPS_MAX_RUNS];
};

static struct pte_record *mi_hot[MPS_SLOTS];
static bool pte_preread = true;
module_param(pte_preread, bool, 0600);
static u64 mi_snapshots, mi_replays, mi_hot_pages, mi_requested, mi_cancelled;
static atomic_t mi_running = ATOMIC_INIT(0);

#define MPS_PAGE_TYPE_ANON 0x01
#define MPS_PAGE_TYPE_FILE 0x02
#define MPS_ACTION_SNAPSHOT_TYPE(flags) ((flags)&0x03)
#define MPS_ACTION_PREPAGE_TYPE(flags) (((flags) >> 4) & 0x03)
#define MPS_ANON_BEGIN_ADDR SZ_4G

static inline bool mps_skip_vma(struct vm_area_struct *vma, uint32_t types)
{
	if (is_vm_hugetlb_page(vma))
		return true;
	if (vma->vm_flags & (VM_PFNMAP | VM_MIXEDMAP))
		return true;
	if (!vma->vm_file && !(types & MPS_PAGE_TYPE_ANON))
		return true;
	if (vma->vm_file && !(types & MPS_PAGE_TYPE_FILE))
		return true;
	return false;
}

static inline bool mps_page_is_hot(struct page *page, pte_t ptent,
				   struct pte_record *mps_rec)
{
	struct folio *folio = page_folio(page);

	if (folio_test_active(folio)) {
		mps_rec->nr_active++;
		return true;
	} else {
		bool refer = folio_test_referenced(folio);
		bool young = pte_young(ptent);

		if (young)
			mps_rec->nr_young++;
		if (refer)
			mps_rec->nr_referenced++;
		if (refer && young) {
			mps_rec->nr_refer_young++;
			return true;
		}
	}
	return false;
}

static int mps_rec_set_hot(struct pte_record *r, struct vm_area_struct *vma,
			   unsigned long addr)
{
	struct mi_hot_run *run = r->nr_runs ? &r->runs[r->nr_runs - 1] : NULL;
	struct inode *inode = vma->vm_file ? file_inode(vma->vm_file) : NULL;

	if (r->nr_pages >= MPS_HOT_LIMIT)
		return 1;
	if (!run || run->end != addr || addr == vma->vm_start) {
		if (r->nr_runs == MPS_MAX_RUNS)
			return 1;
		run = &r->runs[r->nr_runs++];
		run->addr = addr;
		if (inode) {
			run->dev = inode->i_sb->s_dev;
			run->ino = inode->i_ino;
			run->pgoff = linear_page_index(vma, addr);
		}
	}
	run->end = addr + PAGE_SIZE;
	r->nr_pages++;
	return 0;
}

static int mps_hot_pte_range(pmd_t *pmd, unsigned long addr, unsigned long end,
			     struct mm_walk *walk)
{
	struct pte_record *mps_rec = walk->private;
	struct vm_area_struct *vma = walk->vma;
	int ret = 0;
	pte_t *pte = NULL, *entry;
	pte_t ptent;
	spinlock_t *ptl = NULL;
	struct page *page = NULL;
	uint32_t nr_pages = 0;

	if (ktime_get_ns() >= mps_rec->deadline || READ_ONCE(mps_rec->interrupted))
		return 1;
	if (!pmd_present(pmdp_get(pmd)) || pmd_leaf(pmdp_get(pmd)))
		return 0;
	pte = entry = pte_offset_map_lock(vma->vm_mm, pmd, addr, &ptl);
	if (NULL == pte)
		return 0;
	for (; addr != end; pte++, addr += PAGE_SIZE) {
		ptent = ptep_get(pte);
		if (!pte_present(ptent))
			continue;
		page = vm_normal_page(vma, addr, ptent);
		if (!page)
			continue;

		if (!mps_page_is_hot(page, ptent, mps_rec))
			continue;
		ret = mps_rec_set_hot(mps_rec, vma, addr);
		if (ret)
			break;
		nr_pages++;
	}
	/* Unlock the original mapping even when the page budget is full. */
	pte_unmap_unlock(entry, ptl);
	if (!vma->vm_file)
		mps_rec->nr_anon += nr_pages;
	else
		mps_rec->nr_file += nr_pages;
	return ret;
}

static int mps_rec_snapshot(struct pte_record *mps_rec, uint32_t flags)
{
	struct mm_struct *mm = mps_rec->rec_mm;
	struct vm_area_struct *vma;
	uint32_t types = MPS_ACTION_SNAPSHOT_TYPE(flags);
	int ret = 0;
	const struct mm_walk_ops snapshot_ops = {
		.pmd_entry = mps_hot_pte_range,
		.walk_lock = PGWALK_RDLOCK,
	};
	VMA_ITERATOR(vmi, mm, 0);

	if (!mmap_read_trylock(mm))
		return -EAGAIN;
	mps_rec->deadline = ktime_get_ns() + 4 * NSEC_PER_MSEC;
	for_each_vma(vmi, vma) {
		if (++mps_rec->visited > 2048 || ktime_get_ns() >= mps_rec->deadline ||
		    fatal_signal_pending(current) || READ_ONCE(mps_rec->interrupted))
			break;
		if (!vma->vm_file && vma->vm_end <= MPS_ANON_BEGIN_ADDR)
			continue;
		if (mps_skip_vma(vma, types) || !(vma->vm_flags & VM_READ) ||
		    (vma->vm_flags & (VM_IO | VM_LOCKED | VM_HUGETLB)))
			continue;
		ret = walk_page_range(mm, vma->vm_start,
				      min(vma->vm_end, vma->vm_start + SZ_64M),
				      &snapshot_ops, mps_rec);
		if (ret)
			break;
	}
	mmap_read_unlock(mm);
	return ret < 0 ? ret : 0;
}

/* 6.18 MADV_WILLNEED uses its current swap cache and file fadvise paths. */
static unsigned int mps_rec_prepage(struct pte_record *r)
{
	struct mm_struct *mm = r->rec_mm;
	u64 deadline = ktime_get_ns() + 8 * NSEC_PER_MSEC;
	unsigned int i, sent = 0;

	for (i = 0; i < r->nr_runs; i++) {
		struct mi_hot_run *run = &r->runs[i];
		struct vm_area_struct *vma;
		bool same;

		if (READ_ONCE(r->interrupted) || fatal_signal_pending(current) ||
		    ktime_get_ns() >= deadline || !READ_ONCE(pte_preread) ||
		    !mi_lb_has_headroom() ||
		    !mmap_read_trylock(mm))
			break;
		vma = vma_lookup(mm, run->addr);
		same = vma && run->end <= vma->vm_end && (vma->vm_flags & VM_READ) &&
		       !(vma->vm_flags & (VM_IO | VM_LOCKED | VM_HUGETLB | VM_MIXEDMAP | VM_PFNMAP));
		if (same && vma->vm_file) {
			struct inode *inode = file_inode(vma->vm_file);

			same = run->ino && run->ino == inode->i_ino &&
			       run->dev == inode->i_sb->s_dev &&
			       run->pgoff == linear_page_index(vma, run->addr);
		} else if (same) {
			same = !run->ino;
		}
		mmap_read_unlock(mm);
		if (same && !do_madvise(mm, run->addr, run->end - run->addr, MADV_WILLNEED))
			sent += (run->end - run->addr) >> PAGE_SHIFT;
		cond_resched();
	}
	return sent;
}

/* Slot transitions use the device mutex. Neither walk nor I/O holds it. */
static void mi_discard(unsigned int slot)
{
	struct pte_record *r = mi_hot[slot];

	if (!r)
		return;
	if (r->running) {
		WRITE_ONCE(r->interrupted, true);
		return;
	}
	mi_hot[slot] = NULL;
	mmdrop(r->rec_mm);
	kvfree(r);
}

static bool mi_expire_hot(void)
{
	unsigned int i;
	bool pending = false;

	for (i = 0; i < MPS_SLOTS; i++) {
		if (mi_hot[i] && time_after_eq(jiffies, mi_hot[i]->expires))
			mi_discard(i);
		if (mi_hot[i])
			pending = true;
	}
	return pending;
}

static void mi_clear_hot(kuid_t uid, const char *name)
{
	unsigned int i;

	for (i = 0; i < MPS_SLOTS; i++)
		if (mi_hot[i] && (!name || iorap2_key_matches(&mi_hot[i]->key, uid, name)))
			mi_discard(i);
}

static int mi_lb_hot_cmd(unsigned int cmd, void __user *arg)
{
	struct lb_owner owner;
	struct task_struct *task;
	struct mm_struct *mm;
	struct pte_record *r;
	unsigned int i, slot = MPS_SLOTS, sent = 0;
	bool snapshot = cmd == LB_PTE_SNAPSHOT;
	struct pid *pid;
	kuid_t uid;
	int err = 0;

	if (copy_from_user(&owner, arg, sizeof(owner)))
		return -EFAULT;
	uid = make_kuid(&init_user_ns, owner.uid);
	if (!uid_valid(uid) || !app_uid(uid) || owner.pid <= 0 ||
	    !owner.package_name[0] || !memchr(owner.package_name, 0, sizeof(owner.package_name)))
		return -EINVAL;
	mi_expire_hot();
	for (i = 0; i < MPS_SLOTS; i++) {
		r = mi_hot[i];
		if (!r) {
			slot = i;
			continue;
		}
		if (r->pid == owner.pid && iorap2_key_matches(&r->key, uid, owner.package_name))
			break;
	}
	if (cmd == LB_PTE_INTERRUPT || cmd == LB_PTE_STOP) {
		if (i < MPS_SLOTS) {
			mi_discard(i);
			mi_cancelled++;
		}
		return 0;
	}
	if (!READ_ONCE(pte_preread))
		return -EOPNOTSUPP;
	if (i < MPS_SLOTS && mi_hot[i]->running)
		return -EBUSY;
	if (i == MPS_SLOTS && !snapshot) {
		pte_missed++;
		return 0;
	}
	if (i < MPS_SLOTS)
		slot = i;
	if (slot == MPS_SLOTS || atomic_read(&mi_running) >= 2)
		return -EBUSY;
	pid = find_get_pid(owner.pid);
	task = pid ? get_pid_task(pid, PIDTYPE_PID) : NULL;
	put_pid(pid);
	if (!task)
		return -ESRCH;
	mm = get_task_mm(task);
	if (!uid_eq(task_uid(task), uid) || !mm) {
		if (mm)
			mmput(mm);
		put_task_struct(task);
		return -ESRCH;
	}
	put_task_struct(task);
	if (snapshot) {
		r = kvzalloc(sizeof(*r), GFP_KERNEL);
		if (!r) {
			mmput(mm);
			return -ENOMEM;
		}
		mi_discard(slot);
		mmgrab(mm);
		r->rec_mm = mm;
		r->key.uid = uid;
		strscpy(r->key.package, owner.package_name, sizeof(r->key.package));
		r->pid = owner.pid;
		r->expires = jiffies + 60 * HZ;
		mi_hot[slot] = r;
	} else {
		r = mi_hot[slot];
		if (r->rec_mm != mm) {
			mi_discard(slot);
			mmput(mm);
			return -ESTALE;
		}
	}
	r->running = true;
	atomic_inc(&mi_running);
	mutex_unlock(&iorap2_ioctl_lock);
	if (snapshot)
		err = mps_rec_snapshot(r, MPS_PAGE_TYPE_ANON | MPS_PAGE_TYPE_FILE);
	else
		sent = mps_rec_prepage(r);
	mmput(mm);
	mutex_lock(&iorap2_ioctl_lock);
	atomic_dec(&mi_running);
	r->running = false;
	if (!snapshot) {
		mi_requested += sent;
		mi_replays++;
	} else if (!err && !r->interrupted) {
		mi_snapshots++;
		mi_hot_pages += r->nr_pages;
	}
	if (!snapshot || err || r->interrupted || !r->nr_pages)
		mi_discard(slot);
	else
		schedule_delayed_work(&hot_sweep_work, MI_LB_HOT_SWEEP);
	return err;
}

/* A pending hot-page sweep must not delay a new two-second compiler. */
static void mi_lb_sweep_hot(struct work_struct *work)
{
	mutex_lock(&iorap2_ioctl_lock);
	if (mi_expire_hot())
		schedule_delayed_work(&hot_sweep_work, MI_LB_HOT_SWEEP);
	mutex_unlock(&iorap2_ioctl_lock);
}
#else
static void mi_clear_hot(kuid_t uid, const char *name) {}
#endif

static struct iorap2_record *iorap2_find_record(kuid_t uid, const char *package)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(iorap2_records); i++) {
		struct iorap2_v3_query *wire = iorap2_records[i].wire;

		if (wire && from_kuid(&init_user_ns, uid) == le32_to_cpu(wire->uid) &&
		    !strcmp(package, wire->package))
			return &iorap2_records[i];
	}
	return NULL;
}

static void iorap2_free_record(struct iorap2_record *record)
{
	kvfree(record->wire);
	kvfree(record->legacy.wire);
	memset(record, 0, sizeof(*record));
}

static void drop_all(void)
{
	unsigned int i;

	mi_clear_hot(GLOBAL_ROOT_UID, NULL);
	for (i = 0; i < ARRAY_SIZE(iorap2_active); i++)
		iorap2_free_capture(iorap2_detach(i));
	for (i = 0; i < ARRAY_SIZE(iorap2_records); i++)
		iorap2_free_record(&iorap2_records[i]);
}

static int set_enabled(const char *val, const struct kernel_param *kp)
{
	bool on;
	int ret = kstrtobool(val, &on);

	if (ret)
		return ret;
	mutex_lock(&iorap2_ioctl_lock);
	WRITE_ONCE(enabled, on);
	if (!on)
		drop_all();
	mutex_unlock(&iorap2_ioctl_lock);
	return 0;
}

static const struct kernel_param_ops enable_ops = {
	.set = set_enabled,
	.get = param_get_bool,
};
module_param_cb(enabled, &enable_ops, &enabled, 0600);
MODULE_PARM_DESC(enabled, "Collect and serve launch profiles. N discards all profiles");

/* Adapted from MiCode launch_boost_collect.c and launch_boost_preread.c.
 * Compile an independent file bitmap, including the official inode, mtime
 * and page count. The V3 range stream never doubles as a legacy record.
 */
static void mi_lb_app_compiler(struct iorap2_capture *c, struct iorap2_legacy *legacy,
			       unsigned int files)
{
	struct lb_app_preread_info *info;
	size_t size = sizeof(*info);
	unsigned int i;

	for (i = 0; i < c->nr_files; i++) {
		struct iorap2_source *s = &c->files[i];
		unsigned long pages;

		if (s->wire_index < 0)
			continue;
		pages = DIV_ROUND_UP_ULL(min_t(u64, s->file_size, PREREAD_FILE_SIZE), PAGE_SIZE);
		if (s->end_page > pages)
			return;
		s->legacy_offset = size;
		size += sizeof(app_preread_file_info) + BITS_TO_LONGS(pages) * sizeof(unsigned long);
		if (size > SZ_1M)
			return;
	}
	info = kvzalloc(size, GFP_KERNEL);
	if (!info)
		return;
	info->owner.uid = from_kuid(&init_user_ns, c->key.uid);
	info->owner.pid = pid_vnr(c->pid);
	strscpy(info->owner.package_name, c->key.package, sizeof(info->owner.package_name));
	info->files = files;
	info->file_info_buf_size = size;
	for (i = 0; i < c->nr_files; i++) {
		struct iorap2_source *s = &c->files[i];
		app_preread_file_info *f;

		if (s->wire_index < 0)
			continue;
		f = (void *)info + s->legacy_offset;
		f->i_mtime.tv_sec = s->mtime;
		f->i_mtime.tv_nsec = s->mtime_nsec;
		f->i_ino = file_inode(s->file)->i_ino;
		f->i_size = DIV_ROUND_UP_ULL(min_t(u64, s->file_size, PREREAD_FILE_SIZE), PAGE_SIZE);
		strscpy(f->file_path, s->path, sizeof(f->file_path));
		f->bitmap_longs = BITS_TO_LONGS(f->i_size);
	}
	for (i = 0; i < c->nr_events; i++) {
		const struct iorap2_event *e = &c->events[i];
		const struct iorap2_source *s = &c->files[e->file];
		app_preread_file_info *f;

		if (s->wire_index < 0)
			continue;
		f = (void *)info + s->legacy_offset;
		if (e->first < e->end && e->end <= f->i_size)
			bitmap_set(f->bitmaps, e->first, e->end - e->first);
	}
	legacy->wire = info;
	legacy->size = size;
}

static int mi_lb_dealwith_get_app_names(void __user *arg)
{
	struct lb_app_list *list;
	unsigned int i;
	int ret;

	list = kvzalloc(sizeof(*list), GFP_KERNEL);
	if (!list)
		return -ENOMEM;
	for (i = 0; i < IORAP2_RECORDS && list->app_nums < MAX_APPS_LIST; i++) {
		struct lb_app_preread_info *info = iorap2_records[i].legacy.wire;

		if (info)
			list->owner[list->app_nums++] = info->owner;
	}
	ret = copy_to_user(arg, list, sizeof(*list)) ? -EFAULT : 0;
	kvfree(list);
	return ret;
}

#ifndef MODULE
/* Only replay against code already mapped by the requested app. Never
 * reopen a path supplied by a client or issue I/O with mmap_lock held.
 */
static int mi_lb_dealwith_preread_cmd(void __user *arg)
{
	struct lb_owner owner;
	struct iorap2_record *record;
	struct lb_app_preread_info *info;
	struct task_struct *task;
	struct mm_struct *mm;
	struct pid *pid;
	unsigned int budget = 1024, calls = 0, scanned = 0;
	u64 deadline;
	kuid_t uid;

	if (copy_from_user(&owner, arg, sizeof(owner)))
		return -EFAULT;
	uid = make_kuid(&init_user_ns, owner.uid);
	if (!uid_valid(uid) || !app_uid(uid) || owner.pid <= 0 ||
	    !owner.package_name[0] || !memchr(owner.package_name, 0, sizeof(owner.package_name)))
		return -EINVAL;
	record = iorap2_find_record(uid, owner.package_name);
	if (!record || !record->legacy.wire)
		return -ENODATA;
	if (atomic_read(&mi_running) >= 2)
		return -EBUSY;
	pid = find_get_pid(owner.pid);
	task = pid ? get_pid_task(pid, PIDTYPE_PID) : NULL;
	put_pid(pid);
	if (!task)
		return -ESRCH;
	mm = get_task_mm(task);
	if (!uid_eq(task_uid(task), uid) || !mm) {
		if (mm)
			mmput(mm);
		put_task_struct(task);
		return -ESRCH;
	}
	put_task_struct(task);
	info = kvmalloc(record->legacy.size, GFP_KERNEL);
	if (!info) {
		mmput(mm);
		return -ENOMEM;
	}
	memcpy(info, record->legacy.wire, record->legacy.size);
	atomic_inc(&mi_running);
	mutex_unlock(&iorap2_ioctl_lock);
	deadline = ktime_get_ns() + 8 * NSEC_PER_MSEC;
	{
		unsigned long addr = 0;
		char path[IORAP2_V3_NAME_BYTES];

		while (budget && calls < 64 && scanned++ < 1024 && READ_ONCE(enabled) &&
		       !fatal_signal_pending(current) && ktime_get_ns() < deadline &&
		       mi_lb_has_headroom()) {
			struct vm_area_struct *vma;
			struct file *file;
			app_preread_file_info *f = (void *)info + sizeof(*info);
			struct inode *inode;
			const char *name;
			unsigned int i;

			if (!mmap_read_trylock(mm))
				break;
			vma = find_vma(mm, addr);
			if (!vma) {
				mmap_read_unlock(mm);
				break;
			}
			addr = vma->vm_end;
			file = vma->vm_file;
			if (file && (vma->vm_flags & VM_READ))
				get_file(file);
			else
				file = NULL;
			mmap_read_unlock(mm);
			if (!file)
				continue;
			inode = file_inode(file);
			name = d_path(&file->f_path, path, sizeof(path));
			if (!S_ISREG(inode->i_mode) || !public_code_path(name))
				goto next;
			for (i = 0; i < info->files; i++) {
				unsigned long start, end = 0, last = f->i_size;

				if (f->i_ino == inode->i_ino && f->i_mtime.tv_sec == inode_get_mtime_sec(inode) &&
				    f->i_mtime.tv_nsec == inode_get_mtime_nsec(inode) &&
				    !strcmp(f->file_path, name)) {
					while (budget && calls < 64 && ktime_get_ns() < deadline) {
						start = find_next_bit(f->bitmaps, last, end);
						if (start >= last)
							break;
						end = find_next_zero_bit(f->bitmaps, last, start);
						end = min(end, start + budget);
						calls++;
						budget -= end - start;
						if (vfs_fadvise(file, start << PAGE_SHIFT,
								(end - start) << PAGE_SHIFT, POSIX_FADV_WILLNEED))
							break;
					}
					f->i_ino = 0;
					break;
				}
				f = (void *)(f->bitmaps + f->bitmap_longs);
			}
next:
			fput(file);
		}
	}
	kvfree(info);
	mmput(mm);
	mutex_lock(&iorap2_ioctl_lock);
	atomic_dec(&mi_running);
	mi_requested += 1024 - budget;
	return 0;
}
#endif

static void iorap2_publish(struct iorap2_capture *capture,
			   struct iorap2_v3_query *wire, size_t size,
			   struct iorap2_legacy legacy)
{
	struct iorap2_record *record, *victim = &iorap2_records[0];
	unsigned int i;

	record = iorap2_find_record(capture->key.uid, capture->key.package);
	if (!record) {
		for (i = 0; i < ARRAY_SIZE(iorap2_records); i++) {
			record = &iorap2_records[i];
			if (!record->wire) {
				victim = record;
				break;
			}
			if (record->generation < victim->generation)
				victim = record;
		}
		record = victim;
	}
	iorap2_free_record(record);
	record->wire = wire;
	record->size = size;
	record->legacy = legacy;
	record->generation = ++iorap2_generation;
	iorap2_published++;
}

static int iorap2_compile(struct iorap2_capture *capture)
{
	bool real = READ_ONCE(timed);
	struct iorap2_legacy legacy = {};
	struct iorap2_v3_query *wire;
	size_t bytes = sizeof(*wire), paths = 1;
	unsigned int i, files = 0, ranges = 0;
	char name[IORAP2_V3_NAME_BYTES];
	u8 *range_bytes;
	char *path;

	for (i = 0; i < capture->nr_files; i++) {
		size_t seq_bytes;
		struct iorap2_source *src = &capture->files[i];

		src->wire_index = -1;
		if (d_unlinked(src->file->f_path.dentry) ||
		    inode_get_mtime_sec(file_inode(src->file)) != src->mtime ||
		    inode_get_mtime_nsec(file_inode(src->file)) != src->mtime_nsec ||
		    i_size_read(file_inode(src->file)) != src->file_size)
			continue;
		path = d_path(&src->file->f_path, name, sizeof(name));
		if (!public_code_path(path))
			continue;
		strscpy(src->path, path, sizeof(src->path));
		src->wire_index = files++;
		seq_bytes = sizeof(struct iorap2_v3_seq_file) +
			    DIV_ROUND_UP(src->end_page, 64) * sizeof(__le64);
		if (real) {
			paths += strlen(src->path) + 1;
		} else {
			src->seq_offset = bytes;
			bytes += seq_bytes;
		}
	}
	if (!files) {
		empty++;
		return -ENOENT;
	}
	if (real) {
		for (i = 0; i < capture->nr_events; i++)
			ranges += capture->files[capture->events[i].file].wire_index >= 0;
		paths = ALIGN(paths, 4);
		bytes += files * sizeof(__le32) + paths + ranges * sizeof(struct iorap2_v3_range);
	}
	if (bytes > IORAP2_RECORD_BYTES)
		return -E2BIG;
	wire = kvzalloc(bytes, GFP_KERNEL);
	if (!wire)
		return -ENOMEM;
	wire->mode = real ? IORAP2_V3_REAL_TIMING : IORAP2_V3_SEQUENTIAL;
	wire->uid = cpu_to_le32(from_kuid(&init_user_ns, capture->key.uid));
	strscpy(wire->package, capture->key.package, sizeof(wire->package));
	wire->total_bytes = cpu_to_le64(bytes);
	wire->file_count = cpu_to_le32(files);
	mi_lb_app_compiler(capture, &legacy, files);
	if (real) {
		wire->mtime_bytes = cpu_to_le32(files * sizeof(__le32));
		wire->path_bytes = cpu_to_le32(paths);
		wire->range_bytes = cpu_to_le32(ranges * sizeof(struct iorap2_v3_range));
		wire->range_count = cpu_to_le32(ranges);
	}
	path = real ? (char *)wire->payload + files * sizeof(__le32) : NULL;
	range_bytes = real ? (u8 *)path + paths : NULL;
	for (i = 0; i < capture->nr_files; i++) {
		struct iorap2_source *src = &capture->files[i];

		if (src->wire_index < 0)
			continue;
		if (real) {
			size_t len = strlen(src->path) + 1;

			((__le32 *)wire->payload)[src->wire_index] = cpu_to_le32(src->mtime);
			memcpy(path, src->path, len);
			path += len;
		} else {
			struct iorap2_v3_seq_file *seq = (void *)wire + src->seq_offset;

			seq->mtime_sec = cpu_to_le32(src->mtime);
			seq->page_count = cpu_to_le32(src->end_page);
			seq->bitmap_words = cpu_to_le32(DIV_ROUND_UP(src->end_page, 64));
			strscpy(seq->path, src->path, sizeof(seq->path));
		}
	}
	for (i = 0; i < capture->nr_events; i++) {
		const struct iorap2_event *event = &capture->events[i];
		const struct iorap2_source *src = &capture->files[event->file];

		if (src->wire_index < 0)
			continue;
		if (real) {
			struct iorap2_v3_range range = {
				.file_index = cpu_to_le16(src->wire_index),
				.first_page = cpu_to_le32(event->first),
				.end_page_exclusive = cpu_to_le32(event->end),
			};

			memcpy(range_bytes, &range, sizeof(range));
			range_bytes += sizeof(range);
		} else {
			struct iorap2_v3_seq_file *seq = (void *)wire + src->seq_offset;

			bitmap_set((unsigned long *)seq->bitmap, event->first, event->end - event->first);
		}
	}
	iorap2_publish(capture, wire, bytes, legacy);
	return 0;
}

/*
 * HyperOS may name a render thread. Resolve it to the process identity
 * used by mi_lb_pagecache_collect(), pinning IDs under RCU. Reject a
 * different UID or a recycled numeric PID as the owner of a capture.
 */
static struct pid *iorap2_owner_tgid(u32 nr, kuid_t uid, struct pid **thread,
				     bool *defer)
{
	struct task_struct *task;
	struct pid *group = NULL;
	kuid_t owner;

	if (!nr || nr > INT_MAX)
		return NULL;
	rcu_read_lock();
	task = pid_task(find_vpid(nr), PIDTYPE_PID);
	if (!task || !pid_alive(task)) {
		if (thread)
			start_not_found++;
		goto out;
	}
	owner = task_uid(task);
	if (thread && defer && task == task->group_leader &&
	    task_pid(task) == task_tgid(task) && uid_eq(owner, GLOBAL_ROOT_UID)) {
		*defer = true;
	} else if (!uid_eq(owner, uid) || !uid_eq(task_uid(task->group_leader), uid)) {
		if (thread) {
			start_uid_mismatch++;
			if (task == task->group_leader)
				uid_mismatch_leader++;
			else
				uid_mismatch_thread++;
		}
		goto out;
	}
	group = get_pid(task_tgid(task));
	if (group && thread)
		*thread = get_pid(task_pid(task));
out:
	rcu_read_unlock();
	return group;
}

/* Called with the ioctl mutex. The hook only advances WAIT, never
 * detaches a slot. Failed identities cannot become ready again.
 */
static enum mi_lb_identity mi_lb_check_slot(unsigned int slot)
{
	struct iorap2_capture *c = iorap2_active[slot];
	enum mi_lb_identity state;
	unsigned long flags;

	spin_lock_irqsave(&iorap2_capture_lock, flags);
	if (c->identity == MI_LB_WAIT)
		uid_checks++;
	state = mi_lb_resolve_locked(c, false);
	spin_unlock_irqrestore(&iorap2_capture_lock, flags);
	if (state != MI_LB_WAIT && state != MI_LB_READY)
		iorap2_free_capture(iorap2_detach(slot));
	return state;
}

static void mi_lb_verify_work(struct work_struct *work)
{
	unsigned int i;
	bool again = false;

	mutex_lock(&iorap2_ioctl_lock);
	for (i = 0; i < ARRAY_SIZE(iorap2_active); i++) {
		if (!iorap2_active[i])
			continue;
		if (mi_lb_check_slot(i) == MI_LB_WAIT)
			again = true;
	}
	if (again)
		schedule_delayed_work(&uid_work, msecs_to_jiffies(16));
	mutex_unlock(&iorap2_ioctl_lock);
}

/* MiCode's compiler_work wakes the compiler at two seconds even when
 * userspace sends neither FINISH nor ABORT. Run the compiler directly in
 * process context. Detach under the hook lock before walking any files.
 * The ioctl mutex serializes FINISH, ABORT, CLEAR and both worker slots.
 */
static void mi_lb_compiler_do_work(unsigned int slot)
{
	struct iorap2_capture *capture = iorap2_detach(slot);
	int ret;

	if (!capture)
		return;
	if (capture->identity != MI_LB_READY) {
		if (capture->identity == MI_LB_WAIT)
			capture->identity = MI_LB_TIMEOUT;
		iorap2_free_capture(capture);
		return;
	}
	expired++;
	ret = iorap2_compile(capture);
	if (!ret)
		auto_saved++;
	else if (ret == -ENOENT)
		auto_empty++;
	else
		auto_failed++;
	iorap2_free_capture(capture);
}

static void mi_lb_do_compile(struct work_struct *work)
{
	unsigned long next = 0, now;
	unsigned int i;
	bool pending = false;

	mutex_lock(&iorap2_ioctl_lock);
	for (i = 0; i < ARRAY_SIZE(iorap2_active); i++) {
		struct iorap2_capture *capture = iorap2_active[i];

		if (!capture)
			continue;
		if (time_after_eq(jiffies, capture->expires)) {
			mi_lb_compiler_do_work(i);
			continue;
		}
		if (!pending || time_before(capture->expires, next))
			next = capture->expires;
		pending = true;
	}
	if (pending) {
		now = jiffies;
		schedule_delayed_work(&compiler_work,
				      time_before(now, next) ? next - now : 0);
	}
	mutex_unlock(&iorap2_ioctl_lock);
}

static int iorap2_control(unsigned int cmd, void __user *arg)
{
	struct iorap2_v3_collect request;
	struct iorap2_capture *capture, *old;
	struct iorap2_record *record;
	unsigned int i, free_slot = IORAP2_SESSIONS;
	unsigned long flags;
	struct pid *pid, *thread = NULL;
	bool defer = false, discard = false;
	kuid_t uid;
	u32 nr;
	int ret;

	if (copy_from_user(&request, arg, sizeof(request)))
		return -EFAULT;
	if (!request.package[0] || !memchr(request.package, '\0', sizeof(request.package)))
		return -EINVAL;
	uid = make_kuid(&init_user_ns, le32_to_cpu(request.uid));
	if (!uid_valid(uid) || !app_uid(uid))
		return -EINVAL;
	nr = le32_to_cpu(request.pid);
	for (i = 0; i < ARRAY_SIZE(iorap2_active); i++) {
		capture = iorap2_active[i];
		if (capture && cmd == IORAP2_V3_START) {
			mi_lb_check_slot(i);
			capture = iorap2_active[i];
		}
		/* A new START can beat the worker. Do not overwrite a due record.
		 * A pending ABORT or CLEAR still discards the matching capture.
		 */
		if (capture && cmd == IORAP2_V3_START &&
		    time_after_eq(jiffies, capture->expires)) {
			mi_lb_compiler_do_work(i);
			capture = NULL;
		}
		if (!capture) {
			free_slot = i;
			continue;
		}
		if (!iorap2_key_matches(&capture->key, uid, request.package))
			continue;
		if (cmd == IORAP2_V3_START) {
			free_slot = i;
			break;
		}
		if ((cmd == IORAP2_V3_FINISH || cmd == IORAP2_V3_CANCEL) && nr) {
			bool same;

			pid = iorap2_owner_tgid(nr, uid, NULL, NULL);
			same = pid && pid == capture->pid;
			/* A stop may discard a still-unverified reservation
			 * only for the original pinned leader.
			 */
			if (!same && !pid) {
				struct pid *leader = find_get_pid(nr);

				spin_lock_irqsave(&iorap2_capture_lock, flags);
				discard = leader == capture->pid &&
					  capture->identity != MI_LB_READY;
				same = discard;
				spin_unlock_irqrestore(&iorap2_capture_lock, flags);
				put_pid(leader);
			}
			put_pid(pid);
			if (!same) {
				stop_mismatch++;
				return 0;
			}
		}
		capture = iorap2_detach(i);
		if (cmd == IORAP2_V3_FINISH && !discard &&
		    capture->identity == MI_LB_READY) {
			ret = iorap2_compile(capture);
			iorap2_free_capture(capture);
			return ret == -ENOENT ? 0 : ret;
		}
		iorap2_free_capture(capture);
	}
	if (cmd == IORAP2_V3_CLEAR) {
		mi_clear_hot(uid, request.package);
		record = iorap2_find_record(uid, request.package);
		if (record)
			iorap2_free_record(record);
		return 0;
	}
	if (cmd == IORAP2_V3_FINISH || cmd == IORAP2_V3_CANCEL)
		return 0;
	if (free_slot == IORAP2_SESSIONS)
		return -EBUSY;
	if (!nr || nr > INT_MAX)
		return -EINVAL;
	pid = iorap2_owner_tgid(nr, uid, &thread, &defer);
	if (!pid)
		return -ESRCH;
	/* Repeated starts from threads in the same launch must not erase
	 * the events already saved by the leader or extend its time limit.
	 */
	old = iorap2_active[free_slot];
	if (old && time_after_eq(jiffies, old->expires)) {
		mi_lb_compiler_do_work(free_slot);
		old = NULL;
	}
	/* An unverified START must never displace a different launch. */
	if (old && defer && old->pid != pid) {
		put_pid(thread);
		put_pid(pid);
		return -EBUSY;
	}
	if (old && old->pid == pid) {
		enum mi_lb_identity state;

		spin_lock_irqsave(&iorap2_capture_lock, flags);
		state = mi_lb_resolve_locked(old, false);
		if (state == MI_LB_READY && !defer)
			add_pid_to_pids(old, thread);
		spin_unlock_irqrestore(&iorap2_capture_lock, flags);
		if (state != MI_LB_READY && !(state == MI_LB_WAIT && defer)) {
			put_pid(thread);
			put_pid(pid);
			return -ESRCH;
		}
		put_pid(thread);
		joined_starts++;
		if (pid_vnr(pid) != nr)
			tid_starts++;
		put_pid(pid);
		return 0;
	}
	capture = kvzalloc(sizeof(*capture), GFP_KERNEL);
	if (!capture) {
		put_pid(thread);
		put_pid(pid);
		return -ENOMEM;
	}
	capture->pid = pid;
	if (defer) {
		capture->identity = MI_LB_WAIT;
		capture->verify_until = jiffies + MI_LB_UID_TIME;
		uid_retry++;
	}
	add_pid_to_pids(capture, thread);
	put_pid(thread);
	capture->pages_left = SZ_16M / PAGE_SIZE;
	capture->expires = jiffies + MI_LB_COLLECT_TIME;
	capture->key.uid = uid;
	strscpy(capture->key.package, request.package, sizeof(capture->key.package));
	spin_lock_irqsave(&iorap2_capture_lock, flags);
	old = iorap2_active[free_slot];
	iorap2_active[free_slot] = capture;
	if (!old)
		WRITE_ONCE(iorap2_nr_active, iorap2_nr_active + 1);
	spin_unlock_irqrestore(&iorap2_capture_lock, flags);
	/* A pending earlier deadline is preserved by schedule_delayed_work. */
	schedule_delayed_work(&compiler_work, MI_LB_COLLECT_TIME);
	iorap2_free_capture(old);
	if (pid_vnr(pid) != nr)
		tid_starts++;
	if (defer)
		schedule_delayed_work(&uid_work, 1);
	else
		iorap2_starts++;
	return 0;
}

static int iorap2_query(struct iorap2_client *client, unsigned int cmd, void __user *arg)
{
	union {
		struct lb_owner key;
		struct lb_app_preread_info old;
		struct iorap2_v3_query v3;
	} request;
	const bool sizing = cmd == IORAP2_V3_GET_SIZE;
	struct iorap2_record *record;
	const char *package;
	bool legacy;
	kuid_t uid;
	size_t size;
	__le64 capacity;
	int ret;

	if (sizing) {
		u32 first;

		client->generation = 0;
		queries++;
		if (get_user(first, (u32 __user *)arg))
			return -EFAULT;
		/* V3 starts with mode plus padding. Legacy starts with the UID. */
		if (first > IORAP2_V3_REAL_TIMING && first < 10000)
			return -EINVAL;
		legacy = first >= 10000;
		if (legacy)
			size_legacy++;
		else
			size_v3++;
		if (copy_from_user(&request, arg, legacy ? sizeof(request.key) :
				   IORAP2_SIZE_BYTES))
			return -EFAULT;
	} else {
		if (!client->generation)
			return -EAGAIN;
		legacy = client->legacy;
		if (copy_from_user(&request, arg, IORAP2_SIZE_BYTES))
			return -EFAULT;
	}
	if (legacy) {
		uid = make_kuid(&init_user_ns, request.key.uid);
		package = request.key.package_name;
	} else {
		if (request.v3.mode > IORAP2_V3_REAL_TIMING ||
		    memchr_inv(request.v3.reserved0, 0, sizeof(request.v3.reserved0)))
			return -EINVAL;
		uid = make_kuid(&init_user_ns, le32_to_cpu(request.v3.uid));
		package = request.v3.package;
	}
	if (!uid_valid(uid) || !app_uid(uid) || !package[0] || !memchr(package, '\0', IORAP2_V3_NAME_BYTES))
		return -EINVAL;
	record = iorap2_find_record(uid, package);
	size = record ? (legacy ? record->legacy.size : record->size) : 0;
	if (sizing) {
		if (!size) {
			misses++;
			return -ENODATA;
		}
		if (legacy) {
			struct lb_app_preread_info_size __user *reply = arg;

			if (put_user(size + sizeof(*reply), &reply->info_size))
				return -EFAULT;
		} else {
			request.v3.total_bytes = cpu_to_le64(size);
			if (copy_to_user(arg, &request.v3, IORAP2_SIZE_BYTES))
				return -EFAULT;
		}
		client->key.uid = uid;
		strscpy(client->key.package, package, sizeof(client->key.package));
		client->legacy = legacy;
		client->generation = record->generation;
		return 0;
	}
	if (!size || client->generation != record->generation ||
	    !iorap2_key_matches(&client->key, uid, package))
		return -EAGAIN;
	if (legacy) {
		size_t cap = request.old.file_info_buf_size;

		if (cap != size && cap != size + sizeof(struct lb_app_preread_info_size))
			return -EAGAIN;
		ret = copy_to_user(arg, record->legacy.wire, size) ? -EFAULT : 0;
	} else {
		capacity = request.v3.total_bytes;
		if (le64_to_cpu(capacity) != size)
			return -EAGAIN;
		ret = copy_to_user(arg, record->wire, size) ? -EFAULT : 0;
	}
	if (ret)
		return ret;
	client->generation = 0;
	iorap2_served++;
	if (legacy)
		served_legacy++;
	else
		served_v3++;
	return 0;
}

static long iorap2_ioctl(struct file *file, unsigned int cmd, unsigned long param)
{
	void __user *arg = (void __user *)param;
	int ret;

	if (!iorap2_authorized())
		return -EACCES;
	if (cmd == IORAP2_V3_GET_VERSION)
		return put_user(cpu_to_le32(IORAP2_V3_VERSION), (__le32 __user *)arg);
	ret = mutex_lock_interruptible(&iorap2_ioctl_lock);
	if (ret)
		return ret;
	if (!enabled) {
		mutex_unlock(&iorap2_ioctl_lock);
		return -ENODATA;
	}
	switch (cmd) {
	case LB_GET_APP_NAMES:
		ret = mi_lb_dealwith_get_app_names(arg);
		break;
#ifndef MODULE
	case LB_PTE_SNAPSHOT:
	case LB_PTE_PREREAD:
	case LB_PTE_STOP:
	case LB_PTE_INTERRUPT:
		ret = mi_lb_hot_cmd(cmd, arg);
		if (ret)
			pte_failed++;
		break;
	case LB_PREREAD:
		ret = mi_lb_dealwith_preread_cmd(arg);
		if (ret)
			preread_failed++;
		else
			preread_ok++;
		break;
#endif
	case IORAP2_V3_START:
	case IORAP2_V3_CANCEL:
	case IORAP2_V3_CLEAR:
	case IORAP2_V3_FINISH:
		ret = iorap2_control(cmd, arg);
		if (cmd == IORAP2_V3_START && ret) {
			start_errors++;
			switch (ret) {
			case -EINVAL: start_invalid++; break;
			case -EBUSY: start_busy++; break;
			case -ENOMEM: start_nomem++; break;
			case -EFAULT: start_fault++; break;
			}
		}
		break;
	case IORAP2_V3_GET_SIZE:
	case IORAP2_V3_GET_RECORD:
		ret = iorap2_query(file->private_data, cmd, arg);
		break;
	default:
		ret = -ENOTTY;
		break;
	}
	mutex_unlock(&iorap2_ioctl_lock);
	return ret;
}

static int iorap2_open(struct inode *inode, struct file *file)
{
	struct iorap2_client *client;

	if (!iorap2_authorized())
		return -EACCES;
	client = kzalloc(sizeof(*client), GFP_KERNEL);
	if (!client)
		return -ENOMEM;
	file->private_data = client;
	return 0;
}

static int iorap2_release(struct inode *inode, struct file *file)
{
	kfree(file->private_data);
	return 0;
}

static const struct file_operations iorap2_fops = {
	.owner = THIS_MODULE,
	.open = iorap2_open,
	.release = iorap2_release,
	.unlocked_ioctl = iorap2_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = compat_ptr_ioctl,
#endif
	.llseek = noop_llseek,
};

static struct miscdevice iorap2_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = LB_DEV_NAME,
	.fops = &iorap2_fops,
	.mode = 0660,
};

static int iorap2_show(struct seq_file *m, void *unused)
{
	seq_puts(m, "iorap version: 3.0.0\n");
	return 0;
}

static int stats_show(struct seq_file *m, void *unused)
{
	unsigned int i, waiting = 0;
	unsigned long flags;
	u64 recovered, first_io;

	mutex_lock(&iorap2_ioctl_lock);
	spin_lock_irqsave(&iorap2_capture_lock, flags);
	for (i = 0; i < ARRAY_SIZE(iorap2_active); i++)
		if (iorap2_active[i] && iorap2_active[i]->identity != MI_LB_READY)
			waiting++;
	recovered = uid_recovered;
	first_io = uid_first_io;
	spin_unlock_irqrestore(&iorap2_capture_lock, flags);
	seq_printf(m, "enabled=%u active=%u starts=%llu records=%llu empty=%llu expired=%llu\n",
		   enabled, iorap2_nr_active - waiting, iorap2_starts + recovered,
		   iorap2_published, empty, expired);
	seq_printf(m, "start_errors=%llu timed=%u\n", start_errors, READ_ONCE(timed));
	seq_printf(m, "tid_starts=%llu joined=%llu not_found=%llu uid_mismatch=%llu invalid=%llu busy=%llu nomem=%llu fault=%llu\n",
		   tid_starts, joined_starts, start_not_found, start_uid_mismatch,
		   start_invalid, start_busy, start_nomem, start_fault);
	seq_printf(m, "auto_saved=%llu auto_empty=%llu auto_failed=%llu pid_limit=%llu stop_mismatch=%llu\n",
		   auto_saved, auto_empty, auto_failed, pid_limit, stop_mismatch);
	seq_printf(m, "uid_mismatch_leader=%llu uid_mismatch_thread=%llu\n",
		   uid_mismatch_leader, uid_mismatch_thread);
	seq_printf(m, "uid_retry=%llu uid_recovered=%llu uid_retry_gone=%llu uid_retry_failed=%llu\n",
		   uid_retry, recovered, uid_retry_gone, uid_retry_failed);
	seq_printf(m, "uid_pending=%u uid_checks=%llu uid_first_io=%llu uid_timeout=%llu uid_cancelled=%llu\n",
		   waiting, uid_checks, first_io, uid_timeout, uid_cancelled);
	seq_printf(m, "v3_sizes=%llu legacy_sizes=%llu preread_ok=%llu preread_failed=%llu pte_failed=%llu pte_missed=%llu\n",
		   size_v3, size_legacy, preread_ok, preread_failed, pte_failed, pte_missed);
	seq_printf(m, "queries=%llu misses=%llu served=%llu v3=%llu legacy=%llu\n",
		   queries, misses, iorap2_served, served_v3, served_legacy);
#ifndef MODULE
	seq_printf(m, "mi_lb_pte snapshots=%llu hot=%llu replays=%llu requested=%llu cancelled=%llu\n",
		   mi_snapshots, mi_hot_pages, mi_replays, mi_requested, mi_cancelled);
#endif
	mutex_unlock(&iorap2_ioctl_lock);
	return 0;
}

static int __init iorap2_init(void)
{
	struct proc_dir_entry *collect;
	int ret;

	iorap2_proc = proc_mkdir("iorap_node", NULL);
	if (!iorap2_proc)
		return -ENOMEM;
	collect = proc_create_single("collect", 0444, iorap2_proc, iorap2_show);
	if (!collect || !proc_create_single("stats", 0400, iorap2_proc, stats_show)) {
		ret = -ENOMEM;
		goto remove_proc;
	}
	ret = register_trace_android_vh_filemap_read(iorap2_read, NULL);
	if (ret)
		goto remove_proc;
	ret = register_trace_android_vh_filemap_map_pages(iorap2_map, NULL);
	if (ret)
		goto unregister_read;
	ret = register_trace_android_vh_filemap_fault_start(iorap2_fault, NULL);
	if (ret)
		goto unregister_map;
	ret = misc_register(&iorap2_device);
	if (!ret) {
		pr_info("rothko: IORap2 V3 launch recorder ready\n");
		return 0;
	}
	unregister_trace_android_vh_filemap_fault_start(iorap2_fault, NULL);
unregister_map:
	unregister_trace_android_vh_filemap_map_pages(iorap2_map, NULL);
unregister_read:
	unregister_trace_android_vh_filemap_read(iorap2_read, NULL);
	tracepoint_synchronize_unregister();
remove_proc:
	proc_remove(iorap2_proc);
	return ret;
}

static void __exit iorap2_exit(void)
{
	misc_deregister(&iorap2_device);
	proc_remove(iorap2_proc);
	unregister_trace_android_vh_filemap_fault_start(iorap2_fault, NULL);
	unregister_trace_android_vh_filemap_map_pages(iorap2_map, NULL);
	unregister_trace_android_vh_filemap_read(iorap2_read, NULL);
	tracepoint_synchronize_unregister();
	cancel_delayed_work_sync(&uid_work);
	cancel_delayed_work_sync(&compiler_work);
#ifndef MODULE
	cancel_delayed_work_sync(&hot_sweep_work);
#endif
	drop_all();
}

module_init(iorap2_init);
module_exit(iorap2_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Rothko HyperOS IORap2 MiCode and V3 launch recorder");
