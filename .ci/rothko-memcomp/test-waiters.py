"""Exercise the KG6 queue callbacks with mock tasks and an instrumented list."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    start = source.index(name + "(")
    start = source.rindex("\n", 0, start) + 1
    return source[start:source.index("\n}", start) + 2] + "\n"


drivers = Path(sys.argv[1]) / "drivers/misc"
metis = (drivers / "xiaomi_nodes/xiaomi_metis.c").read_text()
turbo = (drivers / "mediatek/performance/rothko_sched_ext/rothko_task_turbo.c").read_text()
for hook, flag in [("mutex_list", "already_on_list"), ("futex_plist", "already_on_hb")]:
    code = function(turbo, "probe_alter_" + hook + "_add")
    guard = code.index("if (*" + flag + ")")
    assert code[guard:].splitlines()[1].strip() == "return;"
    assert guard < code.index("tt_sub_feat_enable") and "*" + flag + " = false" not in code

harness = r"""
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
struct list_head { struct list_head *next, *prev; };
struct task_struct { bool vip, turbo; };
struct rw_semaphore { struct list_head wait_list; };
struct rwsem_waiter {
    struct list_head list;
    struct task_struct *task;
    int type;
    unsigned long timeout;
    bool handoff_set, donor_wakeup;
};
#define tt_rwsem_waiter rwsem_waiter
#define metis_rwsem_waiter rwsem_waiter
#define tt_is_turbo_task(p) ((p)->turbo)
#define metis_vip_task_generic(p) ((p)->vip)
#define metis_link_boost_enabled() boost
#define tt_sub_feat_enable(x) lock
#define list_entry(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define list_for_each_safe(p, n, h) \
    for ((p) = (h)->next, (n) = (p)->next; (p) != (h); (p) = (n), (n) = (p)->next)
#define list_for_each_entry(p, h, member) \
    for (struct list_head *it = (h)->next; it != (h) && \
         ((p) = list_entry(it, struct rwsem_waiter, member)); it = it->next)
static struct task_struct *current;
static bool lock, boost;
static int adds;
static void list_add_tail(struct list_head *p, struct list_head *h)
{
    ++adds;
    if (p->next || p->prev) return; /* count a duplicate without corrupting the test */
    p->prev = h->prev; p->next = h; h->prev->next = p; h->prev = p;
}
#define list_add(p, h) list_add_tail((p), (h)->next)
"""
harness += function(metis, "metis_rwsem_waiter_prio")
harness += function(metis, "metis_alter_rwsem_list_add_hook")
harness += function(turbo, "tt_rwsem_list_add")
harness += function(turbo, "probe_alter_rwsem_list_add")
harness += r"""
int main(void)
{
    for (int i = 0; i < 128; ++i) {
        struct task_struct task = { !!(i & 1), !!(i & 2) }, other = {0};
        struct rw_semaphore sem;
        struct list_head *h = &sem.wait_list;
        struct rwsem_waiter w = { .task = &task }, prior = { .task = &other };
        bool queued = i & 4;
        current = &task; lock = i & 8; boost = i & 16;
        h->next = h->prev = h;
        if (i & 32) list_add_tail(&prior.list, h);
        adds = 0;
        if (queued) list_add_tail(&w.list, h);
        if (i & 64) metis_alter_rwsem_list_add_hook(NULL, &w, &sem, &queued);
        probe_alter_rwsem_list_add(NULL, &w, &sem, &queued);
        if (!(i & 64)) metis_alter_rwsem_list_add_hook(NULL, &w, &sem, &queued);
        if (!queued) list_add_tail(&w.list, h);
        if (adds != 1 || w.list.prev->next != &w.list || w.list.next->prev != &w.list) {
            fprintf(stderr, "rwsem case %d: %d insertions\n", i, adds);
            return 1;
        }
    }
    puts("PASS: 128 rwsem cases, both hook orders; mutex and futex guards checked");
    return 0;
}
"""
with tempfile.TemporaryDirectory() as temp:
    src = Path(temp) / "waiters.c"
    binary = src.with_suffix(".exe" if os.name == "nt" else ".out")
    src.write_text(harness)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Werror",
                    str(src), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
