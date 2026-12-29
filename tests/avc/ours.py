# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""The open decoder on the same model."""
import ctypes as C, glob, os, subprocess, mmap
from chip import *
HERE=os.path.dirname(os.path.abspath(__file__)); SO=os.environ.get('SHIM','/tmp/libavcshim.so')
def build(flags=()):
    subprocess.check_call(['g++','-std=c++14','-Wall','-Wextra','-g','-O1','-shared','-fPIC',*flags,'-o',SO,HERE+'/shim.cpp']+glob.glob(HERE+'/../../omx/avc/*.cpp'))
class Calls(C.Structure):
    _fields_=[('take',C.CFUNCTYPE(C.c_int,C.c_uint)),('give',C.CFUNCTYPE(None)),('reset',C.CFUNCTYPE(None)),('read',C.CFUNCTYPE(C.c_uint32,C.c_uint32)),('write',C.CFUNCTYPE(None,C.c_uint32,C.c_uint32)),('wait',C.CFUNCTYPE(C.c_int)),('memory',C.c_void_p),('base',C.c_uint32),('size',C.c_uint32)]
class Pic(C.Structure): _fields_=[(n,C.c_uint32) for n in('address','number','damaged','w','h','cl','ct','cw','ch')]+[('time',C.c_uint64)]
SIZE=192<<20; BASE=0x80000000
class Open:
    def __init__(s,vsp=Vsp):
        s.l=l=C.CDLL(SO); l.shimOpen.restype=C.c_void_p
        s.m=mmap.mmap(-1,SIZE); s.buf=(C.c_char*SIZE).from_buffer(s.m)
        s.vsp=vsp(lambda a,n: s.m[a-BASE:a-BASE+n]); s.level=None; s.on=0
        def take(v): s.level=v; assert not s.on; s.on=1; s.vsp.log.append(('reset',)); return 1
        def give(): assert s.on; s.on=0
        def wait():
            r=s.vsp.complete(); s.vsp.log.append(('done',)); return r
        f=dict((n,t) for n,t in Calls._fields_)
        s.c=Calls(f['take'](take),f['give'](give),f['reset'](lambda:s.vsp.log.append(('reset',))),f['read'](lambda r:s.vsp.read(r)),f['write'](lambda r,v:s.vsp.write(r,v)),f['wait'](wait),C.addressof(s.buf),BASE,SIZE)
        s.h=C.c_void_p(l.shimOpen(C.byref(s.c))); s.shown=[]; s.cur=0; s.pics={}
    def pull(s):
        p=Pic()
        while s.l.shimNext(s.h,C.byref(p)): s.shown.append((p.address,p.number,p.time)); s.last={n:getattr(p,n) for n,_ in Pic._fields_}
    def unit(s,nal,needkey=0,t=0):
        r=s.l.shimDecode(s.h,bytes(nal),C.c_size_t(len(nal)),C.c_uint64(t)); s.pull(); return r
    def rest(s): s.l.shimRest(s.h)
    def drain(s): s.l.shimDrain(s.h); s.pull()
