#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""clicks.py FILE [PART.png]: what the microphone heard of "haltest clicks FILE"
(48000 Hz, 16 bits, one channel): start, length and holes of each sound"""
import sys
import numpy as np
RATE=48000; x=np.fromfile(sys.argv[1],'<i2').astype(float); n=len(x)
def band(f):                                    # loudness around f, every ms
    t=np.arange(n)/RATE; s=x*np.exp(-2j*np.pi*f*t); w=96; c=np.concatenate([[0],np.cumsum(s)])
    a=np.abs(c[w:]-c[:-w])/w*2; return a[::48]
for name,f,least in(('1000 Hz',1000,8),('3000 Hz',3000,2)):
    e=band(f); quiet=np.median(e); top=e.max(); limit=max(quiet*4,top/5); on=e>limit
    ev=[]; i=0
    while i<len(on):
        if on[i]:
            j=i; gap=0
            while j<len(on) and gap<8: gap=0 if on[j] else gap+1; j+=1
            j-=gap; ev.append((i,j)); i=j+8
        else: i+=1
    print(f'{name}: silence {quiet:.0f}, loudest {top:.0f}')
    for a,b in ev:
        if b-a<least: continue
        inside=e[a+3:max(b-3,a+4)]; print(f'  {a/1000:7.3f} s  {b-a:5d} ms  loud {np.median(inside):6.0f}  weakest {inside.min()/np.median(inside)*100:4.0f} %  holes {int((inside<np.median(inside)/2).sum())} ms')
print(f'highest sample {np.abs(x).max():.0f}, {int((np.abs(x)>32000).sum())} cut off')
