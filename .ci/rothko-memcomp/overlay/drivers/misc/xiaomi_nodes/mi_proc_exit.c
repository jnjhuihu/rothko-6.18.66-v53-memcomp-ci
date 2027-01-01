// SPDX-License-Identifier: GPL-2.0-only
/* Adapted from MiCode bixi-v-oss drivers/staging/mi-perf/mi_proc_exit/proc_exit.c */
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/rothko_mi6.h>
#include <trace/hooks/sched.h>

static void extend_mmput_handler(void *unused, struct mm_struct *mm)
{
	int prev_nice = task_nice(current);

	/* Do not reprioritize an unrelated thread dropping an mm reference. */
	if (!READ_ONCE(mi6_exit) || !mm || current->mm ||
	    !(current->flags & PF_EXITING) || (current->flags & PF_KTHREAD) ||
	    !(READ_ONCE(current->group_leader->flags) & PF_EXITING) ||
	    current->policy != SCHED_NORMAL || prev_nice <= 0)
		return;

	/* Also cap the camera case at the normal foreground priority. */
	set_user_nice(current, 0);
	if (task_nice(current) < prev_nice)
		mi6_count(MI6_EXIT);
}

static int __init mi_proc_exit_init(void)
{
	return register_trace_android_vh_mmput(extend_mmput_handler, NULL);
}
module_init(mi_proc_exit_init);
MODULE_LICENSE("GPL");
