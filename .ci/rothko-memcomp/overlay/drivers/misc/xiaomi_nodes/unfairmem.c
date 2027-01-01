// SPDX-License-Identifier: GPL-2.0-only
/* Adapted from MiCode bixi-v-oss drivers/staging/mi_mem_engine/unfairmem.c
 * Performance_UnfairMem, original author huzhongyang.
 */
#include <linux/cred.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/pid.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/sched/signal.h>
#include <linux/uaccess.h>
#include <linux/rothko_mi6.h>

#define MAX_PIDS 5
#define APP_START_EXIT 1
static DEFINE_SPINLOCK(scene_lock);
static struct pid *scene_pids[MAX_PIDS], *sf_pid;
static unsigned long scene_end;
static bool scene_live;

static unsigned long mi_scene_reduce(unsigned long mark, unsigned long floor)
{
	return mark > floor ? max(mark - mark / 4, floor) : mark;
}

/* The KG6 hook does not provide the zone. Apply immediately after it so
 * this particular zone's true minimum (including boost) remains a floor.
 */
unsigned long mi6_scene_mark(unsigned long mark, unsigned long floor)
{
	unsigned long flags, next = mark;
	int i;

	if (!READ_ONCE(mi6_scene) || !READ_ONCE(scene_live) || mark <= floor ||
	    time_after_eq(jiffies, READ_ONCE(scene_end)))
		return mark;
	spin_lock_irqsave(&scene_lock, flags);
	if (scene_live && time_before(jiffies, scene_end))
		for (i = 0; i < MAX_PIDS; ++i)
			if (scene_pids[i] == task_pid(current)) {
				next = mi_scene_reduce(mark, floor);
				break;
			}
	spin_unlock_irqrestore(&scene_lock, flags);
	if (next != mark)
		mi6_count(MI6_WMARK);
	return next;
}

static int mi_scene_parse(char *buf, int *args, bool sf)
{
	char *word;
	int n = 0;

	while ((word = strsep(&buf, " \t\r\n")) != NULL) {
		if (!*word)
			continue;
		if (n >= (sf ? 1 : MAX_PIDS) || kstrtoint(word, 10, &args[n]) ||
		    args[n] < 0)
			return -EINVAL;
		n++;
	}
	if (!n || (!sf && (args[0] > 2 ||
	    (args[0] == APP_START_EXIT && (n < 2 || !args[1])))))
		return -EINVAL;
	return n;
}

static ssize_t mi_scene_write(struct file *file, const char __user *user,
			      size_t count, loff_t *ppos)
{
	char buf[128];
	int args[MAX_PIDS], i, n, ret = 0;
	struct pid *fresh[MAX_PIDS] = {};
	bool sf = !!pde_data(file_inode(file));
	unsigned long flags;

	if (!uid_eq(current_euid(), GLOBAL_ROOT_UID) &&
	    !uid_eq(current_euid(), KUIDT_INIT(1000)))
		return -EPERM;
	if (!count || count >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, user, count))
		return -EFAULT;
	if (memchr(buf, 0, count))
		return -EINVAL;
	buf[count] = 0;
	n = mi_scene_parse(buf, args, sf);
	if (n < 0)
		return n;

	if (sf || args[0] == APP_START_EXIT) {
		for (i = sf ? 0 : 1; i < n; i++) {
			struct pid *p;

			if (!args[i])
				continue;
			p = find_get_pid(args[i]);
			if (!p) {
				if (sf || i == 1) {
					ret = -ESRCH;
					goto out;
				}
				continue;
			}
			fresh[sf ? 0 : i - 1] = p;
		}
	}
	spin_lock_irqsave(&scene_lock, flags);
	if (sf) {
		swap(fresh[0], sf_pid);
	} else {
		bool active = args[0] == APP_START_EXIT && READ_ONCE(mi6_scene);

		if (active && sf_pid)
			fresh[MAX_PIDS - 1] = get_pid(sf_pid);
		for (i = 0; i < MAX_PIDS; i++)
			swap(fresh[i], scene_pids[i]);
		WRITE_ONCE(scene_end, jiffies + 2 * HZ);
		WRITE_ONCE(scene_live, active);
		if (active)
			mi6_count(MI6_SCENE);
	}
	spin_unlock_irqrestore(&scene_lock, flags);
out:
	for (i = 0; i < MAX_PIDS; i++)
		put_pid(fresh[i]);
	return ret ? ret : (ssize_t)count;
}

static int mi_scene_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	int ids[MAX_PIDS], sf, i;
	bool active;

	spin_lock_irqsave(&scene_lock, flags);
	active = scene_live && READ_ONCE(mi6_scene) && time_before(jiffies, scene_end);
	sf = pid_vnr(sf_pid);
	for (i = 0; i < MAX_PIDS; i++)
		ids[i] = active ? pid_vnr(scene_pids[i]) : 0;
	spin_unlock_irqrestore(&scene_lock, flags);
	if (m->private) {
		seq_printf(m, "surfaceflinger PID :\n%d\n", sf);
	} else {
		seq_printf(m, "BOOST_SCENE: %d\n%d PID Array:\n", active, MAX_PIDS);
		for (i = 0; i < MAX_PIDS; i++)
			if (ids[i])
				seq_printf(m, "%d ", ids[i]);
		seq_putc(m, '\n');
	}
	return 0;
}

static int mi_scene_open(struct inode *inode, struct file *file)
{
	return single_open(file, mi_scene_show, pde_data(inode));
}

static const struct proc_ops mi_scene_ops = {
	.proc_open = mi_scene_open,
	.proc_read = seq_read,
	.proc_write = mi_scene_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int __init unfair_mem_init(void)
{
	struct proc_dir_entry *scene, *sf;
	struct proc_dir_entry *dir = proc_mkdir("mi_mem_engine", NULL);

	if (!dir)
		return -ENOMEM;
	scene = proc_create("scene_tid", 0660, dir, &mi_scene_ops);
	sf = proc_create_data("sf_pid", 0660, dir, &mi_scene_ops, &sf_pid);
	if (!scene || !sf) {
		remove_proc_subtree("mi_mem_engine", NULL);
		return -ENOMEM;
	}
	proc_set_user(scene, GLOBAL_ROOT_UID, KGIDT_INIT(1000));
	proc_set_user(sf, GLOBAL_ROOT_UID, KGIDT_INIT(1000));
	return 0;
}
module_init(unfair_mem_init);
MODULE_LICENSE("GPL");
