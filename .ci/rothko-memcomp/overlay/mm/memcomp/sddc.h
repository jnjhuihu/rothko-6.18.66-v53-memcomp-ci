/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _MM_MEMCOMP_SDDC_H
#define _MM_MEMCOMP_SDDC_H

/*
 * LZ4KDS for KG6. Work on already-compressed, immutable streams. A match
 * never points at another mc16 slot or reuses a token. The dictionary
 * holds no references of its own. The last owner frees the base object.
 *
 * In this tree zs handles are pointers to aligned unsigned longs. Only
 * stored payloads (never same-fill values or swap entries) use these tags.
 */
#ifdef CONFIG_CRYPTO_LZ4KD
#include <linux/lz4kd.h>
#include <linux/xxhash.h>

#define SDDC_BASE 1UL
#define SDDC_DELTA 3UL
#define SDDC_TAG 3UL
#define SDDC_MIN_LEN 256U
#define SDDC_GAIN 128U
#define SDDC_SLOTS 1024U

struct sddc_base {
	unsigned long handle;
	refcount_t refs;
	u32 key;
	u32 len;
	u32 check;
} __aligned(8);

struct sddc_child {
	struct sddc_base *base;
	unsigned long handle;
	u32 len;
	u32 check;
} __aligned(8);

static struct sddc_base sddc_table[SDDC_SLOTS];
static DEFINE_SPINLOCK(sddc_table_lock);
static atomic64_t sddc_aliases = ATOMIC64_INIT(0);
static atomic64_t sddc_deltas = ATOMIC64_INIT(0);
static atomic64_t sddc_errors = ATOMIC64_INIT(0);
static atomic64_t sddc_skipped_bytes = ATOMIC64_INIT(0);

/* Only background reclaim tries the workspace. On contention the caller
 * stores an ordinary LZ4KD object without waiting for the workspace.
 */
static DEFINE_MUTEX(sddc_pack_lock);
static struct {
	u16 state[16384];
	u8 window[2 * PAGE_SIZE];
	u8 proof[2 * PAGE_SIZE];
	u8 delta[2 * PAGE_SIZE];
	u8 copy[PAGE_SIZE];
} sddc_pack;

struct sddc_read_ctx {
	local_lock_t lock;
	u8 window[2 * PAGE_SIZE];
	u8 copy[PAGE_SIZE];
};
static DEFINE_PER_CPU(struct sddc_read_ctx, sddc_reads) = {
	.lock = INIT_LOCAL_LOCK(lock),
};

static void sddc_drop_base(struct sddc_base *b)
{
	unsigned long flags, handle = 0;

	spin_lock_irqsave(&sddc_table_lock, flags);
	if (refcount_dec_and_test(&b->refs)) {
		handle = b->handle;
		b->handle = 0;
	}
	spin_unlock_irqrestore(&sddc_table_lock, flags);
	if (handle)
		zs_free(memcomp_pools[0], handle);
}

static void sddc_put(unsigned long word)
{
	void *ptr = (void *)(word & ~SDDC_TAG);

	if ((word & SDDC_TAG) == SDDC_DELTA) {
		struct sddc_child *c = ptr;

		zs_free(memcomp_pools[0], c->handle);
		sddc_drop_base(c->base);
		kfree(c);
	} else {
		sddc_drop_base(ptr);
	}
}

static int sddc_copy(unsigned long handle, u32 len, u8 *dst, u8 *copy)
{
	void *src;

	if (!handle || !len || len >= PAGE_SIZE)
		return -EIO;
	src = zs_obj_read_begin(memcomp_pools[0], handle, copy);
	if (!src)
		return -EIO;
	memcpy(dst, src, len);
	zs_obj_read_end(memcomp_pools[0], handle, src);
	return 0;
}

static int sddc_copy_base(struct sddc_base *b, u8 *dst, u8 *copy)
{
	if (sddc_copy(b->handle, b->len, dst, copy))
		return -EIO;
	return xxh32(dst, b->len, 0) == b->check ? 0 : -EIO;
}

/* The caller owns a payload reference throughout, including writeback.
 * Rebuild the exact ordinary compressed stream, never persist a tag.
 */
static int sddc_unpack(unsigned long word, u32 len, u8 *dst)
{
	void *ptr = (void *)(word & ~SDDC_TAG);
	struct sddc_child *c = (word & SDDC_TAG) == SDDC_DELTA ? ptr : NULL;
	struct sddc_base *b = c ? c->base : ptr;
	struct sddc_read_ctx *r;
	u8 *out;
	int ret = -EIO;

	if (len < SDDC_MIN_LEN || len >= PAGE_SIZE)
		return -EIO;
	local_lock(&sddc_reads.lock);
	r = this_cpu_ptr(&sddc_reads);
	if (sddc_copy_base(b, r->window, r->copy))
		goto done;
	if (!c) {
		if (len != b->len)
			goto done;
		memcpy(dst, r->window, len);
	} else {
		if (c->len >= len || sddc_copy(c->handle, c->len, dst, r->copy))
			goto done;
		out = r->window + b->len;
		if (lz4kd_decode_delta(dst, r->window, out, c->len, len) != (int)len ||
		    xxh32(out, len, 0) != c->check)
			goto done;
		memcpy(dst, out, len);
	}
	ret = 0;
done:
	local_unlock(&sddc_reads.lock);
	if (ret)
		atomic64_inc(&sddc_errors);
	return ret;
}

struct sddc_candidate {
	u32 key;
	bool seed;
};

/* An ordinary allocation can reclaim or sleep. Recheck the bucket after
 * allocation, without holding the workspace lock across the allocator.
 */
static void sddc_seed(unsigned long *handle, const u8 *stream, u32 len,
		      const struct sddc_candidate *candidate)
{
	struct sddc_base *b;
	unsigned long flags;
	u32 check;

	if (!candidate->seed || (*handle & SDDC_TAG))
		return;
	b = &sddc_table[candidate->key % SDDC_SLOTS];
	check = xxh32(stream, len, 0);
	spin_lock_irqsave(&sddc_table_lock, flags);
	if (!b->handle) {
		b->handle = *handle;
		b->key = candidate->key;
		b->len = len;
		b->check = check;
		refcount_set(&b->refs, 1);
		*handle = (unsigned long)b | SDDC_BASE;
	}
	spin_unlock_irqrestore(&sddc_table_lock, flags);
}

/* Try an alias or verified delta before allocating the ordinary object.
 * On a miss leave the output untouched. The input stream belongs to the
 * caller until it releases its compression context or staging buffer.
 */
static bool sddc_try_pack(unsigned long *handle, const u8 *stream, u32 len,
			  struct sddc_candidate *candidate)
{
	struct sddc_base *b;
	struct sddc_child *c;
	unsigned long flags, delta;
	u32 key;
	int size;
	bool packed = false;

	if (len < SDDC_MIN_LEN || len >= PAGE_SIZE ||
	    strcmp(memcomp_compressor, "lz4kds") ||
	    !mutex_trylock(&sddc_pack_lock))
		return false;
	key = xxh32(stream, 16, 0);
	b = &sddc_table[key % SDDC_SLOTS];
	spin_lock_irqsave(&sddc_table_lock, flags);
	if (!b->handle) {
		candidate->key = key;
		candidate->seed = true;
		spin_unlock_irqrestore(&sddc_table_lock, flags);
		goto done;
	}
	if (b->key != key) {
		spin_unlock_irqrestore(&sddc_table_lock, flags);
		goto done;
	}
	refcount_inc(&b->refs);
	spin_unlock_irqrestore(&sddc_table_lock, flags);
	if (sddc_copy_base(b, sddc_pack.window, sddc_pack.copy)) {
		atomic64_inc(&sddc_errors);
		goto drop;
	}
	if (b->len == len && !memcmp(sddc_pack.window, stream, len)) {
		*handle = (unsigned long)b | SDDC_BASE;
		atomic64_inc(&sddc_aliases);
		goto replaced;
	}
	if (lz4kd_encode_state_bytes_min() > sizeof(sddc_pack.state))
		goto drop;
	memcpy(sddc_pack.window + b->len, stream, len);
	size = lz4kd_encode_delta(sddc_pack.state, sddc_pack.window,
				  sddc_pack.window + b->len, sddc_pack.delta,
				  len, sizeof(sddc_pack.delta), len);
	if (size <= 0 || (u32)size + SDDC_GAIN >= len)
		goto drop;
	memcpy(sddc_pack.proof, sddc_pack.window, b->len);
	if (lz4kd_decode_delta(sddc_pack.delta, sddc_pack.proof,
				sddc_pack.proof + b->len, size, len) != (int)len ||
	    memcmp(sddc_pack.proof + b->len, stream, len)) {
		atomic64_inc(&sddc_errors);
		goto drop;
	}
	c = kmalloc(sizeof(*c), GFP_NOWAIT | __GFP_NOWARN);
	if (!c)
		goto drop;
	if (memcomp_zs_malloc(memcomp_pools[0], size, &delta, false)) {
		kfree(c);
		goto drop;
	}
	zs_obj_write(memcomp_pools[0], delta, sddc_pack.delta, size);
	c->handle = delta;
	c->base = b;
	c->len = size;
	c->check = xxh32(stream, len, 0);
	*handle = (unsigned long)c | SDDC_DELTA;
	atomic64_inc(&sddc_deltas);
replaced:
	atomic64_add(len, &sddc_skipped_bytes);
	packed = true;
	goto done;
drop:
	sddc_drop_base(b);
done:
	mutex_unlock(&sddc_pack_lock);
	return packed;
}

#ifdef CONFIG_SYSFS
static ssize_t sddc_show(struct kobject *kobj, struct kobj_attribute *attr,
			 char *buf)
{
	return sysfs_emit(buf, "aliases=%lld deltas=%lld errors=%lld\n",
			  (long long)atomic64_read(&sddc_aliases),
			  (long long)atomic64_read(&sddc_deltas),
			  (long long)atomic64_read(&sddc_errors));
}
static struct kobj_attribute sddc_attr = __ATTR_RO(sddc);

static ssize_t sddc_skipped_bytes_show(struct kobject *kobj,
				       struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%lld\n", (long long)atomic64_read(&sddc_skipped_bytes));
}
static struct kobj_attribute sddc_skipped_bytes_attr = __ATTR_RO(sddc_skipped_bytes);
#endif
#endif
#endif
