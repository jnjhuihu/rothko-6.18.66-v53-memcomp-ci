/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_ROTHKO_OS4_H
#define _LINUX_ROTHKO_OS4_H

#include <linux/types.h>

struct task_struct;
#ifdef CONFIG_ROTHKO_XIAOMI_PROC_NODES
bool rothko_scene_active(void);
#endif
struct readahead_control;

#ifdef CONFIG_ROTHKO_IORAP
void rothko_iorap_ra(struct readahead_control *rac, unsigned long *limit,
		     unsigned long requested);
#endif

enum rothko_mem_op {
	ROTHKO_MEM_DIRECT, ROTHKO_MEM_SLOW, ROTHKO_MEM_IN, ROTHKO_MEM_OUT,
	ROTHKO_MEM_OPS
};

#ifdef CONFIG_ROTHKO_MI_TRACE_MEM
u64 rothko_mem_start(void);
void rothko_mem_finish(enum rothko_mem_op op, u64 start);
void rothko_mem_wakeup(void);
#else
static inline u64 rothko_mem_start(void) { return 0; }
static inline void rothko_mem_finish(enum rothko_mem_op op, u64 start) {}
static inline void rothko_mem_wakeup(void) {}
#endif

#ifdef CONFIG_ROTHKO_OS4_RTG
extern unsigned int rothko_rtg_members;
bool rothko_rtg_preference(struct task_struct *p, u32 *mask, u32 *util);
#endif

#ifdef CONFIG_ROTHKO_DYNAMIC_READAHEAD
unsigned long rothko_ra_cap(unsigned long window, unsigned long limit,
			    unsigned long requested);
#endif

#endif
