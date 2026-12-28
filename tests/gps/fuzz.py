#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""fuzz.py SEED COUNT: damaged messages from gpsd.  The open HAL must neither crash
nor read where nothing is."""
import random,sys,io,contextlib
with contextlib.redirect_stdout(io.StringIO()): import compare as c
from compare import *
s=c.b; R=random.Random(int(sys.argv[1])); n=int(sys.argv[2]); msgs=[]
for name,st in steps():
    if st and st[0]=='in': _,cat,id,*p=st; b=i32(cat)+i32(id)+b''.join(p); msgs.append(pad(struct.pack('<I',len(b)+8))+b)
got=0
for k in range(n):
    b=bytearray(R.choice(msgs)+(R.choice(msgs) if R.random()<.3 else b''))
    for _ in range(R.randrange(1,4)):
        x=R.random()
        if x<.5: b[min(len(b)-1,int(R.expovariate(1/30)))]=R.choice([0,1,255,R.randrange(256)])
        elif x<.7: b=b[:R.randrange(1,len(b)+1)]
        elif x<.9: struct.pack_into('<I',b,R.randrange(max(1,len(b)//8))*8 if len(b)>=8 else 0,R.choice([0,8,0xffffffff,0x80000000,0x7ffffff8,1<<20,R.getrandbits(32)])) if len(b)>=8 else None
        else: b+=bytes(R.randrange(256) for _ in range(R.randrange(40)))
    s.g.heap=max(s.g.heap,0); s.connect(bytes(b)); got+=len(s.ev); s.ev.clear(); s.g.sent.clear()
    if s.g.heap>0x20f00000: s.g.heap=0x20800000
print('ok',n,'damaged streams,',got,'callbacks')
