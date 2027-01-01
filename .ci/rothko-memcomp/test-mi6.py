# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the KG6 MiCode policy functions using isolated, deterministic mocks."""
from pathlib import Path
import subprocess as sp, os,sys,re,tempfile
k=Path(sys.argv[1]);p=k/'drivers/misc/xiaomi_nodes'
def rd(f):return f.read_text(encoding='utf-8')
def fn(f,name):
 s=rd(f)
 m=re.search(r'^(?:static )?[\w *]+\b'+name+r'\([^;{}]+\)\n\{',s,re.M)
 assert m,name
 return s[m.start():s.index('\n}',m.end())+2]+'\n'
v=rd(k/'mm/vmscan.c')
assert 'if (mi_retry_enqueue(folio))\n\t\t\t\tcontinue;' in v
assert v.index('mi_rmap_check(folio')<v.index('if (mi_retry_eligible(folio')
assert 'mi6_scene_mark(mark, min_wmark_pages(zone))' in rd(k/'mm/page_alloc.c')
assert 'FREQ_QOS_MIN' not in rd(p/'mi_powersave.c')
assert 'page_ref_freeze(page, 1)' in rd(p/'mi_mempool.c')
assert 'sched_setscheduler_nocheck' not in fn(p/'xiaomi_metis.c','metis_binder_set_priority_hook')
assert 'bool mi6_pool = IS_ENABLED(CONFIG_ROTHKO_MI_MEMPOOL);' in rd(p/'mi6.c')
assert 'bool mi6_retry = IS_ENABLED(CONFIG_ROTHKO_MI_ASYNC_RECLAIM);' in rd(p/'mi6.c')
assert 'bool mi_power_on = true;' in rd(p/'mi_powersave.c')
c=r"""
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#define MAX_PIDS 5
#define APP_START_EXIT 1
#define MI_CPUS 8
#define MI_BUF 128
#define MI_RETRY_MAX 256
#define READ_ONCE(x) (x)
#define MI6_EXIT 0
#define MI6_QUEUED 1
#define MI6_BUSY 2
#define PF_EXITING 1
#define PF_KTHREAD 2
#define SCHED_NORMAL 0
#define max(a,b) ((a)>(b)?(a):(b))
#define min(a,b) ((a)<(b)?(a):(b))
#define task_nice(t) ((t)->nice)
#define set_user_nice(t,n) ((t)->nice=(n))
#define spin_lock_irqsave(l,f) ((f)=0)
#define spin_unlock_irqrestore(l,f) ((void)(f))
#define list_add_tail(a,b) (added++)
#define wake_up_interruptible(w) (woke++)
static int counts[3],added,woke,mi_retry_nr;
static void mi6_count(int id){counts[id]++;}
struct task_struct {int flags,nice,policy;void *mm;struct task_struct *group_leader;};
static struct task_struct task, leader,*current=&task,*mi_retry_task=&leader;
static bool mi6_exit,mi6_retry;
struct mm_struct {int n;};
struct scan_control {unsigned target_mem_cgroup,proactive,may_unmap,order;};
struct folio {unsigned f;};
#define folio_is_file_lru(x) ((x)->f&1u)
#define folio_test_anon(x) ((x)->f&2u)
#define folio_test_large(x) ((x)->f&4u)
#define folio_test_dirty(x) ((x)->f&8u)
#define folio_test_writeback(x) ((x)->f&16u)
#define folio_test_mlocked(x) ((x)->f&32u)
#define folio_test_unevictable(x) ((x)->f&64u)
#define folio_test_lru(x) ((x)->f&128u)
#define folio_test_active(x) ((x)->f&256u)
#define folio_test_private(x) ((x)->f&512u)
typedef unsigned gfp_t;
#define MIGRATE_UNMOVABLE 0
#define __GFP_DIRECT_RECLAIM 1
#define __GFP_DMA 2
#define __GFP_DMA32 4
#define __GFP_HIGHMEM 8
#define __GFP_THISNODE 16
#define __GFP_MOVABLE 32
#define __GFP_RECLAIMABLE 64
#define __GFP_MEMALLOC 128
#define __GFP_ZEROTAGS 256
#define __GFP_SKIP_ZERO 512
#define __GFP_SKIP_KASAN 1024
#define __GFP_NOFAIL 2048
#define __GFP_HIGH 4096
static char *trim(char *v){while(isspace(*v))v++;int n=strlen(v);while(n&&isspace(v[n-1]))v[--n]=0;return v;}
#define strim trim
static char *split(char **buf,const char *delim){
 char *p=*buf;if(!p)return NULL;char *cut=p+strcspn(p,delim);
 if(*cut){*cut=0;*buf=cut+1;}else *buf=NULL;return p;
}
#define strsep split
static int decimal(char *v,int base,void *x){
 if(!*v||*v=='-')return -EINVAL;
 char *end;unsigned long long n=strtoull(v,&end,base);
 if(*end||n>INT_MAX)return -EINVAL;
 *(int*)x=(int)n;return 0;
}
#define kstrtoint decimal
#define kstrtouint decimal
typedef int s32;
#define FREQ_QOS_MAX_DEFAULT_VALUE INT_MAX
struct cpufreq_frequency_table {unsigned frequency;};
struct cpufreq_policy {struct cpufreq_frequency_table *freq_table;unsigned related_cpus;int constraints;};
#define cpufreq_for_each_valid_entry(i,t) for((i)=(t);(i)->frequency;(i)++)
struct freq_qos_request {int value;};
struct mi_policy {struct freq_qos_request req;struct cpufreq_policy *policy;s32 cap;};
struct mi_policy mi_policies[8];
static struct cpufreq_frequency_table table[]={{100},{300},{200},{400},{0}};
static struct cpufreq_policy groups[]={{table,0,0},{table,4,0},{table,7,0}};
static int refs, failat=-1;
#define cpumask_first(x) (x)
#define cpu_possible(x) 1
#define nr_cpu_ids 8
#define FREQ_QOS_MAX 2
#define strscpy(d,s,l) snprintf(d,l,"%s",s)
static struct cpufreq_policy *cpufreq_cpu_get(unsigned cpu){refs++;return &groups[cpu<4?0:cpu<7?1:2];}
static void cpufreq_cpu_put(struct cpufreq_policy *p){refs--;}
static int freq_qos_add_request(int *c,struct freq_qos_request *r,int type,int cap){r->value=cap;return 1;}
static int freq_qos_update_request(struct freq_qos_request *r,int cap){
 if(failat>=0 && r==&mi_policies[failat].req)return -EIO;r->value=cap;return 0;
}
"""
for file,names in [
 (p/'unfairmem.c','mi_scene_reduce mi_scene_parse'),
 (p/'mi_proc_exit.c','extend_mmput_handler'),
 (p/'xiaomi_metis.c','mi_ui_route mi_graphics_route'),
 (p/'mi_mempool.c','mi_pool_match mi_pool_allowed'),
 (k/'mm/mi_async_reclaim.h','mi_retry_eligible mi_retry_enqueue'),
 (p/'mi_powersave.c','mi_parse_limits mi_freq_index mi_cap mi_power_update')]:
 for name in names.split():c+=fn(file,name)
c+=r"""
int main(void){
 struct mm_struct mm={0};int args[5];char s[80];unsigned count=0;
 for(unsigned long m=0;m<4096;m++)for(unsigned long f=0;f<4096;f+=31){
  unsigned long got=mi_scene_reduce(m,f);
  assert(got<=m && got>=min(m,f) && got>=m-m/4);count++;
 }
 strcpy(s,"1 54 33 12 0\n");assert(mi_scene_parse(s,args,0)==5&&args[1]==54);
 strcpy(s,"0");assert(mi_scene_parse(s,args,0)==1);
 strcpy(s,"1 33 99 4 3 2");assert(mi_scene_parse(s,args,0)<0);
 strcpy(s,"1 0");assert(mi_scene_parse(s,args,0)<0);
 strcpy(s,"1 33");assert(mi_scene_parse(s,args,1)<0);
 printf("PASS scene floor %u cases, TID list and reset\n",count);
 task.group_leader=&leader;
 for(int a=0;a<64;a++)for(int n=-20;n<=19;n++){
  mi6_exit=a&1;task.flags=(a>>1)&3;task.mm=a&8?&mm:NULL;
  task.nice=n;task.policy=a&16;leader.flags=(a>>5)&1;
  extend_mmput_handler(NULL,&mm);
  assert(task.nice==((a==35&&n>0)?0:n));
 }
 assert(counts[0]==19);puts("PASS exit policy 2560 combinations");
 assert(mi_ui_route("com.miui.home","RenderThread","surfaceflinger"));
 assert(mi_ui_route("ndroid.systemui","wmshell.main","system_server"));
 assert(mi_ui_route("system_server","binder:2","ndroid.systemui"));
 assert(!mi_ui_route("com.miui.home","RenderThread","other"));
 assert(!mi_ui_route("com.miui.home2","RenderThread","surfaceflinger"));
 puts("PASS Binder direction and exact UI match");
 for(int i=0;i<64;i++){
  const char *src=(i&32)?"surfaceflinger":"other";
  bool match=mi_graphics_route(src,i&1,i&2,i&4,i&8,i&16);
  assert(match==(((i&2)&&((i&1)||(i&32)))||((i&28)==28)));
 }
 puts("PASS 64 Binder allocator, composer and Mali routing decisions");
 for(unsigned m=0;m<8192;m++)for(int ord=0;ord<2;ord++)for(int mt=0;mt<2;mt++)
  assert(mi_pool_allowed(m,ord,mt)==(m==1&&!ord&&!mt));
 assert(mi_pool_match(1000,"system_server",-900)&&!mi_pool_match(12000,"system_server",-900));
 assert(!mi_pool_match(12000,"com.miui.home",300)&&mi_pool_match(12000,"com.miui.home",0));
 puts("PASS pool 32768 GFP/order/migration cases plus foreground guards");
 struct folio fol={0};struct scan_control sc;
 for(unsigned i=0;i<65536;i++){
  fol.f=i&1023;sc.target_mem_cgroup=i&1024;sc.proactive=i&2048;sc.may_unmap=i&4096;sc.order=i&8192;
  mi6_retry=i&16384;mi_retry_task=i&32768?&task:&leader;
  assert(mi_retry_eligible(&fol,&sc)==(i==(1+4096+16384)));
 }
 mi6_retry=1; for(int i=0;i<512;i++)assert(mi_retry_enqueue(&fol)==(i<256));
 assert(added==256&&woke==256&&counts[1]==256&&counts[2]==256);
 puts("PASS retry 65536 eligibility decisions, queue cap and recursion exclusion");
 assert(mi_power_update("cpu0 50 cpu2 0 cpu4 65.0 cpu7 100",0,1)==0);
 assert(mi_policies[0].req.value==100&&mi_policies[4].req.value==300&&!refs);
 failat=4;assert(mi_power_update("reset",0,1)<0&&!refs&&mi_policies[0].req.value==100);failat=-1;
 assert(mi_power_update("cpu4 0",1,1)==0&&mi_policies[4].req.value==INT_MAX);
 assert(mi_power_update("cpu4 0",0,1)==0&&mi_policies[4].req.value==100);
 assert(mi_power_update("cpu4 0",0,0)==0&&mi_policies[4].req.value==INT_MAX);
 const char *bad[]={"","cpu9 9","cpu0","cpu0 -1","cpu1 101","cpu1 nan","cpu0 100.5","cpu0 8.5x","cpu0 0 trailing"};
 for(int i=0;i<9;i++)assert(mi_power_update(bad[i],0,1)<0&&!refs);
 for(unsigned r=0;r<=100;r++)for(unsigned i=1;i<64;i++)assert(mi_freq_index(i,r)==i*(100-r)/100);
 assert(mi_power_update("reset",0,1)==0&&!refs);
 puts("PASS PowerSave 6363 table cases, 4+3+1 CPU policies, reset, boost, rollback, bad input");
 return 0;
}
"""
with tempfile.TemporaryDirectory() as td:
 src=Path(td)/'six.c';exe=src.with_suffix('.exe' if os.name=='nt' else '.out')
 src.write_bytes(c.encode())
 sp.run([os.environ.get('CC','cc'),'-std=gnu11','-O2','-UNDEBUG',str(src),'-o',str(exe)],check=True)
 sp.run([str(exe)],check=True,timeout=25)
