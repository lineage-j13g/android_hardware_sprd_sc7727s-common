#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""encfail.py: a chip that fails now and then, odd sizes, and headers that a
real decoder has to accept (needs ffprobe)"""
import random,subprocess,sys
import ours
from encours import OpenEnc
ours.build(); bad=0
def ck(ok,what):
    global bad; bad+=not ok; print('PASS' if ok else 'FAIL',what)
e=OpenEnc(); ck(e.start(640,368)==0,'start'); rnd=random.Random(1); after=False; good=0
for i in range(300):
    e.vsp.fail=int(rnd.random()<.2); r,l=e.picture(0,rnd.randrange(16,41)); key=not e.vsp.r[0x103c]&7
    if after or i==0: good+=key
    good+=(r!=0)==(('done',) in l and e.vsp.r.get(0x1018)==1 and any(a==(0x1018,1) for a in l)); assert not e.on
    n=after or i==0; after=r!=0
    if not n: good+=not key
    good+=0
ck(e.vsp.problems==[],'only known registers'); ck(good==600,f'a key picture after each failure, and only then ({good})')
o=OpenEnc()
for w,h,want in((30,30,2),(33,64,2),(4096,64,2),(1920,1920,2),(32,32,0),(1920,1088,0),(1088,1920,0)): ck(o.start(w,h)==want,f'size {w}x{h}: {want}')
ck(OpenEnc(bytes(5)).start(320,240)==2,'without the program')
for w,h,rate,fps in((176,144,64000,15),(354,202,500000,30),(640,480,2000000,30),(1280,720,6000000,30),(1920,1080,20000000,30)):
    o.start(w,h,rate,fps,10); open('/tmp/h.264','wb').write(o.data(1)+b'\0\0\0\1\x65'+bytes([0x88,0x84,0,0x40]))
    t=subprocess.run('ffprobe -v error -show_entries stream=width,height,level,profile -of csv=p=0 /tmp/h.264',shell=True,capture_output=True,text=True).stdout.strip()
    ck(t.startswith(f'Constrained Baseline,{w},{h}'),f'{w}x{h}: {t}')
sys.exit(bad>0)
