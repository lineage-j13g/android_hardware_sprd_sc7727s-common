#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""
Writes a small H.264 clip that needs no real decoding: macroblocks are either
sent as plain samples or skipped.  That is all that the codec of the emulator
(hw/misc/sprd_vsp.c in qemu-j13g) can do, and still it needs the headers, the
reference pictures, their order and all addresses to be right.

    clip.py FILE.264 [FILE.yuv]
"""
import random
import sys

W, H = 20, 15           # macroblocks


class Bits:
    def __init__(self):
        self.s = []

    def u(self, n, v):
        self.s.append(format(v, '0%db' % n) if n else '')

    def ue(self, v):
        b = bin(v + 1)[2:]
        self.s.append('0' * (len(b) - 1) + b)

    def se(self, v):
        self.ue(2 * v - 1 if v > 0 else -2 * v)

    def align(self):
        n = sum(map(len, self.s)) % 8
        self.s.append('0' * (-n % 8))

    def raw(self, data):
        self.align()
        self.s.append(''.join(format(b, '08b') for b in data))

    def unit(self, head):
        self.s.append('1')
        self.align()
        s = ''.join(self.s)
        out, zeros = bytearray(), 0
        for b in bytes([head]) + int(s, 2).to_bytes(len(s) // 8, 'big'):
            if zeros >= 2 and b <= 3:
                out.append(3)
                zeros = 0
            out.append(b)
            zeros = zeros + 1 if b == 0 else 0
        return b'\0\0\0\1' + bytes(out)


def parameters():
    s = Bits()
    s.u(8, 77), s.u(8, 0), s.u(8, 30), s.ue(0)
    s.ue(0), s.ue(0), s.ue(4)                   # 4 bits frame number, 8 bits order
    s.ue(3), s.u(1, 0), s.ue(W - 1), s.ue(H - 1), s.u(1, 1), s.u(1, 1)
    s.u(1, 0), s.u(1, 1)
    s.u(6, 0), s.u(1, 0), s.u(1, 0), s.u(1, 1)  # no VUI but the limits for pictures
    s.u(1, 1), s.ue(0), s.ue(0), s.ue(16), s.ue(16), s.ue(1), s.ue(3)
    p = Bits()
    p.ue(0), p.ue(0), p.u(1, 0), p.u(1, 0), p.ue(0), p.ue(0), p.ue(0)
    p.u(1, 0), p.u(2, 0), p.se(0), p.se(0), p.se(0), p.u(1, 1), p.u(1, 0), p.u(1, 0)
    return s.unit(0x67) + p.unit(0x68)


def slice_(kind, number, order, ref, blocks, picture):
    """blocks: the macroblocks that are sent, the others are skipped"""
    b = Bits()
    b.ue(0), b.ue({'P': 5, 'B': 6, 'I': 7}[kind]), b.ue(0), b.u(4, number)
    if kind == 'I':
        b.ue(0)
    b.u(8, order)
    if kind == 'B':
        b.u(1, 1)                               # spatial
    if kind != 'I':
        b.u(1, 0)
        b.u(1, 0)
    if kind == 'B':
        b.u(1, 0)
    if ref:
        b.u(1, 0)
        if kind == 'I':
            b.u(1, 0)
    b.se(0), b.ue(1)                            # no deblocking
    skipped = 0
    for i in range(W * H):
        if kind != 'I' and i not in blocks:
            skipped += 1
            continue
        if kind != 'I':
            b.ue(skipped)
            skipped = 0
        b.ue({'I': 25, 'P': 30, 'B': 48}[kind])
        b.raw(picture.block(i))
    if skipped:
        b.ue(skipped)
    return b.unit({'I': 0x65, 'P': 0x41, 'B': 0x01}[kind])


class Picture:
    def __init__(self, data=None):
        self.d = data or bytearray(W * H * 384)

    def rows(self, i):
        x, y, w = i % W, i // W, W * 16
        for r in range(16):
            yield (y * 16 + r) * w + x * 16, 16
        for plane in range(2):
            for r in range(8):
                yield w * H * 16 + plane * w * H * 4 + (y * 8 + r) * w // 2 + x * 8, 8

    def block(self, i):
        return b''.join(bytes(self.d[a:a + n]) for a, n in self.rows(i))

    def draw(self, i, rnd):
        for a, n in self.rows(i):
            base = rnd.randrange(16, 200)
            self.d[a:a + n] = bytes(base + rnd.randrange(4) * k % 40 for k in range(n))


def make():
    rnd = random.Random(1)
    stream, shown = b'', []
    for _ in range(2):
        stream += parameters()
        last = Picture()
        for i in range(W * H):
            last.draw(i, rnd)
        stream += slice_('I', 0, 0, True, None, last)
        shown.append(last)
        for g in range(1, 6):
            next_ = Picture(bytearray(last.d))
            some = set(rnd.sample(range(W * H), 40))
            for i in some:
                next_.draw(i, rnd)
            stream += slice_('P', g, 4 * g, True, some, next_)
            middle = Picture(bytearray((a + b + 1) >> 1 for a, b in zip(last.d, next_.d)))
            some = set(rnd.sample(range(W * H), 5))
            for i in some:
                middle.draw(i, rnd)
            stream += slice_('B', g + 1, 4 * g - 2, False, some, middle)
            shown += [middle, next_]
            last = next_
    return stream, b''.join(bytes(p.d) for p in shown)


if __name__ == '__main__':
    stream, pictures = make()
    open(sys.argv[1], 'wb').write(stream)
    if len(sys.argv) > 2:
        open(sys.argv[2], 'wb').write(pictures)
