#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""patch.py OLD.fw NEW.hex ROUNDS [SEED]: runs both programs for the SR541's own
processor with the same random memory.  They have to leave the same memory
behind, call the same functions of the ROM with the same values, and touch the
chip's registers in the same order.  Needs the Python package unicorn.

A program can be a .fw (it is found in there), a .hex or the plain bytes.  The
old .fw is in the history of the phone's vendor tree, commit bb0ed4d.  Nothing
is known about the ROM but what its functions are called with: the ones that
calculate do so here too, the others change some of the memory at random."""
import math, random, struct, sys
from unicorn import *
from unicorn.arm_const import *

BASE, SIZE, RAM, RAMSIZE = 0x20003a00, 2036, 0x20000000, 0x8000
HOOKS = {0x2000055c: 'weigh', 0x20002d0c: 'focus_step', 0x20002cc8: 'search_step', 0x20002d00: 'each_frame', 0x2000058c: 'flicker_step',
         0x20000578: 'brightness', 0x20001c7c: 'read_gains', 0x20001ce0: 'set_gains', 0x20001c9c: 'share_gains', 0x20002cac: 'window_begins',
         0x20002ca0: 'focus_reset', 0x20002c9c: 'focus_begin'}
MASK = 0xffffffff
# functions that calculate: number of arguments; the others do something: how many arguments matter
MATH = {0xdaf0: 2, 0xe7a0: 1, 0xe7a8: 2, 0xe56c: 2, 0xea48: 2, 0xe968: 2, 0xeb50: 2, 0xe718: 1}
DO = {0xc084: 0, 0xc08e: 0, 0xc704: 1, 0x7fc4: 0, 0x3f4e: 0, 0x7352: 0, 0x7204: 0, 0x6fee: 0}
# through pointers in memory
VIA = {0x20002c9c + 0x14: (0x9000, 0), 0x20002c9c + 0x18: (0x9010, 0), 0x20002c9c + 0x1c: (0x9020, 0), 0x20002c9c + 0x34: (0x9030, 0),
       0x20001cdc + 0x0c: (0x9040, 1), 0x20001cdc + 0x18: (0x9050, 2)}
DO.update({a: n for a, n in VIA.values()})
F = lambda x: struct.unpack('<f', struct.pack('<I', x & MASK))[0]
def B(x):
    try: return struct.unpack('<I', struct.pack('<f', x))[0]
    except OverflowError: return 0xff800000 if x < 0 else 0x7f800000
def math_(f, a, b):
    if f == 0xdaf0: return (a // b, a % b) if b else (0, a)
    if f == 0xe7a0: return B(float(a)), None
    x, y = F(a), F(b)
    try:
        if f == 0xe7a8: return B(math.ldexp(x, b - (1 << 32) if b >> 31 else b)), None
        if f == 0xe56c: return B(x / y), None
        if f == 0xea48: return B(x * y), None
        if f == 0xe968: return B(x + y), None
        if f == 0xeb50: return B(x - y), None
        if x != x or x < 0: return 0, None
        return min(MASK, int(x)), None
    except (OverflowError, ZeroDivisionError): return 0x7f800000, None

def load(path):
    b = open(path, 'rb').read()
    if path.endswith('.hex'): return bytes.fromhex(''.join(l.split('#')[0] for l in b.decode().split('\n')))
    if b[:4] != b'YSN1': return b
    n, = struct.unpack_from('<I', b, 16); page = 0; code = b''      # the first mode
    for r, v in struct.iter_unpack('<HH', b[20:20 + 4 * n]):
        if r == 0xffff: page = v
        elif page == 0x20 and r == 0x3a00 + len(code) and len(code) < SIZE: code += struct.pack('>H', v)
    return code

class Bench:
    def __init__(s, code):
        u = s.u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        u.mem_map(0, 0x10000); u.mem_map(RAM, RAMSIZE)
        u.mem_write(0, b'\x70\x47' * 0x8000)            # bx lr
        for b, n in ((0x40000000, 0x12000), (0x42090000, 0x1000), (0x42190000, 0x1000)):
            u.mmio_map(b, n, s.rd, b, s.wr, b)
        u.hook_add(UC_HOOK_CODE, s.rom, begin=0, end=0xffff)
        s.seen = set(); u.hook_add(UC_HOOK_BLOCK, lambda uc, a, n, d: s.seen.add(a), begin=RAM, end=RAM + RAMSIZE)
        s.code = code + bytes(SIZE - len(code)); s.start()
    def start(s):
        s.reset(bytes(RAMSIZE), 0); s.run(BASE | 1)
        s.entry = {n: struct.unpack('<I', s.u.mem_read(a, 4))[0] for a, n in HOOKS.items()}
        assert all(BASE < e < BASE + SIZE for e in s.entry.values()), s.entry
        s.touched = {i for i in range(0, 0x3a00, 4) if any(s.u.mem_read(RAM + i, 4))}
    def reset(s, ram, seed):
        s.log = []; s.seed = seed; s.n = 0; s.regs = {}
        s.u.mem_write(RAM, ram); s.u.mem_write(BASE, s.code)
    def rnd(s, *k): return random.Random(repr((s.seed,) + k))
    def rd(s, uc, o, n, b):
        a = b + o; v = s.regs.get(a)
        if v is None: v = s.rnd('reg', a, len(s.log)).choice([0, 1, 0x7f, 0xff, 0x100, 0x1234, 0xffff, s.rnd('r', a).getrandbits(8 * n)]) & ((1 << 8 * n) - 1)
        s.log.append(('read', hex(a), n)); return v
    def wr(s, uc, o, n, v, b):
        a = b + o; s.log.append(('write', hex(a), n, v))
        if a >> 12 != 0x40011: s.regs[a] = v
    def rom(s, uc, a, n, d):
        r = [uc.reg_read(UC_ARM_REG_R0 + i) for i in range(4)]
        if a == 0xe94e:                                 # switch: a byte table follows the call
            lr = uc.reg_read(UC_ARM_REG_LR) & ~1; n = uc.mem_read(lr, 1)[0]
            uc.reg_write(UC_ARM_REG_LR, lr + 1 + 2 * uc.mem_read(lr + 1 + min(r[3], n), 1)[0]); return
        if a in MATH:
            q, m = math_(a, r[0], r[1]); s.log.append(('call', hex(a), r[:MATH[a]]))
            uc.reg_write(UC_ARM_REG_R0, q & MASK); uc.reg_write(UC_ARM_REG_R1, m & MASK if m is not None else 0xdead0001)
            uc.reg_write(UC_ARM_REG_R2, 0xdead0002); uc.reg_write(UC_ARM_REG_R3, 0xdead0003); return
        if a not in DO: raise Exception(f'ROM {a:#x}?')
        s.log.append(('call', hex(a), r[:DO[a]])); R = s.rnd('do', len(s.log))
        for x in R.sample(FIELDS, R.randrange(0, 8)): uc.mem_write(x, bytes([R.choice(BYTES + [R.randrange(256)])]))
        for i in range(4): uc.reg_write(UC_ARM_REG_R0 + i, 0xdead0000 + i)
    def run(s, f):
        u = s.u
        for i in range(4): u.reg_write(UC_ARM_REG_R0 + i, 0xbad00000 + i)
        for i in range(4, 8): u.reg_write(UC_ARM_REG_R0 + i, 0x5a5a0000 + i)
        u.reg_write(UC_ARM_REG_SP, RAM + RAMSIZE - 16); u.reg_write(UC_ARM_REG_LR, 0xf001)
        u.emu_start(f, 0xf000, count=2000000)
        assert u.reg_read(UC_ARM_REG_PC) == 0xf000, 'does not return'
        assert u.reg_read(UC_ARM_REG_SP) == RAM + RAMSIZE - 16 and all(u.reg_read(UC_ARM_REG_R0 + i) == 0x5a5a0000 + i for i in range(4, 8)), 'registers are not kept'
        return bytes(u.mem_read(RAM, 0x3a00)), s.log
BYTES = [0, 1, 2, 3, 4, 6, 8, 0x10, 0x18, 0x40, 0x7f, 0x80, 0x81, 0xff]
FIELDS = [a for lo, hi in ((0x0094, 0x98), (0xb8, 0xb9), (0x1ea, 0x1eb), (0x2e0, 0x33c), (0x380, 0x3c0), (0x436, 0x438), (0x5b0, 0x6a0), (0x7b0, 0x7d0), (0xcc0, 0xcc2),
          (0xdb0, 0xddc), (0x1270, 0x1290), (0x1ba0, 0x1c5c), (0x2c00, 0x2c80)) for a in range(RAM + lo, RAM + hi)] + [RAM + 0x1c]
def memory(R):
    m = bytearray(R.getrandbits(8) for _ in range(RAMSIZE))
    for a in FIELDS:
        if R.random() < .6: m[a - RAM] = R.choice(BYTES)
    w8 = lambda a, v: m.__setitem__(a - RAM, v & 255); w16 = lambda a, v: struct.pack_into('<H', m, a - RAM, v & 0xffff); w32 = lambda a, v: struct.pack_into('<I', m, a - RAM, v & MASK)
    r16 = lambda a: struct.unpack_from('<H', m, a - RAM)[0]
    c = R.random
    w8(0x200003b2, R.randrange(17)); w8(0x200003b3, R.randrange(17))
    if c() < .7: w8(0x200005b0, R.choice([0x81, 0x99, 0x9b, 1])); w8(0x200000b8, 0x80); w8(0x2000069b, R.randrange(4))
    if c() < .6: w8(0x20000688, R.choice([0, 6, 12]))
    w8(0x200005b2, R.randrange(8)); w8(0x200005b3, R.randrange(5))
    if c() < .5: w8(0x200005ba, R.choice([12, 13, 40, 200])); w8(0x200005bc, 0)
    if c() < .3: w16(0x20000626, m[0x5c8]); w8(0x200005b3, 3)
    if c() < .5: w32(0x20000664, R.randrange(0x10000)); w32(0x2000065c, R.randrange(1, 0x10000))
    if c() < .8: w8(0x20002c0a, R.choice([8, 0x88, 0xff, 0x0c]))
    if c() < .3: w16(0x200005c2, r16(0x200005c6))
    if c() < .3: w16(0x20000634, r16(0x200005c6))
    if c() < .3: w16(0x20000632, r16(0x200005c6) + R.choice([-1, 0, 1]))
    if c() < .5: w16(0x200005d4, R.choice([0x40, 0, 0x4000, 0x4041]))
    for i in range(0x24, 0x74, 4):
        if c() < .4: w32(0x20002c00 + i, 0)
    if c() < .5: w16(0x20001280, r16(0x20001282) + R.choice([-1, 0, 1]))
    if c() < .5: w8(0x200002e5, 0xff)
    if c() < .5: w8(0x200002e6, 8)
    a = R.randrange(1 << 12)
    for i, x in enumerate((0x20000dd0, 0x20000dd4, 0x20000dd8, 0x20000dbc)): w32(x, a + R.randrange(-3, 4))
    for x in (0x20001c48, 0x20001c4c, 0x20001c50, 0x20001c18):
        if c() < .85: w32(x, B(R.choice([1.0, .5, 2.0, 0.0, R.uniform(0, 16), R.uniform(0, 300)])))
    if c() < .6: w32(0x20001c54, 5 + a); w32(0x20000320, 5 + a); w8(0x20001c14, R.choice([200, 255, 80])); w8(0x20001bbc, R.randrange(90))
    if c() < .6: w8(0x20001be6, R.choice([255, 254, 100, 40])); w8(0x20001be7, R.choice([0, 32, 60, 120]))
    if c() < .7: m[0x1bc2:0x1bc6] = struct.pack('>HH', R.choice([0x400, 0x200, 0x110]), R.choice([0x100, 0x120, 0x80]))
    if c() < .5: w8(0x2000032a, R.randrange(1, 255)); w8(0x200002e8, R.randrange(1, 255))
    for a, (f, _) in VIA.items(): w32(a, f | 1)
    return bytes(m)
if __name__ == '__main__':
    old, new = (Bench(load(f)) for f in sys.argv[1:3])
    print('pointers', 'the same' if old.touched == new.touched else 'DIFFERENT'); bad = old.touched != new.touched
    rounds, seed = int(sys.argv[3]), int(sys.argv[4]) if len(sys.argv) > 4 else 1
    for name in HOOKS.values():
        differ = 0
        for i in range(rounds):
            R = random.Random(f'{seed} {name} {i}'); m = memory(R); r = []
            for b in (old, new): b.reset(m, (seed, name, i)); r.append(b.run(b.entry[name]))
            if r[0] != r[1]:
                differ += 1
                if differ <= 2:
                    (a, la), (b, lb) = r; k = next((j for j, (x, y) in enumerate(zip(la, lb)) if x != y), min(len(la), len(lb)))
                    print(name, i, 'memory', [(hex(RAM + j), a[j], b[j]) for j in range(len(a)) if a[j] != b[j]][:8], 'log', k, la[max(0, k - 1):k + 3], lb[max(0, k - 1):k + 3])
        bad += differ; print('same' if not differ else 'DIFFERENT', name, rounds - differ, 'of', rounds)
    for n, b in (('old', old), ('new', new)): print(n, len(b.seen), 'blocks run')
    sys.exit(bool(bad))
