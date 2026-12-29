#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""enccompare.py: what the closed and the open encoder tell the chip, picture by
picture, and their headers.  The folder $CLOSED holds the closed library."""
import sys
import ours
from enctheirs import *; from encours import OpenEnc
ADDRESSES=(0x1800,0x1804,0x1820,0x1824,0x1880,0x1900,0x180c,0x1060)
def bits(log):
    v=0; n=0
    for a in log:
        if a[0]=='bits': v=v<<a[1]|a[2]; n+=a[1]
    return n,v
def state(regs,log):
    """registers at the start, the pictures by who they were before"""
    d={}
    for a in log:
        if a[0]=='go': break
        if isinstance(a[0],int): regs[a[0]]=a[1]
    d={hex(k):v for k,v in regs.items() if k not in ADDRESSES and k!=0x8000}
    d['bits']=bits(log); d['uv']=(regs[0x1804]-regs[0x1800],regs[0x1824]-regs[0x1820])
    return d,regs[0x1800],regs[0x1880]
def pair(w,h,n,gop=10,qp=None,rate=1500000):
    c=ClosedEnc(); c.start(w,h,0,rate=rate,gop=gop-1); o=OpenEnc(); assert o.start(w,h)==0
    a=b''.join(bytes.fromhex(f'{v:0{k//4}x}') for k,v in(bits(c.header(1)[1]),bits(c.header(0)[1]))).replace(b'\xff\xff\xff\xff',b'\0\0\0\1')
    bad=[] if a==o.data(1) else [('headers',a.hex(),o.data(1).hex())]
    ra,rb={},{}; flow=set(); lasta=lastb=None
    for i in range(n):
        c.vsp.picbits=o.vsp.picbits=8000+(i*7919%30000)
        r,la,out=c.picture(); assert r==0
        x,ca,fa=state(ra,la); q=ra[0x103c]>>25&63; key=not ra[0x103c]&7
        r,lb=o.picture(key,q,(w+15)&~15); y,cb,fb=state(rb,lb)
        if r: bad.append((i,'result',r)); continue
        k=[(z,hex(x.get(z) if isinstance(x.get(z),int) else 0),hex(y.get(z) if isinstance(y.get(z),int) else 0)) if z!='bits' else (z,x[z],y[z]) for z in sorted(set(x)|set(y)) if x.get(z)!=y.get(z)]
        if not key and((fa==lasta)!=(fb==lastb) or fb!=lastb): k.append('reference')
        if k: bad.append((i,q,k))
        fl=lambda l:[e for e in l if e[0] in('go','reset',0x8008,0x1028,0x1030,0x1004,0x1008,0x14)]
        flow.add((str([e[0] if e[0]=='go' else e for e in fl(la)])==str([e[0] if e[0]=='go' else e for e in fl(lb)]),str(fl(la)),str(fl(lb))) if not flow else next(iter(flow)))
        lasta,lastb=ca,cb
    same,x,y=next(iter(flow))
    if not same: bad.append(('order',x,y))
    return bad,c.freq,o.level,c.vsp.problems+o.vsp.problems
if __name__=='__main__':
    ours.build(); total=0
    for w,h,n,g,rate in((176,144,40,10,100000),(320,240,40,30,400000),(648,362,60,30,1500000),(640,480,30,15,300000),(1280,720,60,30,6000000),(720,1280,20,30,900000),(1920,1080,4,30,9000000)):
        bad,fa,fb,p=pair(w,h,n,g,rate=rate); total+=len(bad)
        print('PASS' if not bad and not p and fa==fb else 'FAIL',f'{w}x{h}',n,'pictures',f'speed {fa}/{fb}',str(bad[:2])[:900] if bad else '',p[:3] or '')
    sys.exit(total>0)
