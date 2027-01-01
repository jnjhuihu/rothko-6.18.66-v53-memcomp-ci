# SPDX-License-Identifier: GPL-2.0-only
"""Run N12 panel state transitions against a mock DSI command queue."""
from pathlib import Path
import os,sys,tempfile,subprocess as sp
s=(Path(sys.argv[1])/'drivers/gpu/drm/mediatek/mt6989/n12/panel-n12-42-02-0a-dsc-cmd.c').read_text(encoding='utf-8')
def function(name):
    i=s.index(name+'(')
    i=s.rindex('\n',0,i)+1
    return s[i:s.index('\n}',i)+2]+'\n'
a=function('n12_42_unprepare')
assert 'if (ctx->peak_hdr)\n\t\tctx->gir_status = 1;' in a
code=r'''
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <errno.h>
#include <stdint.h>
typedef uint8_t u8;
typedef void (*dcs_write_gce)(void*,void*,const void*,size_t);
struct n12_42 {bool enabled,peak_hdr,gir_status,doze_active,lhbm_active,doze_backlight_blocked,variant_36;unsigned int doze_brightness,last_backlight;};
struct drm_panel {struct n12_42 *ctx;};
struct mtk_dsi {struct drm_panel *panel;};
#define n12_42_from_panel(p) ((p)->ctx)
#define N12_DOZE_NORMAL 0
#define n12_36_lhbm_is_interval2(x) 0
static int commands[64],count;
static void emit(void *d,void *h,const void *buf,size_t n){
 const u8 *b=buf;assert(n>=2&&count<64);commands[count++]=b[0]*256+b[1];
}
static void n12_doze_write_dbv(struct n12_42 *p,void *d,dcs_write_gce cb,void *h){
 assert(!p->peak_hdr&&p->doze_active&&p->doze_backlight_blocked);
 u8 b[]={0x51,0x23};cb(d,h,b,2);
}
'''+function('n12_set_peak_hdr')+function('n12_42_set_backlight')+function('n12_doze_enable')+r'''
int main(void){
 for(int i=0;i<16384;i++){
  struct n12_42 p={.enabled=1,.gir_status=1,.lhbm_active=i&1,.doze_brightness=(i>>1)&1};
  struct drm_panel panel={&p};struct mtk_dsi dsi={&panel};count=0;
  assert(!n12_42_set_backlight(&dsi,emit,NULL,i));
  assert(p.peak_hdr==(i>=15604)&&p.gir_status!=p.peak_hdr);
  if(p.peak_hdr)assert(commands[0]==0x5f01);
  assert(!n12_42_set_backlight(&dsi,emit,NULL,0));bool was=p.peak_hdr;int start=count;
  assert(n12_doze_enable(&panel,&dsi,NULL,NULL)==-EINVAL&&start==count);
  assert(!n12_doze_enable(&panel,&dsi,emit,NULL));
  assert(!p.peak_hdr && p.gir_status && p.doze_active && p.doze_backlight_blocked);
  int next=start+3*p.lhbm_active;
  if(was)assert(commands[next++]==0x5f00);
  if(p.doze_brightness)assert(commands[next++]==0x5123);
  assert(count==next);assert(!n12_42_set_backlight(&dsi,emit,NULL,16383)&&count==next);
 }
 puts("PASS N12 16384 brightness levels, HDR exit before AOD, no extra commands, backlight gate");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    f=Path(tmp)/'panel.c';f.write_bytes(code.encode())
    exe=f.with_suffix('.exe' if os.name=='nt' else '.out')
    sp.run([os.environ.get('CC','cc'),'-std=gnu11','-O2','-UNDEBUG',str(f),'-o',str(exe)],check=True)
    sp.run([str(exe)],check=True)
