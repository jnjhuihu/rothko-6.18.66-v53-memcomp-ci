# SPDX-License-Identifier: GPL-2.0-only
"""Verified local overlay or patch installation and reversal for WOA KG6."""
from pathlib import Path
import hashlib,os,sys,shutil,subprocess
d=Path(__file__).resolve().parent
if len(sys.argv)!=3 or sys.argv[1] not in ('overlay','patch','check','revert','verify'):
    sys.exit('usage: manage.py {overlay|patch|check|revert|verify} /path/to/common')
mode=sys.argv[1]
r=Path(sys.argv[2]).resolve(strict=True)
def read(name):
    return {s[66:]:s[:64] for s in (d/name).read_text(encoding='utf-8').splitlines()}
def verify(root,hashes):
    for name,digest in hashes.items():
        f=root/name
        if not f.is_file() or f.is_symlink() or hashlib.sha256(f.read_bytes()).hexdigest()!=digest:
            sys.exit('Missing or changed file: '+name)
verify(d,read('manifest.sha256'))
old,new=read('platform-base.sha256'),read('platform.sha256')
changed=read('modified.sha256')
created=(d/'added.txt').read_text().splitlines()
patch=b''.join(p.read_bytes() for p in sorted((d/'patches').glob('*.patch')))
def original():
    verify(r,old)
    for name in created:
        if (r/name).exists() or (r/name).is_symlink():
            sys.exit('Already present: '+name)
def apply(*flags):
    env=dict(os.environ,GIT_CEILING_DIRECTORIES=str(r.parent))
    subprocess.run(['git','-C',str(r),'apply',*flags,'-'],input=patch,check=True,env=env)
if mode=='revert':
    verify(r,new)
    apply('-R','--check')
    apply('-R')
    original()
elif mode=='verify':
    verify(r,new)
else:
    original()
    apply('--check')
    if mode=='patch':
        apply()
    if mode=='overlay':
        verify(d/'overlay',changed)
        for name in sorted(changed):
            target=r/name
            target.parent.mkdir(parents=True,exist_ok=True)
            shutil.copyfile(d/'overlay'/name,target)
    if mode!='check':
        verify(r,new)
print('CLANNAD KG6 '+mode+' OK')
