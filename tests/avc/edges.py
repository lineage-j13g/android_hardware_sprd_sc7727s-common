#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""edges.py FILE.264...: what happens to the chip between the slices of a picture.
Gives whole pictures to both decoders, like Android does, and compares the order
of starts, waits and resets.  A reset between two slices spoils the edge.  The
folder $CLOSED holds the closed library; without it only ours is checked."""
import os,sys
from streams import *
import ours
def pictures(us):
    out=[]; cur=[]; had=False
    for u in us:
        t=u[0]&31; first=t in(1,5) and Bits(deemu(u[1:20])[0]).ue()==0
        if cur and had and (first or t in(7,8)): out.append(cur); cur=[]; had=False
        cur.append(u); had|=t in(1,5)
    return out+[cur]
def flow(dec,path,whole):
    us=[u for u in units(open(path,'rb').read()) if u[0]&31 not in(6,9)]; nx=firstmbs(us); pos=0; res=[]; geo=None
    slices=[i for i,u in enumerate(us) if u[0]&31 in(1,5)]; at=[0]
    def pic():
        i=slices[at[0]]; at[0]+=1; return (*geo,nx.get(i))
    dec.vsp.pic=pic
    for n,p in enumerate(pictures(us)):
        for u in p:
            if u[0]&31==7: geo=geometry(u)
        dec.vsp.log=[]
        if whole:
            for u in [u for u in p if u[0]&31 in(7,8)]: dec.unit(u)
            dec.vsp.log=[]; dec.unit(b'\0\0\1'.join(u for u in p if u[0]&31 in(1,5)))
        else:
            for u in p: dec.unit(u)
            dec.rest()
        res.append(''.join({'go':'G','done':'D','reset':'R'}.get(a[0],'') for a in dec.vsp.log))
    return res
if __name__=='__main__':
    ours.build(); bad=0
    for f in sys.argv[1:]:
        a=flow(ours.Open(),f,False); most=max(x.count('G') for x in a); want=all(x=='R'+'GD'*x.count('G')+'R' for x in a)
        text='no closed one to compare'
        if os.path.exists(os.path.join(os.environ.get('CLOSED','.'),'libomx_avcdec_hw_sprd.so')):
            from theirs import Closed
            c=Closed(); c.sc=b'\0\0\1'; c.start(); b=flow(c,f,True); same=sum(x==y for x,y in zip(a,b)); text=f'{same} of {len(b)} pictures like the closed one'
            if same!=len(b): want=False; text+=' '+str([(i,x,y) for i,(x,y) in enumerate(zip(a,b)) if x!=y][:2])
        bad+=not want; print('PASS' if want else 'FAIL',os.path.basename(f),f'up to {most} slices,',text)
    sys.exit(bad>0)
