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
    start = next(source.index(line) for line in source.splitlines()
                 if line.startswith("static ") and (" " + name + "(" in line or "*" + name + "(" in line))
    return source[start:source.index("\n}", start) + 2] + "\n"


assert "schedule_delayed_work(&hot_sweep_work, MI_LB_HOT_SWEEP)" in source
assert "is_app_collec_pids(capture, task_pid(current))" in source
assert "time_before(jiffies, capture->expires)" in source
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
#define NSEC_PER_MSEC 1000000ULL
static u64 now;
static unsigned sleeps,scenario;
#define ktime_get_ns() now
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
static void usleep_range(unsigned lo,unsigned hi) {
    assert(!rcu_depth && ids[0].refs && lo==250 && hi==500 && ++sleeps<=4);
    now+=scenario==8?2500000:500000;
    if(sleeps==scenario && scenario<=4)tasks[0].uid=10101;
    if(scenario==5)tasks[0].uid=10202;
    if(scenario==6){reuse=true;tasks[0].tid=&recycled;tasks[0].uid=10101;}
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
#define schedule_delayed_work(w,d) schedule(d)
"""
mock += section("struct iorap2_v3_collect {", "struct iorap2_v3_query {")
mock += section("struct iorap2_key {", "struct iorap2_source {")
mock += section("struct iorap2_capture {", "struct iorap2_legacy {")
mock += section("static struct iorap2_capture *iorap2_active", "static struct iorap2_record iorap2_records")
mock += section("static unsigned int iorap2_nr_active;", "static u64 iorap2_published;")
for name in ("app_uid", "iorap2_key_matches", "is_app_collec_pids", "add_pid_to_pids",
             "iorap2_detach", "iorap2_free_capture", "iorap2_owner_tgid"):
    mock += function(name)
mock += r"""
static int iorap2_compile(struct iorap2_capture *capture) {
    assert(capture && capture->pid && capture->pid->refs);
    for (int i=0;i<2;i++) assert(iorap2_active[i]!=capture);
    compiled++;
    return result;
}
"""
mock += section("static void mi_lb_compiler_do_work(", "static int iorap2_query(")
mock += r"""
static void tick(unsigned long at) {
    jiffies=at;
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
    for(scenario=1;scenario<=8;scenario++){
        sleeps=0;reuse=false;pending=false;tasks[0].uid=0;tasks[0].tid=&ids[0];
        assert(!iorap2_owner_tgid(100,10101,NULL) && !sleeps);
        int ret=cmd(1,100,"uid");
        if(scenario<=4){
            assert(!ret && sleeps==scenario && iorap2_nr_active==1);
            assert(!cmd(1,101,"uid") && iorap2_nr_active==1);
            assert(!cmd(5,100,"uid"));
        }else{
            assert(ret==-ESRCH && sleeps==(scenario==7?4:1));
        }
        assert(!rcu_depth && !recycled.refs);
        empty_slots();
    }
    assert(uid_retry==8 && uid_recovered==4 && uid_retry_gone==1 && uid_retry_failed==3);
    sleeps=0;tasks[0].uid=10101;tasks[1].uid=0;
    assert(cmd(1,101,"uid")==-ESRCH && !sleeps);
    tasks[1].uid=10101;tasks[0].uid=10202;
    assert(cmd(1,100,"uid")==-ESRCH && !sleeps);
    empty_slots();
    puts("PASS UID transitions, bounded wait outside RCU, stale PID, unrelated UID, stop and thread rejection");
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
