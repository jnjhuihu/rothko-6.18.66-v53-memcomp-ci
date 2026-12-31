/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _MM_MEMCOMP_ZMS_TEST_H
#define _MM_MEMCOMP_ZMS_TEST_H

#if defined(CONFIG_MEMCG) && defined(CONFIG_SWAP)
static void memcomp_test_zms_candidates(struct kunit *test)
{
	struct mc16_zms_block *a = &mc16_zms_blocks[0];
	struct mc16_zms_block *b = &mc16_zms_blocks[1];

	KUNIT_EXPECT_EQ(test, mc16_zms_class(1), 0U);
	KUNIT_EXPECT_EQ(test, mc16_zms_class(16), 0U);
	KUNIT_EXPECT_EQ(test, mc16_zms_class(17), 1U);

	mutex_lock(&memcomp_writeback_lock);
	if (mc16_writeback_members_used || mc16_zms_active) {
		mutex_unlock(&memcomp_writeback_lock);
		kunit_skip(test, "busy writer");
		return;
	}
	*a = (struct mc16_zms_block) { .nr = 1, .bytes = PAGE_SIZE - 512 };
	*b = (struct mc16_zms_block) { .nr = 1, .bytes = PAGE_SIZE / 2 };
	KUNIT_EXPECT_PTR_EQ(test, mc16_zms_pick(512), a);
	KUNIT_EXPECT_PTR_EQ(test, mc16_zms_pick(513), b);
	KUNIT_EXPECT_PTR_EQ(test, mc16_zms_pick(PAGE_SIZE - 1), b + 1);
	a->nr = MEMCOMP_WRITEBACK_PACK_MAX;
	KUNIT_EXPECT_PTR_EQ(test, mc16_zms_pick(1), b);
	*a = (struct mc16_zms_block) { };
	*b = (struct mc16_zms_block) { };
	mutex_unlock(&memcomp_writeback_lock);
}
#endif
#endif
