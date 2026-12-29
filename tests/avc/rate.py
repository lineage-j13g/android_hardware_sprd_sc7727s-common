#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""rate.py: does the rate control keep to the bitrate?  Pictures are only
numbers here: bits = how complicated / Qstep, with noise and changes of scene."""
import ctypes as C, random, sys
import ours
ours.build(); l=C.CDLL(ours.SO); l.rateOpen.restype=C.c_void_p
step=lambda q:.625*2**(q/6)
def sim(rate,fps,mbs,seconds,scene,gop=30,jitter=0,seed=1,change=None,power=1.0):
    rnd=random.Random(seed); r=C.c_void_p(l.rateOpen(rate,fps<<16,mbs)); t=0.0; total=0; qs=[]; worst=0; sec=[0]*(seconds+1); n=0
    want=0
    while t<seconds:
        now=rate if not change or t<seconds/2 else change
        if change and t>=seconds/2 and n>=0: l.rateSet(r,change)
        key=n%gop==0; q=l.rateChoose(r,int(key),C.c_uint64(int(t*1e6)))
        hard=scene(t)*mbs*(6 if key else 1)*rnd.uniform(.8,1.25)
        bits=max(int(hard*20/step(q)**power),mbs//4); l.rateDone(r,C.c_size_t(bits)); total+=bits; sec[int(t)]+=bits; qs.append(q)
        d=1/fps*(rnd.uniform(1-jitter,1+jitter)); want+=now*d; t+=d; n+=1
    jumps=max(abs(a-b) for i,(a,b) in enumerate(zip(qs,qs[1:])) if i%gop and (i+1)%gop) if gop>1 else 0
    return total/want,min(qs),max(qs),jumps,max(sec[1:seconds])/rate
calm=lambda t:12; busy=lambda t:40; mixed=lambda t:(10,50,15,25)[int(t/3)%4]
bad=0
for name,a,kw,lo,hi in(('calm',(1500000,30,920,20,calm),{},.9,1.1),('busy',(1500000,30,920,20,busy),{},.9,1.1),('changing',(2000000,30,920,24,mixed),{},.85,1.15),
    ('720p',(6000000,30,3600,20,mixed),{},.85,1.15),('uneven times',(1500000,30,920,20,mixed),{'jitter':.5},.85,1.15),('15 per second',(400000,15,300,20,mixed),{},.85,1.15),
    ('bitrate halved',(2000000,30,920,20,busy),{'change':1000000},.85,1.15),('only key pictures',(4000000,30,920,20,calm),{'gop':1},.85,1.15),('steeper',(1500000,30,920,20,mixed),{'power':1.3},.85,1.15),
    ('nothing moves',(1500000,30,920,10,lambda t:.05),{},0,1.05),('far too much',(100000,30,920,10,busy),{},.9,99)):
    x=sim(*a,**kw); ok=lo<=x[0]<=hi and x[3]<=6; bad+=not ok
    print('PASS' if ok else 'FAIL',f'{name}: {x[0]*100:.0f} % of the bitrate, QP {x[1]} to {x[2]}, steps up to {x[3]}, worst second {x[4]*100:.0f} %')
sys.exit(bad>0)
