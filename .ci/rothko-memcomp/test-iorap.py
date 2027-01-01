# SPDX-License-Identifier: GPL-2.0-only
"""Run the KG6 capture controls with synthetic task IDs and a deterministic clock."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / "drivers/misc/xiaomi_nodes/xiaomi_iorap.c").read_text(encoding="utf-8")


def section(begin, end):
    start = source.index(begin)
    return source[start:source.index(end, start + len(begin))]


def function(name):
    start = next(source.index(line + "\n") for line in source.splitlines()
                 if line.startswith("static ") and not line.endswith(";") and (" " + name + "(" in line or "*" + name + "(" in line))
    return source[start:source.index("\n}", start) + 2] + "\n"


assert "schedule_delayed_work(&hot_sweep_work, MI_LB_HOT_SWEEP)" in source
assert "is_app_collec_pids(c, task_pid(task))" in source
assert "mi_lb_accept_locked(capture, current)" in source
assert "uid_eq(capture->key.uid, current_uid())" in source
assert "cancel_delayed_work_sync(&uid_work)" in source
assert "usleep_range" not in source
assert "#define MI_LB_UID_TIME\t\tmsecs_to_jiffies(512)" in source
assert "time_before(jiffies, c->expires)" in source
assert "cancel_delayed_work_sync(&compiler_work)" in source
assert "cancel_delayed_work_sync(&hot_sweep_work)" in source
assert "#define MI_LB_COLLECT_TIME\tmsecs_to_jiffies(2000)" in source
assert "#define MAX_COLLECT_PIDS 5" in source
assert "#define IORAP2_SESSIONS\t\t2" in source
assert "#define IORAP2_V3_NAME_BYTES\t256" in source

mock = r"""
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <limits.h>
#include <stdlib.h>
#include <errno.h>

typedef uint32_t u32, kuid_t, __le32;
typedef uint64_t u64;
struct pid {u32 nr; unsigned refs;};
struct task_struct {kuid_t uid; struct pid *tgid, *tid; struct task_struct *group_leader;};
struct work_struct {int unused;};
struct iorap2_record {int unused;};
struct iorap2_source {void *file;};
struct iorap2_event {int unused;};
#define MAX_COLLECT_PIDS 5
#define IORAP2_V3_NAME_BYTES 256
#define IORAP2_SESSIONS 2
#define IORAP2_FILES 48
#define IORAP2_EVENTS 2048
#define IORAP2_V3_START 1
#define IORAP2_V3_CANCEL 6
#define IORAP2_V3_CLEAR 3
#define IORAP2_V3_FINISH 5
#define MI_LB_COLLECT_TIME 500ul
#define MI_LB_UID_TIME 128ul
#define msecs_to_jiffies(n) ((n)/4ul)
#define find_get_pid(n) get_pid(find_vpid(n))
#define SZ_16M (1u<<24)
#define PAGE_SIZE 4096
#define ARRAY_SIZE(a) (sizeof(a)/sizeof(*(a)))
#define __user
#define le32_to_cpu(v) (v)
#define make_kuid(ns,v) (v)
#define uid_valid(v) ((v)!=UINT32_MAX)
#define uid_eq(x,y) ((x)==(y))
#define __kuid_val(x) (x)
#define copy_from_user(dst,src,n) (memcpy(dst,src,n),0)
#define strscpy(dst,src,n) snprintf(dst,n,"%s",src)
#define time_before(x,y) ((long)((x)-(y))<0)
#define time_after_eq(x,y) (!time_before(x,y))
#define WRITE_ONCE(x,y) ((x)=(y))
#define mutex_lock(m) ((void)0)
#define mutex_unlock(m) ((void)0)
#define spin_lock_irqsave(m,f) ((void)(&(f)))
#define spin_unlock_irqrestore(m,f) ((void)0)
static int rcu_depth;
#define rcu_read_lock() assert(++rcu_depth==1)
#define rcu_read_unlock() assert(--rcu_depth==0)
#define task_uid(t) ((t)->uid)
#define task_tgid(t) ((t)->tgid)
#define task_pid(t) ((t)->tid)
#define pid_vnr(p) ((p)->nr)
#define pid_alive(t) (true)
#define pid_task(x,kind) mock_task(x)
#define GLOBAL_ROOT_UID 0
#define kvzalloc(n,flags) (fail_alloc?NULL:calloc(1,n))
#define kvfree(c) free(c)
#define fput(x) ((void)0)
#define iorap2_find_record(uid,name) NULL
#define iorap2_free_record(r) ((void)0)
#define mi_clear_hot(uid,name) ((void)0)
static struct task_struct tasks[10];
static struct pid ids[10];
static struct pid recycled={100,0};
static bool reuse;
static struct pid *find_vpid(u32 nr) {
    if(nr==100 && reuse)return &recycled;
    return nr>=100 && nr<110 ? &ids[nr-100] : NULL;
}
static struct task_struct *mock_task(struct pid *p) {
    if(!p || (reuse && p==ids))return NULL;
    return &tasks[p->nr-100];
}
static struct pid *get_pid(struct pid *p) {if (p) p->refs++;return p;}
static void put_pid(struct pid *p) {if (p) {assert(p->refs);p->refs--;}}
static unsigned long jiffies, deadline;
static bool pending, fail_alloc;
static int compiled, result;
static u64 expired;
static void schedule(unsigned long delay) {
    if (!pending) { pending=true;deadline=jiffies+delay; }
}
static int uid_work,compiler_work;
static bool uid_pending;
static unsigned long uid_deadline;
static void schedule_both(int *job,unsigned long delay) {
    assert(!rcu_depth);
    if(job==&compiler_work) schedule(delay);
    else if(!uid_pending){uid_pending=true;uid_deadline=jiffies+delay;}
}
#define schedule_delayed_work(w,d) schedule_both(w,d)
"""
mock += section("struct iorap2_v3_collect {", "struct iorap2_v3_query {")
mock += section("struct iorap2_key {", "struct iorap2_source {")
mock += section("enum mi_lb_identity {", "struct iorap2_legacy {")
mock += section("static struct iorap2_capture *iorap2_active", "static struct iorap2_record iorap2_records")
mock += section("static unsigned int iorap2_nr_active;", "static u64 iorap2_published;")
for name in ("app_uid", "iorap2_key_matches", "is_app_collec_pids", "add_pid_to_pids",
             "mi_lb_resolve_locked", "mi_lb_accept_locked", "iorap2_detach",
             "iorap2_free_capture", "iorap2_owner_tgid", "mi_lb_check_slot"):
    mock += function(name)
for name in ("mi_lb_verify_work",):
    mock += function(name)
mock += r"""
static int iorap2_compile(struct iorap2_capture *capture) {
    assert(capture && capture->pid && capture->pid->refs && capture->identity==MI_LB_READY);
    for (int i=0;i<2;i++) assert(iorap2_active[i]!=capture);
    compiled++;
    return result;
}
"""
mock += section("static void mi_lb_compiler_do_work(", "static int iorap2_query(")
mock += r"""
static void tick(unsigned long at) {
    jiffies=at;
    if (uid_pending && time_after_eq(jiffies,uid_deadline)) {
        uid_pending=false;
        mi_lb_verify_work(NULL);
    }
    if (pending && time_after_eq(jiffies,deadline)) {
        pending=false;
        mi_lb_do_compile(NULL);
    }
}
static void empty_slots(void) {
    for (int i=0;i<10;i++) assert(!ids[i].refs);
    assert(!iorap2_nr_active && !iorap2_active[0] && !iorap2_active[1]);
    assert(auto_saved+auto_empty+auto_failed==expired);
}
static int cmd(int action,u32 nr,const char *name) {
    struct iorap2_v3_collect a={10101,nr,""};
    snprintf(a.package,sizeof(a.package),"%s",name);
    return iorap2_control(action,&a);
}
int main(void) {
    for (int i=0;i<10;i++) {
        int leader=i<7?0:i;
        ids[i].nr=100+i;
        tasks[i]=(struct task_struct){10101,&ids[leader],&ids[i],&tasks[leader]};
    }
    for (int k=0;k<4096;k++) {
        unsigned long t=k&1 ? ULONG_MAX-(unsigned long)(k%500) : (unsigned long)k*1000;
        unsigned long started=expired;
        int before=compiled;
        pending=false;jiffies=t;result=0;
        assert(cmd(1,101,"a")==0 && deadline==t+500);
        struct iorap2_capture *a=iorap2_active[1];
        assert(a && is_app_collec_pids(a,&ids[0]) && is_app_collec_pids(a,&ids[1]));
        assert(!is_app_collec_pids(a,&ids[2]));
        struct pid reused={101,0};
        assert(!is_app_collec_pids(a,&reused));
        a->nr_events=42;
        tick(t+1+k%200);
        for (unsigned n=100;n<=105;n++) assert(!cmd(1,n,"a"));
        assert(a->nr_threads==4 && a->nr_events==42 && a->expires==t+500);
        assert(!is_app_collec_pids(a,&ids[5]));
        assert(!cmd(5,107,"a") && !cmd(6,107,"a") && iorap2_active[1]==a);
        tasks[1].uid=10102;assert(cmd(1,101,"a")==-ESRCH);tasks[1].uid=10101;
        tasks[0].uid=10102;assert(cmd(1,100,"a")==-ESRCH);tasks[0].uid=10101;
        assert(cmd(1,111,"a")==-ESRCH);
        assert(cmd(1,0,"a")==-EINVAL);
        fail_alloc=true;assert(cmd(1,107,"b")==-ENOMEM);fail_alloc=false;
        assert(!cmd(1,107,"b") && deadline==t+500);
        assert(cmd(1,108,"c")==-EBUSY);
        tick(t+499);assert(iorap2_nr_active==2 && compiled==before);
        switch(k%8) {
        case 0: tick(t+500);assert(expired==started+1 && compiled==before+1);break;
        case 1: assert(!cmd(5,101,"a"));tick(t+500);assert(compiled==before+1 && expired==started);break;
        case 2: assert(!cmd(6,100,"a"));tick(t+500);assert(compiled==before);break;
        case 3: jiffies=t+500;assert(!cmd(3,0,"a"));tick(jiffies);assert(compiled==before);break;
        case 4: result=-ENOENT;tick(t+500);assert(expired==started+1);break;
        case 5: result=-ENOMEM;tick(t+500);assert(expired==started+1);break;
        case 6: jiffies=t+500;assert(!cmd(1,102,"a"));tick(jiffies);
                assert(expired==started+1 && iorap2_nr_active==2);
                assert(!cmd(6,102,"a"));break;
        case 7: jiffies=t+500;assert(!cmd(6,100,"a"));tick(jiffies);assert(compiled==before);break;
        }
        result=0;
        assert(iorap2_nr_active==1 && pending && deadline==t+501+k%200);
        tick(t+501+k%200);empty_slots();
        tick(t+2000);empty_slots();
    }
    assert(pid_limit==4096 && auto_empty==512 && auto_failed==512 && auto_saved==5120);
    assert(stop_mismatch==8192 && start_not_found==4096);
    assert(start_uid_mismatch==8192 && uid_mismatch_thread==4096 && uid_mismatch_leader==4096);
    printf("PASS 4096 two-slot cycles: deadlines, wraparound, timeout outcomes, abort/finish/clear, PID reuse, UID checks, allocation and references\n");
    for(int i=0;i<4096;i++){
        unsigned long t=i&1 ? ULONG_MAX-((unsigned)i%128) : (unsigned long)i*1000;
        u64 recovered=uid_recovered, retry=uid_retry, timedout=uid_timeout;
        u64 rejected=uid_retry_failed,gone=uid_retry_gone,cancel=uid_cancelled;
        u64 io=uid_first_io;
        int before=compiled;
        jiffies=t;reuse=false;tasks[0].tid=&ids[0];tasks[0].uid=0;
        pending=uid_pending=false;
        assert(!iorap2_owner_tgid(100,10101,NULL,NULL));
        assert(!cmd(1,100,"uid") && uid_pending && uid_deadline==t+1);
        struct iorap2_capture *c=iorap2_active[1];
        assert(c && c->identity==MI_LB_WAIT && c->pid==ids && c->pid->refs==1);
        assert(!mi_lb_accept_locked(c,tasks) && !mi_lb_accept_locked(c,&tasks[1]));
        assert(!cmd(1,100,"uid") && uid_retry==retry+1 && c->verify_until==t+128);
        assert(!cmd(5,107,"uid") && c==iorap2_active[1]);
        tick(t+1);assert(c->identity==MI_LB_WAIT && uid_deadline==t+5);
        switch(i%16) {
        case 0: case 1: case 2: case 3:
            jiffies=t+2+(unsigned)i%126;
            tasks[0].uid=10101;
            if(i%16==0) {
                assert(mi_lb_accept_locked(c,tasks) && uid_first_io==io+1);
            } else if(i%16==1) {
                assert(!cmd(1,101,"uid"));
            } else {
                if(time_before(jiffies,t+5)) jiffies=t+5;
                tick(jiffies);
            }
            assert(c->identity==MI_LB_READY && uid_recovered==recovered+1);
            assert(mi_lb_accept_locked(c,tasks) && !cmd(1,101,"uid"));
            assert(mi_lb_accept_locked(c,&tasks[1]) && c->expires==t+500);
            tasks[0].uid=10202;assert(!mi_lb_accept_locked(c,&tasks[1]));
            tasks[0].uid=10101;tasks[1].uid=10202;assert(!mi_lb_accept_locked(c,&tasks[1]));
            tasks[1].uid=10101;
            assert(!cmd(5,101,"uid") && compiled==before+1);break;
        case 4:
            tasks[0].uid=10202;assert(!mi_lb_accept_locked(c,tasks));
            tasks[0].uid=10101;assert(!mi_lb_accept_locked(c,tasks));
            tick(t+5);assert(uid_retry_failed==rejected+1);break;
        case 5:
            reuse=true;tasks[0].uid=10101;tasks[0].tid=&recycled;tasks[0].tgid=&recycled;
            assert(!mi_lb_accept_locked(c,tasks) && !cmd(6,100,"uid"));
            assert(iorap2_active[1]==c);
            tick(t+5);assert(uid_retry_gone==gone+1);
            tasks[0].tgid=ids;break;
        case 6: case 7: case 8:
            assert(!cmd(i%16==6 ? 3 : i%16==7 ? 5 : 6,100,"uid"));
            assert(uid_cancelled==cancel+1 && !iorap2_nr_active);break;
        case 9: case 10:
            jiffies=t+128;if(i%16==10)tasks[0].uid=10101;
            assert(!mi_lb_accept_locked(c,tasks));tick(jiffies);
            assert(uid_timeout==timedout+1 && uid_retry_failed==rejected+1);break;
        case 11:
            tasks[0].tid=&recycled;tick(t+5);assert(uid_retry_gone==gone+1);break;
        case 12:
            assert(!cmd(1,107,"uid") && uid_cancelled==cancel+1);
            assert(cmd(1,100,"uid")==-EBUSY);
            assert(!cmd(6,107,"uid"));break;
        case 13:
            tasks[7].uid=0;assert(!cmd(1,107,"two"));
            assert(cmd(1,108,"third")==-EBUSY);
            tasks[7].uid=10101;tick(t+5);assert(uid_recovered==recovered+1);
            assert(!cmd(6,107,"two") && !cmd(6,100,"uid"));break;
        case 14:
            iorap2_free_capture(iorap2_detach(1));tick(t+10);
            assert(uid_cancelled==cancel+1);break;
        case 15:
            uid_pending=false;tick(t+500);
            assert(uid_timeout==timedout+1);break;
        }
        tick(t+1000);empty_slots();
        assert(!rcu_depth && !recycled.refs && !uid_pending);
        assert(compiled==before+(i%16<=3));
        assert(uid_retry==uid_recovered+uid_retry_gone+uid_retry_failed+uid_cancelled);
    }
    tasks[0].uid=10101;tasks[1].uid=0;
    assert(cmd(1,101,"uid")==-ESRCH);
    tasks[1].uid=10101;tasks[0].uid=10202;
    assert(cmd(1,100,"uid")==-ESRCH);
    tasks[0].uid=0;fail_alloc=true;assert(cmd(1,100,"uid")==-ENOMEM);
    empty_slots();
    puts("PASS UID transitions: 4096 deferred cycles, first IO, worker, join, deadlines, wrong UID, PID reuse, exit, cancellation, slot replacement, balanced refs");
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "iorap.c"
    path.write_text(mock, encoding="utf-8")
    exe = path.with_suffix(".exe" if os.name == "nt" else ".out")
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-O2", "-UNDEBUG",
                    str(path), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
