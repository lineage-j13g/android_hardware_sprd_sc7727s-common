# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""The open encoder on the same model."""
import ctypes as C
import ours
from ours import *
from encchip import VspEnc
class OpenEnc:
    def __init__(s,program=bytes(3248)):
        s.l=l=C.CDLL(SO); l.encOpen.restype=C.c_void_p; l.encData.restype=C.c_size_t
        s.m=mmap.mmap(-1,SIZE); s.buf=(C.c_char*SIZE).from_buffer(s.m); s.vsp=VspEnc(); s.on=0; s.level=None
        def take(v): s.level=v; assert not s.on; s.on=1; s.vsp.log.append(('reset',)); return 1
        def give(): assert s.on; s.on=0
        f=dict(Calls._fields_)
        s.c=Calls(f['take'](take),f['give'](give),f['reset'](lambda:s.vsp.log.append(('reset',))),f['read'](lambda r:s.vsp.read(r)),f['write'](lambda r,v:s.vsp.write(r,v)),f['wait'](lambda:s.vsp.complete()),C.addressof(s.buf),BASE,SIZE)
        s.h=C.c_void_p(l.encOpen(C.byref(s.c),program,C.c_size_t(len(program))))
    def start(s,w,h,rate=1500000,fps=30,level=41): s.w,s.hh=w,h; return s.l.encStart(s.h,w,h,rate,fps<<16,level)
    def data(s,headers):
        p=C.POINTER(C.c_uint8)(); n=s.l.encData(s.h,headers,C.byref(p)); return bytes(p[:n])
    def picture(s,key,qp,stride=None):
        s.vsp.log=[]; src=BASE+SIZE-(8<<20); r=s.l.encPicture(s.h,src,src+(stride or s.w)*((s.hh+15)&~15),stride or s.w,key,qp); return r,s.vsp.log
