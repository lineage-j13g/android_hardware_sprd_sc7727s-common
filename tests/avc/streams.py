# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""Feeds a decoder with the units of a file"""
from chip import *
def geometry(sps):
    b=Bits(deemu(sps[1:])[0]); prof=b.u(8); b.u(16); b.ue()
    if prof in(100,118,128,110,122,244):
        b.ue(); b.ue(); b.ue(); b.u(1)
        if b.u(1):
            for i in range(8):
                if b.u(1):
                    last=nx=8
                    for j in range(16 if i<6 else 64):
                        if nx: nx=(last+b.se()+256)%256
                        last=nx or last
    b.ue(); t=b.ue()
    if t==0: b.ue()
    elif t==1:
        b.u(1); b.se(); b.se()
        for i in range(b.ue()): b.se()
    b.ue(); b.u(1); w=b.ue()+1; h=b.ue()+1; f=b.u(1); return w,h*(2-f)
def firstmbs(us):
    """for each slice: first MB of the next slice of the same picture"""
    out={}; idx=[i for i,u in enumerate(us) if u[0]&31 in(1,5)]
    fm={i:Bits(deemu(us[i][1:20])[0]).ue() for i in idx}
    for a,b in zip(idx,idx[1:]+[None]): out[a]=fm[b] if b is not None and fm[b]>fm[a] else None
    return out
def run(dec,path,limit=10**9):
    us=[u for u in units(open(path,'rb').read()) if u[0]&31 not in(6,9)][:limit]; nx=firstmbs(us); geo=[None]; res=[]
    for i,u in enumerate(us):
        t=u[0]&31
        if t==7: geo[0]=geometry(u)
        dec.vsp.pic=lambda i=i: (*geo[0],nx.get(i)); dec.vsp.log=[]
        r=dec.unit(u,t=i*1000); res.append((t,r,dec.vsp.log,dec.cur))
    return res
