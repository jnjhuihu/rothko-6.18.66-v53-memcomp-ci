# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the actual WOA-based FT3683 IRQ, packet and FOD functions with simulated I/O.
Run with python3 test-ft3683.py /path/to/common. Requires a C compiler in CC or cc.
This does not exercise hardware, scheduling, authentication or the kernel SPI stack.
"""
import re
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile
root=Path(sys.argv[1])
ft=root/'drivers/input/touchscreen/rothko/ft3683'
src=(ft/'ft3683.c').read_text(encoding='utf-8')
h=(ft/'xiaomi_touch_common.h').read_text(encoding='utf-8')
def section(s,a,b):
    i=s.index(a)
    return s[i:s.index(b,i+len(a))]
def function(s,a):
    return section(s,a,'\n}')+'\n}\n'
assert src.count('rothko_touch_boost_irq_enter();')==1 and src.count('rothko_touch_boost_game_mode(')==3
defs='\n'.join(l for l in src.splitlines() if re.match(
    r'^#define (FT3683_(POINTS|REPORT_LEN)|FT_REG_FOD(_DATA)?|FT_GESTURE_FOD|FT_FOD_(KEY|DATA_LEN|ID_INVALID|OVERLAP_AREA|ENABLE_BIT))\s',l))
modes=section(h,'#define XIAOMI_TOUCH_MODE_GAME_MODE','/* OS2 xiaomi_touch_common.ko')
req=section(h,'struct xiaomi_touch_request {','/* OS2 xiaomi_touch_common.ko GET_TOUCH_INFO')
preamble=r'''
#undef NDEBUG
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <assert.h>
#include <errno.h>
#ifndef ENOMSG
#define ENOMSG 42
#endif
#ifndef EPROTO
#define EPROTO 71
#endif
typedef uint8_t __u8,u8;
typedef uint16_t __u16;
typedef uint32_t u32;
typedef int32_t __s32,s32;
typedef uint64_t u64;
#define IS_ENABLED(n) (n)
#define CONFIG_ROTHKO_TOUCH_BOOST 1
static int game_sent=-1,irq_hooks;
static void rothko_touch_boost_game_mode(bool on){game_sent=on;}
static void rothko_touch_boost_irq_enter(void){irq_hooks++;}
#define BIT(n) (1UL << (n))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define max(a,b) ((a)>(b)?(a):(b))
#define min(a,b) ((a)<(b)?(a):(b))
#define clamp(a,b,c) max((b),min((a),(c)))
#define NSEC_PER_MSEC 1000000ULL
#define is_power_of_2(x) ((x)!=0 && !((x)&((x)-1)))
#define dev_info_once(...) ((void)0)
#define dev_dbg(...) ((void)0)
#define dev_warn_ratelimited(...) ((void)0)
#define MT_TOOL_FINGER 0
#define MAX_RT_PRIO 100
#define SCHED_FIFO 1
#define current ((void*)0)
#define IRQ_HANDLED 1
typedef int irqreturn_t;
struct sched_param {int sched_priority;};
struct input_dev {int id,keys,syncs,up,down,frames;unsigned int abs[10][7];bool pressed;};
struct spi { int dev; };
enum {ABS_MT_POSITION_X,ABS_MT_POSITION_Y,ABS_MT_PRESSURE,ABS_MT_TOUCH_MAJOR,ABS_MT_TOUCH_MINOR,ABS_MT_WIDTH_MAJOR,ABS_MT_WIDTH_MINOR};
struct ft3683 {
  struct input_dev *input; struct spi *spi;
  unsigned long active_contacts; bool irq_rt_set,edge_start_filter,edge_tracking,raw_enabled;
  bool fod_enabled,fod_pressed,fod_area_active,fod_gesture_slot_active,fod_check_pending;
  bool suspended,gesture_armed,pm_suspended,tui_active,gesture_irq_pending;
  u32 factor,coords[4],edge_x,edge_y,fod_area_presses; u64 edge_ns;
  u8 max_points,fod_overlap,fod_id,nonui_mode;
  int lock,game_modes[9];
};
static int fingers,wakes,gestures,awake,irq_sets,reads,err,regerr,fod_calls,hal_fod;
static u64 now;
static u8 pkt[FT3683_REPORT_LEN],regbuf[FT_FOD_DATA_LEN];
static bool test_and_set_bit(int id,unsigned long *v) {bool r=*v&BIT(id); *v|=BIT(id);return r;}
static u64 ktime_get_ns(void){return now;}
static void input_mt_slot(struct input_dev *d,int id){assert(id>=0&&id<10);d->id=id;}
static void input_mt_report_slot_state(struct input_dev *d,int type,bool active){assert(type==MT_TOOL_FINGER);}
static void input_mt_sync_frame(struct input_dev *d){d->frames++;}
static void input_report_abs(struct input_dev*d,int k,u32 val){d->abs[d->id][k]=val;}
static void input_report_key(struct input_dev*d,int k,int val){
  assert(k==FT_FOD_KEY && val!=d->pressed);d->pressed=val;d->keys++;if(val)d->down++;else d->up++;
}
static void input_sync(struct input_dev *d){d->syncs++;}
static void xiaomi_touch_report_finger_status(int*d,int n){fingers=n;}
static void xiaomi_touch_report_fod(int*d,bool val){assert(hal_fod!=val);hal_fod=val;fod_calls++;}
static int ft3683_rmw_reg(struct ft3683*t,int k,int v,bool on){assert(k==FT_REG_FOD);return 0;}
static int ft3683_read(struct ft3683*t,u8 reg,u8 *b,size_t n) {
  assert(t->lock==1);reads++;
  if(reg==1){assert(n==sizeof(pkt));memcpy(b,pkt,n);return err;}
  assert(reg==FT_REG_FOD_DATA&&n==sizeof(regbuf));memcpy(b,regbuf,n);return regerr;
}
static void ft3683_ensure_point_mode(struct ft3683*t){}
static void ft3683_handle_gesture_locked(struct ft3683*t){assert(t->lock&&awake);gestures++;}
static void mutex_lock(int*l){assert(!*l);*l=1;}
static void mutex_unlock(int*l){assert(*l);*l=0;}
static void pm_stay_awake(int*d){awake++;}
static void pm_relax(int*d){awake--;}
static void pm_wakeup_event(int*d,int a){wakes++;}
static int sched_setscheduler_nocheck(void*p,int mode,struct sched_param*sp){irq_sets++;return 0;}
'''
actual=section(src,'static bool ft3683_slot_empty(', 'static void ft3683_handle_gesture_locked(')
actual+=function(src,'static irqreturn_t ft3683_irq(')
# Only the unchanged game mode branches of the set_mode switch are needed here.
actual+=section(src,'static int ft3683_set_mode(', '\tcase XIAOMI_TOUCH_MODE_ACTIVE_MODE:')
actual+=' default: return -EINVAL;\n }\n}\n'
tests=r'''
static struct input_dev in;
static struct spi spi;
static struct ft3683 t={.input=&in,.spi=&spi,.max_points=10,.fod_id=FT_FOD_ID_INVALID,.edge_start_filter=true};
static void point(int index,int event,int id,u32 x,u32 y) {
  int type=pkt[1]>>4;
  u8 *p=pkt+(type?4:2)+(type==2?8:6)*index;
  p[0]=(event<<6)|(x>>8);p[1]=x&255;p[2]=(id<<4)|(y>>8);p[3]=y&255;
}
static void frame(int type,int count){memset(pkt,0,sizeof(pkt));pkt[1]=(type<<4)|count;}
static void irq(void){now+=1000000ULL;int prev=irq_hooks;assert(ft3683_irq(1,&t)==IRQ_HANDLED);assert(irq_hooks==prev+1);assert(!t.lock&&!awake);}
static void mode(int v,int result){
  struct xiaomi_touch_request req={.mode=XIAOMI_TOUCH_MODE_GAME_MODE,.values={v}};
  int prev=game_sent;assert(ft3683_set_mode(&t,&req)==result);assert(game_sent==(result?prev:v));
}
int main(void) {
  assert(sizeof(struct xiaomi_touch_request)==520);
  mode(1,0);mode(-1,-EINVAL);mode(2,-EINVAL);assert(t.game_modes[0]==1);mode(0,0);
  for(int i=0;i<4096;i++){
    int type=(int[]){0,2,8}[i%3];
    int id=i%10,id2=(id+1)%10,x=100+(i*47)%1000,y=200+(i*91)%2100;
    t.factor=(i&1)?1:100;t.coords[2]=1220*t.factor-1;t.coords[3]=2712*t.factor-1;
    frame(type,1);point(0,0,id,x,y);irq();assert(fingers==1&&t.active_contacts==BIT(id));
    assert(in.abs[id][0]==x*t.factor&&in.abs[id][1]==y*t.factor);
    frame(type,2);point(0,2,id,x+1,y+2);point(1,0,id2,500,600);irq();
    assert(t.active_contacts==(BIT(id)|BIT(id2))&&fingers==2);
    frame(type,1);point(0,1,id,x,y);irq();assert(!t.active_contacts&&!fingers);
    t.fod_enabled=true;
    frame(type,1);point(0,0,id,610,2444);irq();
    assert(t.fod_pressed&&t.fod_area_active&&in.pressed&&hal_fod&&t.fod_id==id);
    assert(in.abs[id][ABS_MT_WIDTH_MAJOR]==100);
    point(0,2,id,624,2444);irq();assert(t.fod_pressed);
    if(i%3==0){frame(type,0);}
    else if(i%3==1){point(0,2,id,740,2444);}
    else{point(0,0,id2,610,2444);}
    irq();assert(!t.fod_pressed&&!t.fod_area_active&&!in.pressed&&!hal_fod);
    frame(type,0);irq();
    t.fod_enabled=false;
  }
  assert(t.fod_area_presses==4096&&in.up==4096&&in.down==4096&&fod_calls==8192);
  t.factor=1;t.coords[2]=1219;t.coords[3]=2711;
  for(int game=0;game<=1;game++){
    mode(game,0);frame(8,1);point(0,0,1,14,500);irq();
    point(0,2,1,14,503);irq();assert(in.abs[1][1]==(game?503:500));
    now+=32000000;irq();assert(in.abs[1][1]==503);
    frame(8,0);irq();
  }
  mode(0,0);
  t.fod_enabled=true;frame(8,1);point(0,0,1,640,900);irq();point(0,2,1,610,2444);irq();
  assert(!t.fod_pressed);frame(8,0);irq();
  regbuf[0]=4;regbuf[1]=FT_GESTURE_FOD;regbuf[8]=0;
  frame(8,1);point(0,0,4,900,1200);irq();assert(t.fod_pressed&&t.fod_id==4);
  regerr=-1;irq();assert(t.fod_pressed);regerr=0;
  regbuf[8]=1;frame(8,0);irq();assert(!t.fod_pressed&&in.down==in.up);
  int n=in.frames;frame(2,2);point(0,0,1,100,100);point(1,2,1,200,200);irq();
  assert(in.frames==n);point(1,0,11,200,200);irq();assert(in.frames==n);
  frame(8,11);irq();assert(in.frames==n);err=-1;irq();assert(in.frames==n);err=0;
  int rd=reads;t.tui_active=true;irq();assert(reads==rd);t.tui_active=false;
  t.gesture_armed=t.pm_suspended=true;irq();assert(reads==rd&&wakes==1&&t.gesture_irq_pending);
  t.pm_suspended=false;irq();assert(gestures==1&&reads==rd);t.gesture_armed=false;
  assert(irq_sets==1&&!t.lock&&hal_fod==0);
  puts("PASS FT3683: 4096 multi-touch cycles and 4096 FOD contact cycles, 3 packet types, IRQ, game mode, edge filter, register events, invalid input and wake routing");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/'touch.c'
    binary=path.with_suffix('.exe' if os.name=='nt' else '.out')
    path.write_text('\n'.join((defs,modes,preamble,req,actual,tests)),encoding='utf-8')
    sp.run([os.environ.get('CC','cc'),'-std=gnu11','-O2','-UNDEBUG',str(path),'-o',str(binary)],check=True)
    sp.run([str(binary)],check=True)
