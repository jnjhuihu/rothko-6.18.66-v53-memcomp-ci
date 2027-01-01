/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Paired long-match transfer adapted from MiCode bixi-v-oss,
 * drivers/xiaomi/lz4asm/lz4armv8/lz4armv8.S. Call under scoped_ksimd().
 * x0 = dst, x1 = match, x2 = positive multiple of 32, distance >= 32.
 */
#include <linux/linkage.h>
#include <asm/assembler.h>

.text
.p2align 4
SYM_FUNC_START(rothko_mi_lz4_copy)
1:	ldp	q0, q1, [x1], #32
	stp	q0, q1, [x0], #32
	subs	x2, x2, #32
	b.ne	1b
	ret
SYM_FUNC_END(rothko_mi_lz4_copy)
