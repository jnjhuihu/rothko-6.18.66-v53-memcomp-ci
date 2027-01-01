/* SPDX-License-Identifier: GPL-2.0-only */
/* MiCode dash-w-oss drivers/staging/binder_prio/binder_prio.c
 * Three Binder service registration nodes, plus the KG6 allocator bridge.
 * Included by mi6.c. Keep PID objects, not reusable numeric identities.
 */
#include <linux/cred.h>
#include <linux/kobject.h>
#include <linux/pid.h>
#include <linux/sched/signal.h>
#include <linux/sysctl.h>
#include <linux/sysfs.h>

struct mi6_identity {
	struct pid *pid;
};
static struct mi6_identity mi_ids[MI_ROLE_COUNT];
static DEFINE_SPINLOCK(mi_id_lock);

static int mi6_id_set(struct mi6_identity *id, int nr)
{
	struct pid *next = NULL, *old;
	unsigned long flags;

	if (!uid_eq(current_euid(), GLOBAL_ROOT_UID))
		return -EPERM;
	if (nr < 0)
		return -EINVAL;
	if (nr) {
		next = find_get_pid(nr);
		if (!next || !pid_has_task(next, PIDTYPE_TGID)) {
			put_pid(next);
			return -ESRCH;
		}
	}
	spin_lock_irqsave(&mi_id_lock, flags);
	old = id->pid;
	WRITE_ONCE(id->pid, next);
	spin_unlock_irqrestore(&mi_id_lock, flags);
	put_pid(old);
	if (nr)
		mi6_count(MI6_REGISTER);
	return 0;
}

static int mi6_id_get(struct mi6_identity *id)
{
	unsigned long flags;
	int nr = 0;

	spin_lock_irqsave(&mi_id_lock, flags);
	if (id->pid && pid_has_task(id->pid, PIDTYPE_TGID))
		nr = pid_vnr(id->pid);
	spin_unlock_irqrestore(&mi_id_lock, flags);
	return nr;
}

bool mi6_registered(enum mi6_role role, struct task_struct *task)
{
	unsigned long flags;
	bool same;

	if ((unsigned int)role >= MI_ROLE_COUNT || !task)
		return false;
	/* Avoid taking a lock on unrelated transactions. */
	if (READ_ONCE(mi_ids[role].pid) != task_tgid(task))
		return false;
	spin_lock_irqsave(&mi_id_lock, flags);
	same = mi_ids[role].pid && mi_ids[role].pid == task_tgid(task);
	spin_unlock_irqrestore(&mi_id_lock, flags);
	return same;
}

#ifdef CONFIG_ROTHKO_MI_BINDER_PRIO
static int mi6_id_ctl(const struct ctl_table *ctl, int write,
		      void *buffer, size_t *len, loff_t *pos)
{
	struct mi6_identity *id = ctl->data;
	int nr = mi6_id_get(id);
	struct ctl_table tmp = *ctl;
	int ret;

	tmp.data = &nr;
	if (write && (!*len || *pos))
		return -EINVAL;
	ret = proc_dointvec_minmax(&tmp, write, buffer, len, pos);
	if (ret || !write)
		return ret;
	return mi6_id_set(id, nr);
}

#define MI_SERVICE(name, role) { .procname = name, .data = &mi_ids[role], \
	.maxlen = sizeof(int), .mode = 0600, .proc_handler = mi6_id_ctl, \
	.extra1 = SYSCTL_ZERO, .extra2 = SYSCTL_INT_MAX }
static const struct ctl_table mi6_services[] = {
	MI_SERVICE("gallocator_pid", MI_GALLOC),
	MI_SERVICE("composer_pid", MI_COMPOSER),
	MI_SERVICE("arm_mali_pid", MI_MALI),
};
#undef MI_SERVICE
#endif

#ifdef CONFIG_ROTHKO_MI_MEMPOOL
static ssize_t pids_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%d\n", mi6_id_get(&mi_ids[MI_POOL_ALLOC]));
}

static ssize_t pids_store(struct kobject *k, struct kobj_attribute *a,
			  const char *buf, size_t n)
{
	int nr, ret;

	if (!n || n > 16 || memchr(buf, 0, n) || kstrtoint(buf, 10, &nr))
		return -EINVAL;
	ret = mi6_id_set(&mi_ids[MI_POOL_ALLOC], nr);
	return ret ? ret : (ssize_t)n;
}
static struct kobj_attribute mi6_pids = __ATTR(pids, 0600, pids_show, pids_store);
#endif

/*
 * Both graphics services use a multi-file writepid list. The first
 * entry is /sys/kernel/reserve_pool/pid. Android stops on a failed
 * write, before the role-specific registrations. The compatibility
 * entry only acknowledges the child itself:
 * a shared first entry cannot distinguish composer from allocator.
 */
static ssize_t mi6_reserve_store(struct kobject *k, struct kobj_attribute *a,
				 const char *buf, size_t n)
{
	int nr;

	if (!uid_eq(current_euid(), GLOBAL_ROOT_UID))
		return -EPERM;
	if (!n || n > 16 || memchr(buf, 0, n) || kstrtoint(buf, 10, &nr) ||
	    nr <= 0)
		return -EINVAL;
	if (nr != task_tgid_vnr(current))
		return -EPERM;
	mi6_count(MI6_RESERVE_PID);
	return n;
}

static struct kobj_attribute mi6_reserve_pid =
	__ATTR(pid, 0200, NULL, mi6_reserve_store);

static struct attribute *mi6_reserve_attrs[] = {
	&mi6_reserve_pid.attr,
	NULL,
};

static const struct attribute_group mi6_reserve_group = {
	.name = "reserve_pool",
	.attrs = mi6_reserve_attrs,
};

static int __init mi6_service_init(void)
{
	struct kernfs_node *existing;
#ifdef CONFIG_ROTHKO_MI_MEMPOOL
	struct kobject *obj;
	int ret;
#endif

#ifdef CONFIG_ROTHKO_MI_BINDER_PRIO
	if (!register_sysctl("binder_prio", mi6_services))
		return -ENOMEM;
#endif
#ifdef CONFIG_ROTHKO_MI_MEMPOOL
	obj = kobject_create_and_add("mi_mempool", kernel_kobj);
	if (!obj)
		return -ENOMEM;
	ret = sysfs_create_file(obj, &mi6_pids.attr);
	if (ret) {
		kobject_put(obj);
		return ret;
	}
#endif
	/* Keep the vendor path distinct from mi_mempool/pids. Never take
	 * ownership of an existing reserve driver or allocate a second pool.
	 */
	existing = sysfs_get_dirent(kernel_kobj->sd, mi6_reserve_group.name);
	if (existing) {
		sysfs_put(existing);
		return 0;
	}
	return sysfs_create_group(kernel_kobj, &mi6_reserve_group);
}
late_initcall(mi6_service_init);
