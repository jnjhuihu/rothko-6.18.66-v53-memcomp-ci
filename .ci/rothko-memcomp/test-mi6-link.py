# SPDX-License-Identifier: GPL-2.0-only
"""Run the actual Mi6 gate setters, writepid handling and expiry tables with mock tasks."""
from pathlib import Path
import os, subprocess as sp, sys, tempfile

p = Path(sys.argv[1]) / "drivers/misc/xiaomi_nodes"
m = (p / "xiaomi_metis.c").read_text()
s = (p / "mi_services.h").read_text()
ctrl = (p / "mi6.c").read_text()
def part(source, start, end):
    begin = source.index(start)
    return source[begin:source.index(end, begin)] + "\n"
def fun(source, name):
    return part(source, name, '\n}') + '}\n'

assert 'module_param_cb(metis_link_mode, &mi6_link_ops, &mi6_metis_mode, 0644)' in ctrl
for n in ['mi_fboost_enable','mi_link_enable','vip_link_enable']:
    assert 'module_param_cb(%s, &mi6_gate_ops, &%s, 0664)' % (n,n) in m
assert '__ATTR(pid, 0200, NULL, mi6_reserve_store)' in s
assert '.name = "reserve_pool"' in s and 'sysfs_create_group(kernel_kobj, &mi6_reserve_group)' in s
assert 'sysfs_put(existing)' in s
assert 'mi6_count(MI6_RETRY_BUSY_MAP);' in (Path(sys.argv[1])/'mm/vmscan.c').read_text()

c = r"""
#undef NDEBUG
#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
typedef uint64_t u64;
struct work_struct { int unused; };
struct delayed_work { bool pending; unsigned long deadline; };
struct kernel_param { void *arg; };
struct kobject; struct kobj_attribute; struct binder_transaction;
struct task_struct;
struct pid { struct task_struct *p; int refs; int nr; };
struct task_struct { int flags,refs; u64 vip; struct pid pid; };
static struct task_struct tasks[132], *current = &tasks[0];
static unsigned long jiffies;
static int auth, regs[3];
#define BIT(i) (1UL << (i))
#define HZ 250
#define PF_KTHREAD 1
#define ARRAY_SIZE(t) (sizeof(t)/sizeof((t)[0]))
#define BUILD_BUG_ON(x) _Static_assert(!(x),"size")
#define DEFINE_MUTEX(x) int x
#define DEFINE_SPINLOCK(x) int x
#define mutex_lock(l) assert(++*(l)==1)
#define mutex_unlock(l) assert(--*(l)==0)
#define spin_lock_irqsave(l,f) do { f=1; mutex_lock(l); } while(0)
#define spin_unlock_irqrestore(l,f) do { assert(f); mutex_unlock(l); } while(0)
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,y) ((x)=(y))
#define MI6_LINK_WRITE 0
#define MI6_RESERVE_PID 1
#define MI6_REGISTER 2
#define mi6_count(i) (regs[i]++)
#define time_before(a,b) ((long)((a)-(b)) < 0)
#define time_after(a,b) time_before(b,a)
#define time_after_eq(a,b) (!time_before(a,b))
#define msecs_to_jiffies(ms) (((ms)+3)/4)
#define mod_delayed_work(q,w,d) do { assert((d)>0); (w)->deadline=jiffies+(d); (w)->pending=true; } while(0)
#define metis_vip(t) ((t)->vip)
#define get_task_struct(t) ((t)->refs++)
#define put_task_struct(t) assert((t)->refs-->0)
#define atomic_t int
#define ATOMIC_INIT(n) (n)
#define atomic_inc(p) (++*(p))
#define atomic_dec(p) (--*(p))
#define atomic_read(p) (*(p))
#define uid_eq(x,y) ((x)==(y))
#define GLOBAL_ROOT_UID 0
#define current_euid() auth
#define task_tgid_vnr(t) ((t)->pid.nr)
#define task_tgid(t) (&(t)->pid)
#define pid_has_task(id,type) ((id)->p!=NULL)
static int pid_vnr(struct pid *id){return id?id->nr:0;}
static struct pid *get_task_pid(struct task_struct *t, int n) {
    t->pid.refs++; return &t->pid;
}
#define PIDTYPE_PID 0
static struct pid *find_get_pid(int id) {
    return id>0 && id<=(int)ARRAY_SIZE(tasks) ? get_task_pid(&tasks[id-1],0) : NULL;
}
static struct task_struct *get_pid_task(struct pid *id, int n) {
    if (id->p) get_task_struct(id->p);
    return id->p;
}
static void put_pid(struct pid *id) { if(id) assert(id->refs-->0); }
static bool kstr_invalid(const char *v, const char *end) {
    return v==end || (*end && strcmp(end,"\n"));
}
static int kstrtouint(const char *v, int b, unsigned *out) {
    char *end; unsigned long long n=strtoull(v,&end,b);
    if (*v=='-' || n>UINT_MAX || kstr_invalid(v,end)) return -EINVAL;
    *out=n;return 0;
}
static int kstrtoint(const char *v, int b, int *out) {
    char *end; long long n=strtoll(v,&end,b);
    if (n<INT_MIN || n>INT_MAX || kstr_invalid(v,end)) return -EINVAL;
    *out=n;return 0;
}
#define try_cmpxchg(ptr,old,v) ((*(ptr)=(v)),true)
enum mi6_role {MI_GALLOC, MI_COMPOSER, MI_MALI, MI_POOL_ALLOC, MI_ROLE_COUNT};
"""
c += part(s,'struct mi6_identity {','#ifdef CONFIG_ROTHKO_MI_BINDER_PRIO')
c += fun(s,'static ssize_t mi6_reserve_store(')
c += fun(s,'static ssize_t pids_store(')
c += part(m,'static unsigned int mi_fboost_enable', '#ifdef CONFIG_ROTHKO_MI_BINDER_PRIO')
c += part(m,'unsigned int mi6_metis_mode =', 'static const struct kernel_param_ops mi6_gate_ops')
c += fun(ctrl,'static int mi6_link_set(')
c += fun(m,'static bool metis_link_boost_enabled(')
c += part(m,'#define METIS_EXPIRY_SLOTS','static int metis_vip_set(const')
c += part(m,'#define METIS_VIP_LOCK','/* Private to kernel/locking/rwsem.c')
c += part(m,'static DEFINE_SPINLOCK(metis_hook_lock);','static bool metis_link_boost_enabled(')
c += part(m,'static u64 metis_boost_other_bits_locked(', 'static void metis_futex_clear_owner_art_mutex(')
c += fun(m,'static void metis_binder_restore_priority_hook(')
c += r"""
static void gates(void) {
    assert(mi6_metis_mode==1 && mi6_metis_requested()==7 && metis_link_boost_enabled());
    for (int i=0;i<4096;i++) {
        unsigned mask=i%8;
        for (unsigned j=0;j<3;j++) {
            struct kernel_param kp = {mi6_gates[j]};
            assert(!mi6_gate_set(mask & BIT(j) ? "3\n" : "0", &kp));
            assert(*mi6_gates[j]==1);
        }
        assert(mi6_metis_requested()==mask && metis_link_boost_enabled());
        assert(!mi6_link_set("0\n",NULL) && !metis_link_boost_enabled());
        for (unsigned j=0;j<3;j++) {
            struct kernel_param kp = {mi6_gates[j]};
            assert(!mi6_gate_set(mask & BIT(j) ? "0x2" : "0", &kp));
            assert(!*mi6_gates[j]);
        }
        assert(mi6_link_set("3",NULL)<0 && mi6_link_set("x",NULL)<0 && mi6_metis_mode==0);
        assert(!mi6_link_set("2",NULL));
        for (unsigned j=0;j<3;j++) {
            struct kernel_param kp = {mi6_gates[j]};
            assert(*mi6_gates[j] == (mask & BIT(j) ? 2U : 0U));
            assert(!mi6_gate_set("0",&kp) && !*mi6_gates[j]);
            assert(!mi6_gate_set("1",&kp) && *mi6_gates[j]==1);
        }
        assert(!mi6_link_set("1",NULL));
    }
    assert(regs[0]==4096*12);
    puts("PASS 4096 Metis cycles, force on/off, system writes, restore, invalid modes");
}
static void graphics(void) {
    auth=10000;
    assert(mi6_reserve_store(NULL,NULL,"1",1)==-EPERM);
    auth=0;
    assert(mi6_reserve_store(NULL,NULL,"2",1)==-EPERM);
    assert(mi6_reserve_store(NULL,NULL,"1\0x",3)==-EINVAL);
    assert(mi6_reserve_store(NULL,NULL,"0",1)==-EINVAL);
    assert(mi6_reserve_store(NULL,NULL,"-1",2)==-EINVAL);
    assert(mi6_reserve_store(NULL,NULL,"1",17)==-EINVAL);
    assert(!regs[1] && !regs[2]);
    assert(mi6_reserve_store(NULL,NULL,"1",1)==1 && !regs[2]);
    assert(!mi6_id_set(&mi_ids[MI_GALLOC],1));
    assert(pids_store(NULL,NULL,"1\n",2)==2);
    current=&tasks[1];
    assert(mi6_reserve_store(NULL,NULL,"2\n",2)==2);
    assert(!mi6_id_set(&mi_ids[MI_COMPOSER],2));
    assert(!mi6_id_set(&mi_ids[MI_MALI],3));
    assert(regs[1]==2 && regs[2]==4);
    for(int i=0;i<4;i++) {
        int id=i==MI_POOL_ALLOC ? 1 : i+1;
        assert(mi6_id_get(&mi_ids[i])==id && mi6_registered(i,&tasks[id-1]));
        assert(!mi6_id_set(&mi_ids[i],0));
    }
    current=tasks;
    puts("PASS reserve PID validation and allocator, composer, Mali and pool registration order");
}
static void advance(unsigned long delta) {
    for(unsigned long i=0;i<delta;i++) {
        jiffies++;
        if(metis_hook_expiry_work.pending && jiffies==metis_hook_expiry_work.deadline) {
            metis_hook_expiry_work.pending=false;
            metis_hook_expiry_workfn(NULL);
        }
        if(metis_expiry_work.pending && jiffies==metis_expiry_work.deadline) {
            metis_expiry_work.pending=false;
            metis_vip_expiry_workfn(NULL);
        }
    }
}
static void clean(void) {
    for(unsigned i=0;i<ARRAY_SIZE(tasks);i++) {
        assert(!tasks[i].vip && !tasks[i].refs && !tasks[i].pid.refs);
    }
    assert(!metis_hook_armed && !metis_hook_expiry_work.pending && !metis_expiry_work.pending);
    assert(!metis_futex_wait_count);
}
static void expiry(unsigned long start) {
    jiffies=start;
    metis_hook_boost_task(current,METIS_VIP_BINDER,50,NULL);
    advance(1);
    metis_futex_wait_record(tasks+1,3);
    advance(48);
    assert(current->vip==METIS_VIP_BINDER);
    advance(1);
    assert(!current->vip && tasks[1].refs==1);
    advance(1201);
    clean();
    metis_futex_wait_record(tasks+1,3);
    metis_hook_boost_task(current,METIS_VIP_BINDER,12,NULL);
    advance(2);
    metis_hook_boost_task(current,METIS_VIP_BINDER,50,NULL);
    advance(10);
    assert(current->vip==METIS_VIP_BINDER);
    assert(!mi6_metis_set_mode(0));
    metis_binder_restore_priority_hook(NULL,NULL);
    assert(!current->vip);
    assert(!mi6_metis_set_mode(1));
    assert(metis_futex_wait_take(tasks+1,NULL,false,0));
    advance(1250);
    clean();
    jiffies=start;
    for(int i=0;i<65;i++) {
        metis_hook_boost_task(tasks+i,METIS_VIP_LOCK,10+i,tasks+i);
        metis_futex_wait_record(tasks+i,100+i);
    }
    assert(!tasks[0].vip && !tasks[0].refs && metis_futex_wait_count==64);
    current=tasks+1;
    metis_hook_release_lock(current);
    assert(!current->vip);
    current=tasks;
    advance(1250);
    clean();
    jiffies=start;
    for(int i=0;i<129;i++)
        assert(!metis_vip_set_state(tasks+i,1,4*(50+i),true));
    assert(!tasks[0].vip && !tasks[0].pid.refs);
    advance(51);
    assert(!tasks[1].vip && tasks[2].vip==1);
    assert(!metis_vip_set_state(tasks+2,1,400,true));
    advance(1);
    assert(tasks[2].vip==1);
    assert(!metis_vip_set_state(tasks+2,1,0,false));
    advance(180);
    clean();
    jiffies=start;
    assert(!metis_vip_set_state(current,1,200,true));
    advance(49);
    assert(current->vip==1);
    advance(1);
    clean();
}
int main(void) {
    for (unsigned i=0;i<ARRAY_SIZE(tasks);i++) tasks[i].pid=(struct pid){&tasks[i],0,i+1};
    gates(); graphics();
    expiry(0UL-300*HZ); expiry(ULONG_MAX-49); expiry(0); expiry(3600UL*HZ);
    puts("PASS mixed Binder/futex deadlines, expiry at zero, extension, full tables, eviction and ref balance");
}
"""
with tempfile.TemporaryDirectory() as td:
    src=Path(td)/"link.c"
    exe=src.with_suffix(".exe" if os.name=="nt" else ".out")
    src.write_bytes(c.encode())
    sp.run([os.environ.get("CC","cc"),"-std=gnu11","-Wall","-Werror","-O2",str(src),"-o",str(exe)],check=True)
    sp.run([str(exe)],check=True)
