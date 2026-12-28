# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""A model of the codec as seen by its driver: it reads bits like the chip does,
pretends to decode slices and keeps a log of all register writes."""
import struct
def deemu(b):
    out=bytearray(); z=0; n=0
    for x in b:
        if z>=2 and x==3: z=0; n+=1; continue
        out.append(x); z=z+1 if x==0 else 0
    return bytes(out),n
class Bits:
    def __init__(s,b): s.v=int.from_bytes(b,'big'); s.n=len(b)*8; s.p=0
    def show(s,n):
        if n==0: return 0
        sh=s.n-s.p-n
        return ((s.v>>sh) if sh>=0 else (s.v<<-sh))&((1<<n)-1)
    def u(s,n): r=s.show(n); s.p+=n; return r
    def ue(s):
        z=0
        while s.p<s.n and not s.u(1): z+=1
        return (1<<z)-1+s.u(z)
    def se(s): k=s.ue(); return (k+1)//2 if k&1 else -(k//2)
class Vsp:
    def __init__(s,readmem):
        s.mem=readmem; s.r={}; s.log=[]; s.bits=None; s.nextmb=None; s.off=0; s.found=0; s.last=(0,0); s.res=0; s.err=0; s.w=1; s.stat=2; s.problems=[]; s.decoding=False
        s.fail=0
    def read(s,o):
        if o==0x0004: return 0
        if o==0x101c: return 0
        if o==0x100c: return s.r.get('raw',0)
        if o==0x1100: return s.last[0]<<8|s.last[1]
        if o==0x8018: return 0x60000c
        if o==0x801c: return 4 if s.found else 0
        if o==0x8020: return 1
        if o==0x8034: return s.f34
        if o==0x8038: return s.f38
        if o==0x802c: return s.f2c
        if o==0x8010: return s.res
        if o==0x8014: return s.bits.p
        if o==0x8024: return 0
        if o==0x8028: return s.res&0xffffffff
        s.problems.append(('read',hex(o))); return s.r.get(o,0)
    def write(s,o,v):
        s.r[o]=v
        if o<0x8000: s.log.append((o,v)); return
        if o==0x8000 and v>>31:
            a=s.r[0x1060]<<3; off=s.r[0x8004]&0x3fffffff; n=v&0x7fffffff
            if s.r[0x8004]&0x40000000:
                d=s.mem(a+off,n-off); i=d.find(b'\0\0\1')
                s.found=1; nal=d if i<0 else d[:i]; s.f34=len(d) if i<0 else i+3
                p,e=deemu(nal); s.f38=len(p); s.f2c=e
            elif s.r[0x8004]>>31:
                d=s.mem(a+off,max(0,n-off)); s.raw=d; s.bits=Bits(deemu(d)[0])
            s.log.append(('len',n)); s.log.append(('off',s.r[0x8004]))
        elif o==0x8004:
            if v==0: s.found=0
        elif o==0x8008:
            n=v>>24
            if n==0:
                if v&0xff==8: s.bits.p=(s.bits.p+7)//8*8
                elif v not in(4,6): s.problems.append(('op',hex(v)))
                s.log.append(('op',v))
            else:
                s.res=s.bits.show(n)
                if v&1: s.bits.p+=n
        elif o==0x8024:
            s.res=s.bits.ue() if v==1 else s.bits.se()
        else: s.problems.append(('write',hex(o),hex(v)))
    def complete(s):
        s.log.append(('go',s.bits.p))
        w,h,nx=s.pic(); l=(w*h if nx is None else nx)-1
        s.last=(l%w,l//w)
        if s.fail:
            s.fail-=1; s.r['raw']=0x10; return 0x10
        s.r['raw']=0
        return 4 if l==w*h-1 else 2
def units(d):
    i=d.find(b'\0\0\1'); out=[]
    while i>=0:
        j=d.find(b'\0\0\1',i+3); e=len(d) if j<0 else j
        n=d[i+3:e]
        if j>=0:
            n=n[:-1] if n.endswith(b'\0') else n
        out.append(bytes(n)); i=j
    return [u for u in out if u]
