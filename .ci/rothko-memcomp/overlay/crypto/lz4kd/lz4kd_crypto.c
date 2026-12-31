// SPDX-License-Identifier: GPL-2.0-only
/* KG6 scomp interface for the Huawei 4 KiB page codec. */
#include <linux/crypto.h>
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <crypto/internal/scompress.h>
#include <linux/lz4kd.h>

static void *lz4kd_alloc_ctx(void)
{
	void *ctx = kvzalloc(lz4kd_encode_state_bytes_min(), GFP_KERNEL);

	return ctx ?: ERR_PTR(-ENOMEM);
}

static void lz4kd_free_ctx(void *ctx)
{
	kvfree(ctx);
}

static int lz4kd_scompress(struct crypto_scomp *tfm, const u8 *src,
			    unsigned int slen, u8 *dst, unsigned int *dlen,
			    void *ctx)
{
	int n;

	if (slen != PAGE_SIZE)
		return -EINVAL;
	n = lz4kd_encode(ctx, src, dst, slen, *dlen, 0);
	/* memcomp handles raw pages separately. Never publish an ambiguous
	 * pattern stream or a partial object through the crypto API.
	 */
	if (n <= 0 || n == 9 || n >= (int)slen || n > (int)*dlen)
		return -ENOSPC;
	*dlen = n;
	return 0;
}

static int lz4kd_sdecompress(struct crypto_scomp *tfm, const u8 *src,
			      unsigned int slen, u8 *dst, unsigned int *dlen,
			      void *ctx)
{
	if (slen >= PAGE_SIZE || slen == 9 || *dlen < PAGE_SIZE ||
	    lz4kd_decode(src, dst, slen, PAGE_SIZE) != PAGE_SIZE)
		return -EINVAL;
	*dlen = PAGE_SIZE;
	return 0;
}

static struct scomp_alg lz4kd_scomp = {
	.streams = {
		.alloc_ctx = lz4kd_alloc_ctx,
		.free_ctx = lz4kd_free_ctx,
	},
	.compress = lz4kd_scompress,
	.decompress = lz4kd_sdecompress,
	.base = {
		.cra_name = "lz4kd",
		.cra_driver_name = "lz4kd-scomp",
		.cra_module = THIS_MODULE,
	},
};

static int __init lz4kd_register(void)
{
	return crypto_register_scomp(&lz4kd_scomp);
}
module_init(lz4kd_register);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("LZ4KD page compressor for memcomp");
