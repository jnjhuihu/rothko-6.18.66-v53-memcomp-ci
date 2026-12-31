/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _MM_MEMCOMP_ZMS_H
#define _MM_MEMCOMP_ZMS_H

/*
 * Port of Crystal HybridSwap v3.5's size classes, fullness selection,
 * store batching and write limits to memcomp. See drivers/crystalfrostwork/
 * crystal_hybridswap/{zms.[ch],core.c} at whitewhale0612 cdb8a029f30b.
 *
 * A block here is one immutable swap folio. Only unpublished blocks may
 * accept more objects. Keep offsets byte-exact, so different size classes
 * can use leftover space without padding. Existing slot guards replace
 * Crystal's handle map and each committed member owns a swap reference.
 * All writer state is serialized by memcomp_writeback_lock (W).
 */
#define MC16_ZMS_OPEN		4
#define MC16_ZMS_ALIGN		16U
#define MC16_ZMS_DAY		86400ULL

struct mc16_zms_block {
	unsigned int first;
	unsigned int nr;
	unsigned int bytes;
	unsigned int size_class;
};

static struct mc16_zms_block mc16_zms_blocks[MC16_ZMS_OPEN];

static struct {
	bool enabled;
	unsigned int life;
	unsigned int delay;
	u64 retry_at;
	u64 quota;
	u64 window;
	u64 used;
	u64 blocks;
	u64 objects;
	u64 compressed;
	u64 packed;
	u64 payload;
	u64 quota_skips;
	u64 backoff_skips;
	u64 errors;
} mc16_zms = {
	.enabled = PAGE_SHIFT == 12 && !IS_ENABLED(CONFIG_MEMCOMP_KUNIT_TEST),
};

static atomic64_t mc16_zms_reads = ATOMIC64_INIT(0);
static atomic64_t mc16_zms_hits = ATOMIC64_INIT(0);
static atomic64_t mc16_zms_read_errors = ATOMIC64_INIT(0);

static int __init mc16_zms_setup(char *str)
{
	bool value;

	if (PAGE_SHIFT == 12 && !kstrtobool(str, &value))
		mc16_zms.enabled = value;
	return 1;
}
__setup("memcomp.zms=", mc16_zms_setup);

/* Same tiers as crystal_hybridswap_dev_life_quota_percent(). No UFS
 * information is guessed. Userspace may supply a tier on this platform.
 */
static u64 mc16_zms_quota_blocks(void)
{
	static const unsigned int percent[] = { 100, 75, 50, 10 };

	return (mc16_zms.quota >> PAGE_SHIFT) * percent[mc16_zms.life] / 100;
}

static void mc16_zms_refresh(u64 now)
{
	if (now - mc16_zms.window >= MC16_ZMS_DAY) {
		mc16_zms.window = now;
		mc16_zms.used = 0;
	}
}

static bool mc16_zms_over_quota(unsigned int pending)
{
	return mc16_zms.quota &&
	       mc16_zms.used + pending >= mc16_zms_quota_blocks();
}

/* Gate only new writeback. Reads, swapoff, and in-flight completions
 * never depend on a policy switch, free quota, or the retry timer.
 */
static int mc16_zms_begin(u64 now)
{
	if (!mc16_zms.enabled)
		return 0;
	mc16_zms_refresh(now);
	if (now < mc16_zms.retry_at) {
		mc16_zms.backoff_skips++;
		return -EAGAIN;
	}
	if (mc16_zms_over_quota(0)) {
		mc16_zms.quota_skips++;
		return -EDQUOT;
	}
	mc16_zms_active = true;
	return 0;
}

static void mc16_zms_end(int ret, unsigned long freed, u64 now)
{
	if (!mc16_zms_active)
		return;
	mc16_zms_active = false;
	if (ret == -ENOSPC || ret == -ENODEV || ret == -ENXIO ||
	    ret == -EOPNOTSUPP || ret == -EIO) {
		mc16_zms.errors++;
		mc16_zms.delay = mc16_zms.delay ?
			min_t(unsigned int, mc16_zms.delay * 2, 60) : 5;
		mc16_zms.retry_at = now + mc16_zms.delay;
	} else if (freed) {
		mc16_zms.delay = 0;
		mc16_zms.retry_at = 0;
	}
}

/* Adapt zms_size_to_class() and zms_block_fullness() to actual bytes. */
static unsigned int mc16_zms_class(unsigned int len)
{
	return (len - 1) / MC16_ZMS_ALIGN;
}

static unsigned int mc16_zms_rank(const struct mc16_zms_block *b,
				  unsigned int size_class)
{
	unsigned int pct = b->bytes * 100U / PAGE_SIZE;
	unsigned int group = pct <= 33 ? 0 : pct <= 66 ? 1 : 2;

	/* Prefer the same size class within a fullness group. */
	return (group * 2 + (b->size_class == size_class)) * PAGE_SIZE +
		b->bytes;
}

/* Prefer filling a live batch block to opening another. If none fit,
 * seal the fullest block first, leaving smaller holes available to fill.
 */
static struct mc16_zms_block *mc16_zms_pick(unsigned int len)
{
	struct mc16_zms_block *best = NULL, *empty = NULL;
	struct mc16_zms_block *fullest = &mc16_zms_blocks[0];
	unsigned int i, rank = 0;

	for (i = 0; i < ARRAY_SIZE(mc16_zms_blocks); i++) {
		struct mc16_zms_block *b = &mc16_zms_blocks[i];
		unsigned int score;

		if (!b->nr) {
			if (!empty)
				empty = b;
			continue;
		}
		if (b->bytes > fullest->bytes)
			fullest = b;
		if (!memcomp_writeback_pack_fits(b->nr, b->bytes, len))
			continue;
		score = mc16_zms_rank(b, mc16_zms_class(len));
		if (!best || score > rank) {
			best = b;
			rank = score;
		}
	}
	return best ?: (empty ?: fullest);
}

/* A block owns its staging guards until submit transfers them to the
 * completion batch. Failed preparation rolls back just these members.
 */
static int mc16_zms_seal(struct mc16_zms_block *b, int error)
{
	unsigned int i;

	if (!b->nr)
		return error;
	if (!error)
		error = mc16_writeback_write_slot(b->first, b->nr);
	if (error) {
		for (i = 0; i < b->nr; i++)
			mc16_writeback_stage_abort(&mc16_writeback_members[b->first + i]);
	} else {
		/* Count actual submissions, including later failed I/O. */
		mc16_zms.used++;
		mc16_zms.blocks++;
		mc16_zms.objects += b->nr;
		mc16_zms.payload += b->bytes;
		if (b->nr > 1)
			mc16_zms.packed++;
		if (b->nr > 1 || b->bytes < PAGE_SIZE)
			mc16_zms.compressed += b->nr;
	}
	*b = (struct mc16_zms_block) { };
	return error;
}

static int mc16_zms_flush(void)
{
	unsigned int i;
	int ret = 0;

	for (i = 0; i < ARRAY_SIZE(mc16_zms_blocks); i++)
		ret = mc16_zms_seal(&mc16_zms_blocks[i], ret);
	return ret;
}

static int mc16_zms_stage(struct mc16_writeback_member *staged)
{
	struct mc16_zms_block raw = { };
	struct mc16_zms_block *b;
	unsigned int len = staged->length;
	int ret;

	if (WARN_ON_ONCE(!len || len > PAGE_SIZE)) {
		ret = -EIO;
		goto abort;
	}
	/* Incompressible pages never displace a partial block. */
	b = len == PAGE_SIZE ? &raw : mc16_zms_pick(len);
	if (b->nr && !memcomp_writeback_pack_fits(b->nr, b->bytes, len)) {
		ret = mc16_zms_seal(b, 0);
		if (ret)
			goto abort;
	}
	if (!b->nr) {
		unsigned int reserved = mc16_writeback_members_used /
					MEMCOMP_WRITEBACK_PACK_MAX;

		if (WARN_ON_ONCE(reserved >= MEMCOMP_WRITEBACK_BATCH ||
				 reserved < mc16_writeback_batch_used)) {
			ret = -ENOBUFS;
			goto abort;
		}
		if (mc16_zms_over_quota(reserved - mc16_writeback_batch_used)) {
			mc16_zms.quota_skips++;
			ret = -EDQUOT;
			goto abort;
		}
		/* One disjoint range per physical slot, including open slots.
		 * No allocation or relocation of a guard during reclaim.
		 */
		b->first = mc16_writeback_members_used;
		mc16_writeback_members_used += MEMCOMP_WRITEBACK_PACK_MAX;
		b->size_class = mc16_zms_class(len);
	}
	mc16_writeback_members[b->first + b->nr++] = *staged;
	*staged = (struct mc16_writeback_member) { };
	b->bytes += len;
	if (b->bytes == PAGE_SIZE || b->nr == MEMCOMP_WRITEBACK_PACK_MAX)
		return mc16_zms_seal(b, 0);
	return 0;
abort:
	mc16_writeback_stage_abort(staged);
	return ret;
}
#endif
