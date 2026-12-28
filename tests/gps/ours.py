# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""The open HAL in the same bench.  "mmma hardware/sprd/sc7727s-common/gps/hal"
builds gps.sc8830.test.so; $HAL says where it is."""
from bench import *
LIB2=os.environ.get('HAL','gps.sc8830.test.so')
class Ours(Gps):
    feeddata=b''; reading=0
    def __init__(s,lib=LIB2,verbose=0): s.fds={}; super().__init__(lib,verbose)
    def on_stub(s,uc,addr,size,ud):
        n=s.byaddr[addr]; R=[uc.reg_read(UC_ARM_REG_R0+i) for i in range(4)]; sp=uc.reg_read(UC_ARM_REG_SP)
        if n in('mknod','mkfifo','chmod','signal','mknodat','__fcntl64','fcntl64','sleep','flockfile','__aeabi_memclr'): s.ret(0)
        elif n in('__aeabi_memclr','__aeabi_memclr4','__aeabi_memclr8'):
            if R[1]: uc.mem_write(R[0],b'\0'*R[1])
        elif n in('__aeabi_memmove','memmove','__aeabi_memcpy4','__aeabi_memcpy8'):
            if R[2]: uc.mem_write(R[0],bytes(uc.mem_read(R[1],R[2])))
            s.ret(R[0])
        elif n in('__aeabi_memset','__aeabi_memset4','__aeabi_memset8'):
            if R[1]: uc.mem_write(R[0],bytes([R[2]&255])*R[1])
        elif n in('open','__open_2'): s.ret(60 if 'to_gpsd' in s.cstr(R[0]) else 61)
        elif n in('read','__read_chk'):
            d=s.feeddata[:R[2]]; s.feeddata=s.feeddata[R[2]:]
            if not d: uc.emu_stop(); return
            uc.mem_write(R[1],d); s.ret(len(d))
        elif n=='memcmp': a,b=(bytes(uc.mem_read(x,R[2])) for x in R[:2]); s.ret((a>b)-(a<b))
        elif n in('strlcpy','__strlcpy_chk'): b=s.cstr(R[1]).encode('latin1'); b2=b[:R[2]-1]; uc.mem_write(R[0],b2+b'\0'); s.ret(len(b))
        elif n=='memchr':
            d=bytes(uc.mem_read(R[0],R[2])); i=d.find(R[1]&255); s.ret(R[0]+i if i>=0 else 0)
        elif n=='pthread_once' or n=='posix_memalign' or n=='abort' or n=='__stack_chk_fail': raise Exception(n)
        else: super().on_stub(uc,addr,size,ud)
    def table(s):
        h=s.syms['HMI']; m=s.rd(h+20); d=s.alloc(4); assert s.callat(s.rd(m),h,s.put(b'gps\0'),d)==0; dev=s.rd(d); f=s.rd(dev+0x40)
        return dev,f
