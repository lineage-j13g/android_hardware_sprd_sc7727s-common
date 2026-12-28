#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""damage.py: a part of a picture that is lost has to look like the picture before"""
import os
import clip
import ours
from streams import *


class Paint(Vsp):
    """paints every decoded macroblock with the number of its picture"""
    fails = None

    def complete(s):
        w, h = s.r[0x1024] & 255, s.r[0x1024] >> 8
        first, last = s.r[0x1044] >> 16 & 0x1fff, w * h - 1
        s.count = getattr(s, 'count', -1) + (first == 0)
        s.r['raw'] = 0
        if s.count == s.fails:
            last, s.r['raw'] = w * 5 + 3, 0x10      # an error in the sixth row
        s.last = (last % w, last // w)
        y, uv = (s.r[r] << 3 for r in (0x1800, 0x1804))
        for mb in range(first, last + 1):
            x, r = mb % w * 16, mb // w
            for i in range(16):
                s.put(y + (r * 16 + i) * w * 16 + x, bytes([s.count]) * 16)
            for i in range(8):
                s.put(uv + (r * 8 + i) * w * 16 + x, bytes([100 + s.count]) * 16)
        return 4


ours.build()
stream, _ = clip.make()
W, H = clip.W, clip.H
o = ours.Open(Paint)
o.vsp.fails = 3                                     # a P picture; the one before it is 1
def put(a, d): o.m[a - ours.BASE:a - ours.BASE + len(d)] = d
o.vsp.put = put
got = {}
real = o.pull
def pull():
    n = len(o.shown)
    real()
    for a, number, _ in o.shown[n:]:
        got[number] = bytes(o.m[a - ours.BASE:a - ours.BASE + W * H * 384])
o.pull = pull
for i, u in enumerate(units(stream)[:14]):
    o.unit(u, t=i)
o.drain()
bad = 0
for number, d in sorted(got.items()):
    for mb in range(W * H):
        lost = number == 3 and mb >= W * 5 + 3
        want = 1 if lost else number
        x, r = mb % W * 16, mb // W
        for i in range(16):
            a = (r * 16 + i) * W * 16 + x
            bad += d[a:a + 16] != bytes([want]) * 16
        for i in range(8):
            a = (H * 16 + r * 8 + i) * W * 16 + x
            bad += d[a:a + 16] != bytes([100 + want]) * 16
print('PASS' if len(got) > 8 and not bad else 'FAIL', len(got), 'pictures', bad, 'wrong rows')
raise SystemExit(bool(bad))
