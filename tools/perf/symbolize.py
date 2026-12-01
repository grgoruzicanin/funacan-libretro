# SPDX-License-Identifier: GPL-3.0-or-later
import subprocess,struct,sys,bisect,collections
so,samp=sys.argv[1],sys.argv[2]
out=subprocess.check_output(['nm','-C','--defined-only','-n',so],text=True,errors='replace')
syms=[]
for line in out.splitlines():
    p=line.split(' ',2)
    if len(p)<3: continue
    try: a=int(p[0],16)
    except: continue
    t=p[1]; name=p[2]
    if t.lower() not in ('t','w','v'): continue
    syms.append((a,name))
addrs=[a for a,_ in syms]
data=open(samp,'rb').read()
base=struct.unpack_from('<Q',data,0)[0]
n=(len(data)-8)//8
cnt=collections.Counter(); unm=0
for i in range(n):
    rip=struct.unpack_from('<Q',data,8+i*8)[0]
    off=rip-base
    j=bisect.bisect_right(addrs,off)-1
    if j<0: unm+=1; continue
    # require within 64KB of symbol start (avoid attributing huge gaps)
    if off-addrs[j] > 0x40000: unm+=1; continue
    cnt[syms[j][1]]+=1
print('samples',n,'unmapped',unm)
for name,c in cnt.most_common(40):
    print(f'{100.0*c/n:6.2f}% {c:6d} {name}')
