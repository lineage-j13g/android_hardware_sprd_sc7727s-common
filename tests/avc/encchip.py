# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""A model of the codec as seen by the driver of an encoder: it takes the bits
of the headers, pretends to encode and keeps a log of all register writes."""
class VspEnc:
    def __init__(s,picbits=8000):
        s.r={}; s.log=[]; s.problems=[]; s.bits=[]; s.pos=0; s.n=0; s.picbits=picbits; s.done=0; s.emulation=0; s.fail=0
    def read(s,o):
        if o in(0x0004,0x101c): return 0
        if o==0x100c: return 0x6 if s.done else 0
        if o==0x8014: return s.pos
        if o==0x8018: return 0x80000000
        if o==0x8020: return 1
        if o==0x802c: return s.emulation
        s.problems.append(('read',hex(o))); return s.r.get(o,0)
    def write(s,o,v):
        s.r[o]=v
        if o==0x800c:
            s.log.append(('bits',s.n,v&((1<<s.n)-1))); s.pos+=s.n
        elif o==0x8008 and v>>24: s.n=v>>24
        else:
            if o==0x8008 and v==4: s.pos=0
            if o==0x1008: s.done=0
            s.log.append((o,v))
    def complete(s):
        s.log.append(('go',s.pos)); s.done=1; s.pos+=s.picbits
        if s.fail: s.fail-=1; s.done=0; s.log.append(('done',)); return 0x20
        s.log.append(('done',)); return 2
