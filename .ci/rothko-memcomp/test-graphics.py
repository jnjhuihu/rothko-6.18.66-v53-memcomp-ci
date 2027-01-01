# SPDX-License-Identifier: GPL-2.0-only
"""Verify the four role registrations independently of a live service or phone."""
from pathlib import Path
import os,sys,tempfile,subprocess as sp
p=Path(sys.argv[1])/'drivers/misc/xiaomi_nodes'
s=(p/'mi_services.h').read_text()
assert all(('MI_SERVICE("'+name+'"') in s for name in ['composer_pid','gallocator_pid','arm_mali_pid'])
assert 'kobject_create_and_add("mi_mempool", kernel_kobj)' in s
assert 'MI_POOL_ALLOC, current' in (p/'mi_mempool.c').read_text()
assert '__ATTR(pids, 0600' in s and '.mode = 0600' in s
c=r"""
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <errno.h>
struct pid {int nr,refs,live;};
struct task_struct {struct pid *group;};
enum mi6_role { MI_GALLOC, MI_COMPOSER, MI_MALI, MI_POOL_ALLOC, MI_ROLE_COUNT };
static struct pid first={8,0,1},second={8,0,1},*live=&first;
static int auth,regs;
#define DEFINE_SPINLOCK(x) int x
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define spin_lock_irqsave(l,f) ((f)=1)
#define spin_unlock_irqrestore(l,f) assert(f)
#define uid_eq(x,y) ((x)==(y))
#define current_euid() (auth)
#define GLOBAL_ROOT_UID 0
#define task_tgid(t) ((t)->group)
#define mi6_count(id) (regs++)
#define pid_has_task(p,t) ((p)->live)
static struct pid *find_get_pid(int n){
 if(live->nr!=n)return NULL; live->refs++;return live;
}
static void put_pid(struct pid *p){if(p){assert(p->refs);p->refs--;}}
static int pid_vnr(struct pid *p){return p?p->nr:0;}
"""
c+=s[s.index('struct mi6_identity {'):s.index('#ifdef CONFIG_ROTHKO_MI_BINDER_PRIO')]
c+=r"""
int main(void){
 struct task_struct a={&first},b={&second};
 for(int i=0;i<4096;i++){
  int slot=i%MI_ROLE_COUNT;
  live=&first;first.live=1;auth=10000;
  assert(mi6_id_set(&mi_ids[slot],8)==-EPERM);
  auth=0;
  assert(mi6_id_set(&mi_ids[slot],-1)==-EINVAL);
  assert(mi6_id_set(&mi_ids[slot],222)==-ESRCH);
  assert(!mi6_id_set(&mi_ids[slot],8));
  assert(mi6_registered(slot,&a)&&!mi6_registered(slot,&b));
  assert(!mi6_registered((slot+1)%4,&a));
  assert(mi6_id_get(&mi_ids[slot])==8);
  first.live=0;live=&second;
  assert(!mi6_id_get(&mi_ids[slot])&&!mi6_registered(slot,&b));
  assert(!mi6_id_set(&mi_ids[slot],8));
  assert(!first.refs&&second.refs==1&&mi6_registered(slot,&b));
  assert(!mi6_id_set(&mi_ids[slot],0));
  assert(!mi6_registered(slot,&b)&&!second.refs);
 }
 assert(regs==8192);
 puts("PASS 4096 graphics registration cycles, permission, missing task, exit, PID reuse, replacement and clear");
}
"""
with tempfile.TemporaryDirectory() as d:
 f=Path(d)/'identity.c';exe=f.with_suffix('.exe' if os.name=='nt' else '.out')
 f.write_bytes(c.encode())
 sp.run([os.environ.get('CC','cc'),'-std=gnu11','-O2',str(f),'-o',str(exe)],check=True)
 sp.run([str(exe)],check=True)
