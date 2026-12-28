# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""fuzz.py SEED SECONDS FILE.264...: damaged streams and a chip that fails now and
then.  Start it with fuzz.sh, which adds the address sanitizer."""
import sys,random,os,time
from streams import *; import ours
from collections import Counter
class Wild(Vsp):
    rnd=None; dead=0; rate=0
    def complete(s):
        s.go+=1; R=s.rnd
        assert all(ours.BASE<=(s.r[a]<<3)<ours.BASE+ours.SIZE for a in [0x1800,0x1804,0x1808,0x180c or 0]+list(range(0x1880,0x1a00,4)) if a!=0x1a00),'address'
        w,h=s.r[0x1024]&255,s.r[0x1024]>>8; first=s.r[0x1044]>>16&0x1fff; l=min(w*h-1,first+R.randrange(w*h)) if R.random()<.5 else w*h-1
        s.last=(l%w,l//w); s.r['raw']=0
        x=R.random()
        if s.dead or x<s.rate: return -1 if R.random()<.5 else 1
        if x<3*s.rate: s.r['raw']=R.choice([0x10,0x20,0x80000000,0x40000000]); return 2
        return 2
def damage(us,R):
    out=[]
    for u in us:
        x=R.random()
        if x<.06: continue
        u=bytearray(u)
        if x<.14: u=u[:R.randrange(1,len(u)+1)]
        elif x<.36:
            for _ in range(R.randrange(1,5)): u[min(len(u)-1,int(R.expovariate(1/8)))]^=1<<R.randrange(8)
        elif x<.40: out.append(bytes(u))
        elif x<.44 and out: out.insert(R.randrange(len(out)),bytes(u)); continue
        out.append(bytes(u))
    return out
if __name__=='__main__':
    bad=[]; sys.unraisablehook=lambda a: bad.append((seed,repr(a.exc_value)))
    files=sys.argv[3:]; all_=[[u for u in units(open(f,'rb').read())][:120] for f in files]
    end=time.time()+float(sys.argv[2]); seed=int(sys.argv[1]); C=Counter(); n=0
    while time.time()<end:
        R=random.Random(seed); us=damage(R.choice(all_)+(R.choice(all_) if R.random()<.3 else []),R)
        o=ours.Open(Wild); o.vsp.rnd=R; o.vsp.go=0; o.vsp.rate=R.choice([0,0,.02,.3]); print(seed,file=open('/tmp/fuzz.seed','w'))
        last=-1; seen=set()
        for i,u in enumerate(us):
            if R.random()<.01: o.l.shimForget(o.h)
            if R.random()<.004: o.vsp.dead^=1
            C[o.unit(u,t=i)]+=1; o.vsp.log.clear()
        o.drain(); nums=[x[1] for x in o.shown]; assert len(set(nums))==len(nums),(seed,'twice')
        assert o.l.shimAllocated(o.h)<400; assert not o.on
        C['shown']+=len(nums); o.l.shimClose(o.h); seed+=1; n+=1
    print('BAD' if bad else 'ok',bad[:3],n,'streams',dict(C))
