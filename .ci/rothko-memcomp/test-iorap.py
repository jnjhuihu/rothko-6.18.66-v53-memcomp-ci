# SPDX-License-Identifier: GPL-2.0-only
"""Exercise source from the two built-in MiCode drivers with deterministic kernel stubs."""
import os,sys,re,subprocess as sp,tempfile
from pathlib import Path
k=Path(sys.argv[1])
p=k/'drivers/misc/xiaomi_nodes'
io=p/'iorap2'
def read(path):return path.read_text(encoding='utf8')
def fn(s,n):
 m=re.search(r'^[\w \t*]+\b'+n+r'\([^;{}]+\)\n\{',s,re.M)
 assert m,n
 return s[m.start():s.index('\n}',m.end())+2]+'\n'
c=read(io/'launch_boost_collect.c')
sl=read(p/'kshrink_slabd/kshrink_slabd.c')
hot=read(io/'pte_hot_preread.c')
dev=read(io/'launch_boost.c')
h=read(io/'mi_lb_def.h')
vm=read(k/'mm/vmscan.c')
assert all(x in read(p/'Makefile') for x in ['$(CONFIG_MI_IORAP)','$(CONFIG_KSHRINK_SLABD)'])
assert 'xiaomi_iorap.o' not in read(p/'Makefile')
assert 'rothko_slab_' not in vm and 'rothko_shrink_group_slab' not in vm
assert 'shrink_slab(sc->gfp_mask, pgdat->node_id, memcg, sc->priority)' in vm
assert 'register_trace_android_vh_shrink_slab_bypass(should_shrink_async' in sl
assert 'register_trace_android_vh_mmput(' in hot and 'read_swap_cache_async(' in hot
assert 'register_trace_android_vh_filemap_read(' in dev and 'register_trace_android_vh_filemap_map_pages(' in dev
assert 'msecs_to_jiffies(2000)' in c and 'uid_retry' not in c
assert 'MAX_COLLECT_PIDS 5' in h and len(re.findall(r'#define LB_\w+\s+_IOWR\(',h))==13
assert len(re.findall(r'^iorap2-y\s*\+=',read(io/'Makefile'),re.M))==8
assert 'MI_LB_PREREAD 1' in h and not re.search(r'^#define\s+MI_LB_PREREAD\b',h,re.M)
mock=r"""
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#define HZ 250UL
#define GFP_KERNEL 3
#define MAX_COLLECT_PIDS 5
#define MAX_COLLECT_FILES 4
#define RECORD_SIZE 16
#define PAGE_SHIFT 12
#define PAGE_ALIGN(n) (((n)+4095ul)&~4095ul)
#define EROFS_SUPER_MAGIC_V1 1
#define F2FS_SUPER_MAGIC 2
#define EXT4_SUPER_MAGIC 3
#define READ_ONCE(x) (x)
#define MI_LB_DBG(...) ((void)0)
#define spin_lock(m) ((void)0)
#define spin_unlock(m) ((void)0)
#define time_after(x,y) ((long)((y)-(x))<0)
#define current_uid() ((struct mock_uid){current->uid})
#define KUIDT_INIT(x) (x)
#define uid_eq(a,b) ((a).val==(b))
#define get_file(x) ((x)->refs++)
#define fput(x) do{assert((x)->refs);(x)->refs--;}while(0)
#define file_inode(f) ((f)->inode)
#define PATH_MAX 4096
#define file_path(f,b,n) ((char*)0)
#define loff_t int64_t
typedef unsigned long pgoff_t;
#define uid_t unsigned int
struct mock_uid {int val;};
typedef int vm_fault_t, gfp_t, atomic_t,atomic64_t;
struct signal_struct {int oom_score_adj;};
struct task_struct {int pid,uid;char comm[32];struct signal_struct *signal;struct task_struct *group_leader;};
static struct task_struct task,*current=&task;
static struct signal_struct sig;
static unsigned long jiffies;
struct super_block {int s_dev,s_magic;};
struct inode {struct super_block *i_sb; int i_ino;};
struct file {struct inode *inode; int refs;};
struct owner {int uid;};
struct package_info {struct owner owner;};
struct active_package_info {struct package_info *current_package;unsigned pids_num;int pids[MAX_COLLECT_PIDS];};
static struct active_package_info g_active_package;
struct collect_info {struct file *file;pgoff_t start;unsigned len;};
struct saved {int s_dev,i_ino;struct file *file;};
struct manager {unsigned cur,collected_num;unsigned long start_jiffies;struct saved tmp_file_infos[MAX_COLLECT_FILES];struct collect_info record_buf[RECORD_SIZE];};
static struct manager manager,*g_manager=&manager;
static int g_atrace_enable;
static struct owner debug_owner;
struct mem_cgroup {int refs,offline;};
static int ks,kshrink_slabd_pid=777;
static bool async_shrink_slabd_setup=true;
#define current_is_kswapd() ks
#define unlikely(x) (x)
#define atomic_cmpxchg(p,o,n) ((*(p)==(o))?(*(p)=(n),(o)):*(p))
#define atomic_set_release(p,n) (*(p)=(n))
#define atomic64_inc(p) (++*(p))
#define xchg(p,x) ({unsigned long old=*(p);*(p)=(x);old;})
#define wake_up_interruptible(q) ((void)0)
#define mem_cgroup_tryget_online(c) (!(c) || (!(c)->offline && ++(c)->refs))
#define mem_cgroup_online(c) (!(c)->offline)
#define mem_cgroup_put(c) do{if(c)assert((c)->refs--==1);}while(0)
#define node_online(n) online
#define atomic_read_acquire(p) (*(p))
#define PF_KSWAPD 1
#define PF_MEMALLOC 2
#define wait_event_freezable(q,cond) assert(cond)
#define set_freezable() ((void)0)
#define set_async_slabd_cpus() ((void)0)
static int online=1,stop,scans;
#define kthread_should_stop() stop
#define shrink_slab(g,n,m,p) do{assert(g==3 && n==1 && p==6);scans++;}while(0)
static atomic64_t slabd_queued,slabd_done,slabd_skipped,slabd_inline,slabd_bypass;
"""
mock=mock.replace('int pid,uid;', 'int pid,uid,flags;')
mock+=sl[sl.index('struct async_slabd_parameter {'):sl.index('static atomic64_t slabd_queued')]
for n in ('add_pid_to_pids','is_app_collec_pids','mi_lb_pagecache_collect','mi_lb_page_collect_on_readfile','mi_lb_page_collect_on_pagefault','mi_lb_record_buf_clear','detach_package'):mock+=fn(c,n)
for n in ('is_shrink_slabd_task','wakeup_shrink_slabd','should_shrink_async'):mock+=fn(sl,n)
mock+=fn(sl,'kshrink_slabd_func').replace('atomic_set_release(&asp.shrink_slabd_runnable, 0);','atomic_set_release(&asp.shrink_slabd_runnable, 0);stop=1;')
mock+=r"""
int main(void){
 struct package_info package={{10101}};
 struct super_block sb={1,1};
 struct inode inode={&sb,23};
 struct file f={&inode,0};
 task.signal=&sig;task.group_leader=&task;task.pid=100;
 for(unsigned i=0;i<4096;i++){
   g_active_package.current_package=&package;
   jiffies=manager.start_jiffies=(i&1)?~0UL-100:i*1000;
   sb.s_magic=1+(i%3);task.uid=0;
   for(int j=100;j<=105;j++)add_pid_to_pids(j);
   assert(g_active_package.pids_num==5 && !is_app_collec_pids(105));
   mi_lb_page_collect_on_readfile(NULL,&f,0,4096);
   assert(!f.refs && !manager.cur);
   task.uid=10101;task.pid=100;
   mi_lb_page_collect_on_readfile(NULL,&f,4096,8192);
   assert(f.refs==1 && manager.cur==1 && manager.record_buf[0].start==1 && manager.record_buf[0].len==2);
   task.pid=101;
   mi_lb_page_collect_on_pagefault(NULL,&f,7,7,12,0);
   assert(f.refs==1 && manager.cur==2 && manager.record_buf[1].start==7 && manager.record_buf[1].len==5);
   task.pid=105;mi_lb_page_collect_on_readfile(NULL,&f,0,4096);assert(manager.cur==2);
   task.pid=100;jiffies+=501;mi_lb_page_collect_on_readfile(NULL,&f,0,4096);assert(manager.cur==2);
   detach_package();mi_lb_record_buf_clear(false);assert(!f.refs && !manager.cur);
 }
 puts("PASS MiCode iorap2: 4096 read/map cycles, UID transition, 5 PIDs, 2 seconds, clock wrap, file references");
 struct mem_cgroup cg={0};
 for(int i=0;i<4096;i++){
   task.pid=100;ks=0;sig.oom_score_adj=0;bool bypass=false;
   should_shrink_async(NULL,3,1,&cg,6,&bypass);assert(bypass && !cg.refs);
   sig.oom_score_adj=200;strcpy(task.comm,"com.miui.home");
   should_shrink_async(NULL,3,1,&cg,6,&bypass);assert(bypass && !cg.refs);
   task.comm[0]=0;task.pid=777;
   should_shrink_async(NULL,3,1,&cg,6,&bypass);assert(!bypass && !cg.refs);
   task.pid=100;ks=i&1;jiffies+=249;
   should_shrink_async(NULL,3,1,&cg,6,&bypass);assert(!bypass && !cg.refs);
   jiffies+=250;
   should_shrink_async(NULL,3,1,&cg,6,&bypass);assert(bypass && cg.refs==1);
   jiffies+=250;
   should_shrink_async(NULL,3,1,&cg,6,&bypass);assert(!bypass && cg.refs==1);
   online=!(i&2);cg.offline=i&4;stop=0;
   kshrink_slabd_func(NULL);assert(cg.refs==0 && !asp.shrink_slabd_runnable);
   cg.offline=1;jiffies+=250;
   should_shrink_async(NULL,3,1,&cg,6,&bypass);assert(!bypass && !cg.refs);
   cg.offline=0;
 }
 assert(slabd_queued==4096 && slabd_bypass==8192 && slabd_done==1024 && scans==1024);
 assert(slabd_skipped==3072 && slabd_inline==8192);
 puts("PASS MiCode kshrink_slabd: 4096 cycles, foreground and launcher, worker recursion guard, HZ-1/HZ, queue conflict, offline and balanced refs");
 return 0;
}
"""
with tempfile.TemporaryDirectory() as temp:
 f=Path(temp)/'official.c';exe=f.with_suffix('.exe' if os.name=='nt' else '.out')
 f.write_bytes(mock.encode())
 sp.run([os.environ.get('CC','cc'),'-std=gnu11','-O2','-UNDEBUG',str(f),'-o',str(exe)],check=True)
 sp.run([str(exe)],check=True,timeout=20)
