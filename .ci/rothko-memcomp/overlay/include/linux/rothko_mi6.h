/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_ROTHKO_MI6_H
#define _LINUX_ROTHKO_MI6_H
#include <linux/atomic.h>
#include <linux/types.h>

enum mi6_event {
	MI6_SCENE, MI6_WMARK, MI6_EXIT, MI6_BINDER,
	MI6_REFILL, MI6_HIT, MI6_DRAIN, MI6_STOCK,
	MI6_QUEUED, MI6_RETRIED, MI6_FREED, MI6_BUSY,
	MI6_LIMIT, MI6_BOOST, MI6_REGISTER, MI6_GPU, MI6_POOL_GPU,
	MI6_RESERVE_PID, MI6_LINK_WRITE, MI6_RETRY_BUSY_MAP, MI6_EVENTS
};
extern atomic64_t mi6_counts[MI6_EVENTS];
extern bool mi6_scene, mi6_exit, mi6_binder, mi6_pool, mi6_retry;

static inline void mi6_count(enum mi6_event id)
{
	atomic64_inc(&mi6_counts[id]);
}

struct task_struct;
enum mi6_role {
	MI_GALLOC, MI_COMPOSER, MI_MALI, MI_POOL_ALLOC, MI_ROLE_COUNT
};
bool mi6_registered(enum mi6_role role, struct task_struct *task);
void mi_pool_toggle(void);
#ifdef CONFIG_ROTHKO_MI_BINDER_PRIO
extern unsigned int mi6_metis_mode;
int mi6_metis_set_mode(unsigned int mode);
unsigned int mi6_metis_requested(void);
#endif
unsigned long mi6_scene_mark(unsigned long mark, unsigned long floor);
#endif
