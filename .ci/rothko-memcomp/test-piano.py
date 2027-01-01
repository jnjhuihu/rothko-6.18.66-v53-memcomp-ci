#!/usr/bin/env python3
"""Exercise selected functions from the patched KG6 source on simulated inputs.
Usage: python3 selftest.py /path/to/patched/common
This runs user-space policy tests only. It does not execute kernel code in situ.
"""
import os,sys,subprocess as sp,re,tempfile,hashlib,json
from pathlib import Path
if len(sys.argv)!=2: raise SystemExit(__doc__)
k=Path(sys.argv[1])
vm=(k/"mm/vmscan.c").read_text(encoding="utf8")
ra=(k/"mm/dynamic_readahead.c").read_text(encoding="utf8")
pa=(k/"mm/page_alloc.c").read_text(encoding="utf8")
def part(s,a,b):
 i=s.index(a);return s[i:s.index(b,i+len(a))]
def fn(s,name):
 m=re.search(r'^(?:static )?(?:inline )?(?:[\w ]+[\s*]+)'+name+r'\(',s,re.M)
 assert m,name
 return s[m.start():s.index('\n}',m.start())+2]+'\n'
common=r'''
#undef NDEBUG
#include <stdint.h>
#include <stdbool.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
typedef uint32_t u32, __u32;
typedef uint64_t u64, __u64, pgoff_t,atomic64_t;
typedef int32_t s32;
typedef int64_t s64,__s64;

#define __read_mostly
#define __user
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,y) ((x)=(y))
#define likely(x) (x)
#undef min
#undef max
#define min(x,y) ((x)<(y)?(x):(y))
#define max(x,y) ((x)>(y)?(x):(y))
#define min_t(t,x,y) min((t)(x),(t)(y))
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(*(x)))
#define atomic64_inc(p) (++*(p))
#define atomic64_add(n,p) (*(p)+=(n))
#define atomic64_read(p) (*(p))
#define ATOMIC64_INIT(x) (x)
#define PF_KTHREAD 1
#define PF_EXITING 2
#define SCHED_NORMAL 0
#define NSEC_PER_MSEC 1000000ull
#define time_after_eq(a,b) ((long)((a)-(b))>=0)
#define msecs_to_jiffies(v) ((v)/4UL)
#define HZ 250UL
#define spin_lock(m) ((void)0)
#define spin_unlock(m) ((void)0)
#define raw_spin_lock_irqsave(m,f) ((void)0)
#define raw_spin_unlock_irqrestore(m,f) ((void)0)
#define DEFINE_SPINLOCK(x) int x
#define DEFINE_MUTEX(x) int x
#define mutex_lock(m) ((void)0)
#define mutex_unlock(m) ((void)0)
#define _IOW(t,n,v) (n)
#define module_param_named(a,b,c,d)
#define copy_from_user(d,s,n) (memcpy(d,s,n),0)
struct task_struct {int pid,tgid,flags,refs,policy,nice,mm;struct reclaim_state *reclaim_state;};
static struct task_struct tasks[32],*current=&tasks[0];
'''
body=common+r"""
struct folio {int flags, maps;};
#define folio_test_large(p) ((p)->flags&1)
#define folio_is_file_lru(p) (!((p)->flags&2))
#define folio_test_anon(p) ((p)->flags&4)
#define folio_test_dirty(p) ((p)->flags&8)
#define folio_test_writeback(p) ((p)->flags&16)
#define folio_test_workingset(p) ((p)->flags&32)
#define folio_test_swapcache(p) ((p)->flags&64)
#define folio_test_active(p) ((p)->flags&128)
#define folio_test_referenced(p) ((p)->flags&256)
#define folio_test_private(p) ((p)->flags&512)
#define folio_mapped(p) ((p)->flags&1024)
#define folio_contain_hwpoisoned_page(p) ((p)->flags&2048)
#define folio_evictable(p) (!((p)->flags&4096))
#define folio_mapcount(p) ((p)->maps)
enum folio_references { FOLIOREF_RECLAIM, FOLIOREF_RECLAIM_CLEAN, FOLIOREF_KEEP, FOLIOREF_ACTIVATE };
struct mem_cgroup {int root,offline,low,min,refs;};
static bool mem_disabled;
#define mem_cgroup_disabled() mem_disabled
#define mem_cgroup_online(c) (!(c)->offline)
#define mem_cgroup_is_root(c) ((c)->root)
#define mem_cgroup_below_min(k,c) ((c)->min)
#define mem_cgroup_below_low(k,c) ((c)->low)
static bool tryget(struct mem_cgroup *c){if (c->offline) return false;c->refs++;return true;}
#define mem_cgroup_tryget_online(c) tryget(c)
#define mem_cgroup_put(c) (--(c)->refs)
#define GFP_KERNEL 3
#define __GFP_NOFAIL 4
#define __GFP_HIGH 8
#define __GFP_MEMALLOC 16
#define __GFP_NORETRY 32
#define __GFP_RETRY_MAYFAIL 64
#define DEF_PRIORITY 12
#define fatal_signal_pending(p) ((p)->flags&4)
#define tsk_is_oom_victim(p) ((p)->flags&8)
#define smp_load_acquire(p) (*(p))
static bool lockok,canqueue;
#define spin_trylock(m) lockok
#define queue_work(w,j) canqueue
typedef int gfp_t;
struct scan_control {int may_writepage,may_unmap,may_swap,target_mem_cgroup, proactive, hibernation_mode, nr_to_reclaim, nr_reclaimed, order, priority, memcg_low_reclaim, memcg_full_walk, compaction_ready, file_is_tiny, gfp_mask;};

struct work_struct {int dummy;};
struct reclaim_state {unsigned long reclaimed;};
struct workqueue_struct {int dummy;};
struct kobject;
struct kobj_attribute;
struct vm_fault;
struct kernel_param;
static int ks, gen, online, shrinks, acquired, saved;
static struct reclaim_state *rs_active;
static u64 ticks;
#define DECLARE_WORK(n,fn) int n
#define current_is_kswapd() ks
#define lru_gen_enabled() gen
#define cgroup_reclaim(sc) ((sc)->target_mem_cgroup)
#define node_online(n) (online)
static u64 step_ns=1000001;
#define ktime_get_ns() (ticks+=step_ns)
#define fs_reclaim_acquire(g) (++acquired)
#define fs_reclaim_release(g) (--acquired)
#define memalloc_noreclaim_save() (++saved)
#define memalloc_noreclaim_restore(f) (saved-=(f))
#define set_task_reclaim_state(t,rs) (rs_active=(rs))
#define shrink_slab(g,n,c,p) (++shrinks)
#define PAGE_SHIFT 12
#define div64_ul(n,d) ((n)/(d))
#define xchg(p,v) ({unsigned int old=*(p);*(p)=(v);old;})
static int min_free_kbytes=16384,watermark_scale_factor=10,updates;
static unsigned long ram=4194304;
#define totalram_pages() ram
#define setup_per_zone_wmarks() (++updates)
static char *next_token(char **p,const char *sep){
 if(!*p)return NULL;
 char *s=*p,*end=s+strcspn(s,sep);
 if(*end){*end=0;*p=end+1;}else *p=NULL;
 return s;
}
#define strsep(p,sep) next_token(p,sep)
static int parse_int(const char *s,unsigned int base,int *v){
 char *end; errno=0; long long x=strtoll(s,&end,base);
 if(end==s||errno||(*end && strcmp(end,"\n"))||x<INT_MIN||x>INT_MAX)return -EINVAL;
 *v=(int)x;return 0;
}
#define kstrtoint parse_int
static int kstrtouint(const char *s,unsigned int b,unsigned int *v){
 int tmp;if(parse_int(s,b,&tmp)||tmp<0)return -EINVAL;
 *v=(unsigned int)tmp;return 0;
}
#define ssize_t long long
static bool pressure;
static bool pressure_background(void){return pressure;}
static u32 owner;
#define current_uid() owner
#define __kuid_val(u) (u)
#define DECLARE_BITMAP(name,n) bool name[n]
#define clear_bit(i,a) ((a)[i]=false)
#define set_bit(i,a) ((a)[i]=true)
#define test_bit(i,a) ((a)[i])
#define EROFS_SUPER_MAGIC_V1 0xe0f5e1e2
struct super_block {u64 s_magic;};
struct inode {struct super_block *i_sb;};
struct address_space {struct inode *host;};
struct readahead_control {struct address_space *mapping;};
struct file_ra_state;
"""
body+=part(vm,"static unsigned int mi_rmap_threshold","#endif")
node=fn(vm,"lru_gen_shrink_node")
assert node.index("shrink_root_memcg_slab(") < node.index("shrink_many(")
assert vm.count("rothko_shrink_group_slab(sc,")==1
assert "rothko_shrink_group_slab(sc," in fn(vm,"shrink_one")
body+=part(vm,"#define ROTHKO_SLAB_SLOW_NS","static ssize_t slab_async_mode_show")
body+=fn(vm,"mi_mapcount_thres_store")+fn(vm,"slab_async_mode_store")
body+=part(pa,"static unsigned int mi_extra_kb;","#endif")
body+=fn(pa,"extra_free_kbytes_store")
body+=part(ra,"#define FA_UID_BASE","static bool pressure_background")
body+=part(ra,"unsigned long rothko_ra_cap","static int fa_get")
body+=r"""
static long long wm(const char *s){return extra_free_kbytes_store(NULL,NULL,s,strlen(s));}
int main(void){
 unsigned long n=0,m=0,limit,req;
 for (int p=0;p<2;p++) for (limit=0;limit<257;limit++) for(req=0;req<=limit+1;req++){
  pressure=p;
  for(int prev=0;prev<=1;prev++){
   unsigned long r=rothko_ra_cap(limit+prev,limit,req);
   unsigned long want=!p||prev||limit<=8||!req||req>=limit?limit:max(8UL,max(limit/2,req));
   assert(r==want && r<=limit && r>=min(limit,req));n++;
  }
 }
 for(unsigned pages=1;pages<=512;pages++)for(unsigned delta=0;delta<=pages;delta++)for(int p=0;p<2;p++){
  pressure=p; pgoff_t lo=delta%17,start=lo,offset=lo+delta;
  unsigned size=pages,async=pages/4;
  adjust_readaround(NULL,pages,offset,&start,&size,&async);
  if (!p||pages<=8||delta==pages) assert(start==lo&&size==pages);
  else assert(start>=lo&&start+size<=lo+pages&&start<=offset&&offset<start+size&&size==max(8,pages/2)&&async==size/4);
  m++;
 }

 printf("PASS readahead %lu file windows, %lu mmap windows\n",n,m);
 assert(enable && !ra_close_large_folio_enable && !ra_ready && !mi_extra_kb && mi_rmap_threshold==32 && rothko_slab_mode==1);
 assert(fa_set("9999",NULL)==-EINVAL && fa_set("10512",NULL)==-ENOSPC);
 assert(!fa_set("10000",NULL) && !fa_set("10511",NULL));
 ra_ready=true;
 for(int k=0;k<8;k++)for(int i=9999;i<=10512;i++){
   bool around=k&1;enable=k&2;ra_ready=k&4;owner=i;
   adjust_fault_around(NULL,NULL,&around);
   assert(around==((k&1)&&!(k==7&&(i==10000||i==10511))));
 }
 assert(!fa_set("0",NULL) && !have_exclusions);
 struct super_block sb={EROFS_SUPER_MAGIC_V1};
 struct inode inode={&sb};struct address_space map={&inode};struct readahead_control rac={&map};
 for(int i=0;i<32;i++){
   bool bypass=i&1;enable=i&2;ra_ready=i&4;ra_close_large_folio_enable=i&8;sb.s_magic=i&16?EROFS_SUPER_MAGIC_V1:0;
   erofs_bypass(NULL,&rac,NULL,0,NULL,&bypass);
   assert(bypass==((i&1)||i==30));
 }
 puts("PASS UID exclusions, clear, EROFS, disabled states, existing veto");
 assert(wm("4")==1 && updates==1 && mi_extra_kb==4);
 assert(wm("4")==1 && updates==1);
 assert(wm("16384 10 8")==10 && updates==2 && mi_extra_kb==8);
 assert(wm("-1 -1 12")==8 && mi_extra_kb==12);
 assert(wm("123 10 8")==-EAGAIN && wm("16384 50 8")==-EAGAIN && mi_extra_kb==12);
 assert(wm("262144")==6 && wm("262148")==-ERANGE && wm("-4")==-ERANGE);
 assert(wm("")<0 && wm("2")==-EINVAL && wm("8 4")<0 && wm("1 2 3 4")<0 && wm("bad")<0 && wm("2147483648")<0);
 assert(extra_free_kbytes_store(NULL,NULL,"4\0x",3)==-EINVAL);
 ram=32768;
 assert(wm("4096")==4 && wm("4100")==-ERANGE && wm("0")==1 && mi_extra_kb==0);
 assert(mi_zone_extra(4,1,0)==0);
 for(unsigned j=1;j<=8192;j++) {
   unsigned long z1=j,z2=8193-j,extra=j%257;
   unsigned long z=mi_zone_extra(extra,z1,8193)+mi_zone_extra(extra,z2,8193);
   assert(z<=extra && z+1>=extra);
 }
 puts("PASS watermark validation, limits, stale snapshots, reset and 8192 zone splits");
 assert(mi_mapcount_thres_store(NULL,NULL,"1",1)<0 && mi_mapcount_thres_store(NULL,NULL,"4097",4)<0);
 assert(mi_mapcount_thres_store(NULL,NULL,"32",2)==2 && mi_rmap_threshold==32);
 for(int i=0;i<4096;i++) {
   ks=!(i&1);gen=!(i&2);struct scan_control sc={.priority=i&4?5:6,.order=i&8,.may_unmap=!(i&16),
    .may_swap=!(i&32),.may_writepage=!(i&64),.proactive=i&128,.hibernation_mode=i&256,.target_mem_cgroup=i&512,.file_is_tiny=i&1024,.memcg_low_reclaim=i&2048};
   assert(mi_rmap_begin(&sc)==(i?0:32));
 }
 ks=gen=1;
 struct scan_control normal={.may_unmap=1,.may_swap=1,.may_writepage=1};
 for(int p=0;p<=12;p++){
   normal.priority=p;
   assert(mi_rmap_begin(&normal)==(p>=6?32:0));
 }
 assert(mi_rmap_lists==8 && mi_rmap_deep==7);
 assert(mi_mapcount_thres_store(NULL,NULL,"0",1)==1 && !mi_rmap_threshold);
 assert(!mi_rmap_begin(&normal));
 struct folio hot={.maps=32};
 unsigned coins=0;
 for(int n=1;n<=1024;n++){
   int r=mi_rmap_check(&hot,32,&coins);
   assert(r==(n%16==0?FOLIOREF_ACTIVATE:FOLIOREF_RECLAIM));
 }
 assert(mi_rmap_budget==64 && mi_rmap_activated==64);
 struct folio f={0};unsigned count=0;
 for (int flag=0;flag<64;flag++)for(int maps=0;maps<65;maps++)for(int credit=0;credit<=16;credit++){
   f.maps=maps;f.flags=flag;unsigned c=credit;
   int ret=mi_rmap_check(&f,32,&c);
   int want=FOLIOREF_RECLAIM;
   if (!(flag&31)&&credit>=15) {
     if(maps>=32)want=FOLIOREF_ACTIVATE;
     else if(maps>=16&&(flag&32))want=FOLIOREF_KEEP;
   }
   assert(ret==want);assert(ret==FOLIOREF_RECLAIM || c==0);count++;
 }
 unsigned tries=0;
 for(int k=0;k<65536;k++){
  struct mem_cgroup cg={k&1,k&2,k&4,k&8,0};current->mm=1;current->flags=k>>4&15;
  struct scan_control sc={.nr_to_reclaim=16,.nr_reclaimed=k&256?15:16,.order=k&512,.priority=k&1024?5:6,
  .memcg_low_reclaim=k&2048,.memcg_full_walk=k&4096,.compaction_ready=k&8192,.file_is_tiny=k&16384,.gfp_mask=k&32768?7:3};

  bool allowed=k==0 || (cg.root && !(k&~13));
  assert((rothko_slab_direct(&sc)&&rothko_slab_tail(&sc,&cg))==allowed);tries++;
 }
 for(int k=0;k<768;k++){
   struct mem_cgroup cg={.offline=k&1};struct scan_control sc={.priority=10,.gfp_mask=3};
   rothko_slab_wq=(k&2)?(void*)&sc:NULL;lockok=!!(k&4);canqueue=!!(k&8);rothko_slab_busy=!!(k&16);
   rothko_slab_hot_until=(k&32)?101:100;rothko_slab_mode=(k/64)%3;
   bool want=(k&31)==14 && (rothko_slab_mode==2||(rothko_slab_mode==1&&(k&32)));
   bool ok=rothko_slab_submit(&sc,1,&cg,100);assert(want==ok && cg.refs==ok);
   if(ok){assert(rothko_slab_busy&&rothko_slab_hot_until==0);mem_cgroup_put(&cg);}
   assert(!cg.refs);
 }

 printf("PASS RMAP %u decisions and 4096 eligibility cases, priorities 0-12 and 64/1024 budget, slab %u filters and 768 submissions\n",count,tries);
 struct workqueue_struct wq;
 rothko_slab_wq=&wq;lockok=canqueue=true;rothko_slab_busy=false;
 current->mm=1;current->flags=0;
 assert(slab_async_mode_store(NULL,NULL,"3",1)<0);
 for(int k=0;k<16;k++){
   struct mem_cgroup cg={0};
   struct scan_control sc={.nr_to_reclaim=16,.nr_reclaimed=16,.priority=10,.gfp_mask=3};
   assert(slab_async_mode_store(NULL,NULL,"0",1)==1);
   int before=shrinks;rothko_shrink_group_slab(&sc,1,&cg);
   assert(shrinks==before+1 && !cg.refs && !rothko_slab_busy);
   assert(slab_async_mode_store(NULL,NULL,"1",1)==1);
   rothko_shrink_group_slab(&sc,1,&cg);
   assert(shrinks==before+2 && !cg.refs && !rothko_slab_busy);
   rothko_shrink_group_slab(&sc,1,&cg);
   assert(shrinks==before+2 && cg.refs==1 && rothko_slab_busy);
   online=!(k&1);cg.low=k&2;cg.min=k&4;cg.offline=k&8;
   rothko_slab_worker(NULL);
   assert(!cg.refs && !rothko_slab_busy && !rs_active && !acquired && !saved);
   assert(shrinks==before+2+(k==0));
 }
 puts("PASS slab mode transitions, worker completion and reference release");
 online=1;
 for(int t=0;t<7;t++){
   struct mem_cgroup cg={0};
   struct scan_control sc={.nr_to_reclaim=32,.nr_reclaimed=31,.priority=10,.gfp_mask=3};
   assert(slab_async_mode_store(NULL,NULL,"1",1)==1);
   u64 armed=rothko_slab_armed,cold=rothko_slab_cold;
   step_ns=t==1?999999:1000000;
   cg.root=t==2;sc.order=t==3;
   int before=shrinks;
   rothko_shrink_group_slab(&sc,1,&cg);
   assert(shrinks==before+1 && !cg.refs && !rothko_slab_busy);
   bool arm=t==0||t>=4;
   assert(rothko_slab_armed==armed+arm);
   if(t==4)ticks+=ROTHKO_SLAB_HOT_NS;
   if(t==5)assert(slab_async_mode_store(NULL,NULL,"1",1)==1);
   if(t==6)canqueue=false;
   sc.order=0;cg.root=0;sc.nr_reclaimed=32;step_ns=500;
   rothko_shrink_group_slab(&sc,1,&cg);
   assert(rothko_slab_busy==(t==0) && cg.refs==(t==0));
   assert(rothko_slab_cold==cold+(t!=0&&t!=6));
   if(!t){
     rothko_slab_worker(NULL);
     assert(!cg.refs && !rothko_slab_busy);
     rothko_shrink_group_slab(&sc,1,&cg);
     assert(!cg.refs && !rothko_slab_busy && shrinks==before+3);
   }else assert(shrinks==before+2 && !cg.refs);
   canqueue=true;
 }
 puts("PASS slab pre-target detection, 1 ms boundary, single-use, expiry, reset and inline fallback");
 struct mem_cgroup root={.root=1};
 struct scan_control s={.nr_to_reclaim=32,.nr_reclaimed=31,.priority=6,.gfp_mask=3};
 struct reclaim_state caller={0};
 current->reclaim_state=&caller;
 ticks=100;step_ns=100;
 assert(slab_async_mode_store(NULL,NULL,"1",1)==1);
 int baseline=shrinks;
 rothko_shrink_group_slab(&s,1,&root);
 assert(!root.refs && shrinks==baseline+1);
 caller.reclaimed=1;
 rothko_shrink_group_slab(&s,1,&root);
 assert(rothko_slab_busy && root.refs==1 && shrinks==baseline+1);
 assert(s.nr_reclaimed==31 && caller.reclaimed==1);
 u64 next=rothko_root_next;
 assert(next==ticks+ROTHKO_ROOT_GAP_NS);
 rothko_slab_worker(NULL);
 assert(rothko_slab_root_done==1 && !root.refs && !rothko_slab_busy);
 assert(!acquired && !saved && !rs_active && caller.reclaimed==1);
 ticks=next-step_ns-1;
 rothko_shrink_group_slab(&s,1,&root);
 assert(rothko_slab_root_limited==1 && shrinks==baseline+3 && !root.refs);
 ticks=next-step_ns;
 rothko_shrink_group_slab(&s,1,&root);
 assert(rothko_slab_busy && root.refs==1 && rothko_slab_root_queued==2);
 rothko_slab_worker(NULL);
 assert(rothko_slab_root_done==2 && shrinks==baseline+4);
 assert(slab_async_mode_store(NULL,NULL,"2",1)==1);
 current->reclaim_state=NULL;s.nr_reclaimed=32;
 for(int i=0;i<4096;i++){
   bool send=(i&255)==0;
   online=1;mem_disabled=!!(i&1);canqueue=!(i&2);lockok=!(i&4);
   s.priority=i&8?5:6;s.nr_reclaimed=i&16?31:32;
   s.proactive=i&32;s.hibernation_mode=i&64;s.target_mem_cgroup=i&128;
   int before=shrinks;
   u64 done=rothko_slab_root_done, skipped=rothko_slab_skipped;
   rothko_shrink_group_slab(&s,1,&root);
   assert(root.refs==send && rothko_slab_busy==send);
   assert(shrinks==before+!send);
   if(send){
     rothko_shrink_group_slab(&s,1,&root);
     assert(shrinks==before+1 && root.refs==1);
     online=!(i&256);root.offline=i&512;mem_disabled=!!(i&1024);
     if(i&2048)assert(slab_async_mode_store(NULL,NULL,"0",1)==1);
     bool ran=online && !root.offline && !mem_disabled;
     rothko_slab_worker(NULL);
     assert(shrinks==before+1+ran && rothko_slab_root_done==done+ran);
     assert(rothko_slab_skipped==skipped+!ran && !root.refs && !rothko_slab_busy);
     root.offline=0;
     assert(slab_async_mode_store(NULL,NULL,"2",1)==1);
   }
 }
 puts("PASS repeat root: direct target, pending page credit without double count, 1 second boundary, 4096 worker, pressure and fallback cases");
 assert(!rothko_slab_busy && !root.refs && !acquired && !saved && !rs_active);

 return 0;
}
"""
with tempfile.TemporaryDirectory() as temp:
 p=Path(temp); c=p/'policy.c'; exe=p/('policy.exe' if os.name=='nt' else 'policy')
 c.write_bytes(body.encode())
 args=[os.environ.get("CC","cc")]
 if Path(args[0]).stem=="zig":args+=["cc"]
 args+=["-std=gnu11","-O2","-UNDEBUG","-Werror=implicit-function-declaration",str(c)]
 sp.run(args+["-o",str(exe)],check=True)
 sp.run([str(exe)],check=True,timeout=30)
 if os.environ.get("CHECK_ARM64")=="1":
  obj=p/'policy.o'
  sp.run(args+["-target","aarch64-linux-gnu","-c","-o",str(obj)],check=True)
  b=obj.read_bytes()
  if b[:6]!=bytes.fromhex('7f454c460201') or b[16:20]!=bytes.fromhex('0100b700'):raise RuntimeError('Unexpected object architecture')
  print("PASS AArch64 object generation for the isolated test harness")
