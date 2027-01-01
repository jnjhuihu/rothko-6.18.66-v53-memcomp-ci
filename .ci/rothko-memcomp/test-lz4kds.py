from pathlib import Path
import os,subprocess as sp,sys,tempfile
base=Path(sys.argv[1]); src=base/'crypto/lz4kd'
hdr=base/'include/linux'
inc=r'''
#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>
#include <errno.h>
#define likely(x) (x)
#define unlikely(x) (x)
#define MODULE_LICENSE(x)
#define MODULE_DESCRIPTION(x)
#define EXPORT_SYMBOL(x)
#define EXPORT_SYMBOL_GPL(x)
'''
s=(base/'mm/memcomp/sddc.h').read_text()
s=s[s.index('#define SDDC_BASE'):s.index('#ifdef CONFIG_SYSFS')].replace('unsigned long','uintptr_t').replace('#define SDDC_TAG 3UL','#define SDDC_TAG ((uintptr_t)3)')
a=(src/'lz4kd_crypto.c').read_text()
a=a[a.index('static int lz4kd_scompress'):a.index('\n}',a.index('static int lz4kd_sdecompress'))+2]
main=r'''
#include "lz4kd.h"
typedef uint32_t u32;typedef uint16_t u16;typedef uint8_t u8;
typedef int refcount_t,local_lock_t;
typedef uint64_t atomic64_t;
struct crypto_scomp {int dummy;};
#define PAGE_SIZE 4096
#define __aligned(n) __attribute__((aligned(n)))
#define DEFINE_SPINLOCK(x) int x
#define DEFINE_MUTEX(x) int x
#define ATOMIC64_INIT(n) (n)
#define atomic64_inc(p) (++*(p))
#define atomic64_add(n,p) (*(p)+=(n))
#define DEFINE_PER_CPU(t,n) t n
#define INIT_LOCAL_LOCK(l) 0
#define local_lock(p) ((void)0)
#define local_unlock(p) ((void)0)
#define this_cpu_ptr(p) (p)
#define spin_lock_irqsave(p,f) ((void)0)
#define spin_unlock_irqrestore(p,f) ((void)0)
static bool busy,allocation_fail;
#define mutex_trylock(p) (!busy)
#define mutex_unlock(p) ((void)0)
#define refcount_set(p,n) (*(p)=(n))
#define refcount_inc(p) (++*(p))
#define refcount_dec_and_test(p) (--*(p)==0)
#define zs_free(p,h) dealloc((void*)h)
#define zs_obj_read_begin(p,h,c) ((void*)h)
#define zs_obj_read_end(p,h,s) ((void)0)
#define zs_obj_write(p,h,s,n) memcpy((void*)h,s,n)
#define memcomp_zs_malloc(p,n,h,t) alloc_obj(n,h)
#define kmalloc(n,f) (allocation_fail?NULL:alloc(n))
#define kfree(x) dealloc(x)
static int live;
static void *alloc(size_t n){void *p=calloc(1,n);assert(p);live++;return p;}
static int alloc_obj(size_t n,uintptr_t *h){*h=(uintptr_t)alloc(n);return 0;}
static void dealloc(void *p){assert(p && live>0);free(p);live--;}
static char *memcomp_compressor="lz4kds";
/* Deterministic stand-in for the kernel hash table; hash quality is not tested. */
static u32 xxh32(const u8*p,size_t n,u32 x){while(n--)x=x*33+*p++;return x;}
''' + a +'\n'+s+r'''
static u32 state=21976;
static u32 next32(void){state^=state<<13;state^=state>>17;state^=state<<5;return state;}
int main(void){
 u8 raw[4096],other[4096],out[8192],dst[8192],decoded[4096],orig[8192];
 u16 ctx[16384]={0};int count=0,skip=0,fallback=0,newbases=0,failhits=0;
 assert(lz4kd_encode_state_bytes_min()<=sizeof(ctx));
 for(int k=0;k<4096;k++){
  unsigned n=sizeof(out),d=4096;
  int rng=(k%8==0)?4096:400+next32()%3000;
  for(unsigned i=0;i<4096;i++) raw[i]=(i<rng)?(u8)next32():raw[i%64];
  int ret=lz4kd_scompress(NULL,raw,4096,out,&n,ctx);
  if(ret){assert(ret==-ENOSPC);skip++;continue;}
  assert(n<4096 && n!=9 && !lz4kd_sdecompress(NULL,out,n,decoded,&d,ctx));
  assert(d==4096 && !memcmp(raw,decoded,4096)); count++;
  if(n<256)continue;
  uintptr_t base=0,alias=0,delta=0;
  assert(!alloc_obj(n,&base));memcpy((void*)base,out,n);
  sddc_try_pack(&base,out,n);assert((base&3)==1);
  assert(!alloc_obj(n,&alias));memcpy((void*)alias,out,n);
  sddc_try_pack(&alias,out,n);assert(alias==base);
  assert(!sddc_unpack(alias,n,dst)&&!memcmp(out,dst,n));
  memcpy(other,raw,4096);other[100+k%200]^=1;
  unsigned m=sizeof(orig);
  assert(!lz4kd_scompress(NULL,other,4096,orig,&m,ctx));
  assert(!alloc_obj(m,&delta));memcpy((void*)delta,orig,m);uintptr_t plain=delta;
  busy=true;sddc_try_pack(&delta,orig,m);assert(delta==plain);busy=false;
  bool vacant=(xxh32(orig,16,0)%SDDC_SLOTS)!=(xxh32(out,16,0)%SDDC_SLOTS);
  allocation_fail=true;sddc_try_pack(&delta,orig,m);allocation_fail=false;
  if(vacant){
   assert((delta&3)==SDDC_BASE && delta!=base);
   assert(!sddc_unpack(delta,m,dst)&&!memcmp(dst,orig,m));
   d=4096;assert(!lz4kd_sdecompress(NULL,dst,m,decoded,&d,ctx)&&!memcmp(decoded,other,4096));
   sddc_put(delta);sddc_put(base);sddc_put(alias);assert(!live);newbases++;continue;
  }
  assert(delta==plain&&!memcmp((void*)delta,orig,m));failhits++;
  sddc_try_pack(&delta,orig,m);bool packed=(delta&3)!=0;
  sddc_put(base);sddc_put(alias);
  if(packed){
   assert((delta&3)==3 && !sddc_unpack(delta,m,dst)&&!memcmp(dst,orig,m));
   d=4096;assert(!lz4kd_sdecompress(NULL,dst,m,decoded,&d,ctx)&&!memcmp(decoded,other,4096));
   sddc_put(delta);
  }else {assert(!memcmp((void*)delta,orig,m));dealloc((void*)delta);fallback++;}
  assert(!live);
 }
 fprintf(stderr,"stats %d %d %llu %llu %d %llu %d\n",count,skip,(unsigned long long)sddc_aliases,(unsigned long long)sddc_deltas,fallback,(unsigned long long)sddc_errors,live);
 assert(newbases+failhits==count && failhits>3000);assert(count>3000 && sddc_aliases>3000 && sddc_deltas>1000 && !sddc_errors && !live);
 printf("PASS LZ4KDS 4096 pages: compressed=%d raw_fallback=%d aliases=%llu deltas=%llu no_delta=%d new_bases=%d data_errors=%llu live=%d\n",count,skip,(unsigned long long)sddc_aliases,(unsigned long long)sddc_deltas,fallback,newbases,(unsigned long long)sddc_errors,live);
}
'''
with tempfile.TemporaryDirectory() as d:
 d=Path(d)
 # Keep kernel stddef.h, limits.h and string.h out of the host header search.
 (d/'lz4kd.h').write_bytes((hdr/'lz4kd.h').read_bytes())
 (d/'abi.h').write_text(inc)
 (d/'check.c').write_text(main)
 parts=[src/('lz4kd_'+k+'.c') for k in ('encode','decode','encode_delta','decode_delta')]
 exe=d/('check.exe' if os.name=='nt' else 'check')
 sp.run([os.environ.get('CC','cc'),'-std=gnu11','-O2','-UNDEBUG','-include',str(d/'abi.h'),'-iquote',str(d),*[str(f) for f in parts],str(d/'check.c'),'-o',str(exe)],check=True)
 sp.run([str(exe)],check=True)


