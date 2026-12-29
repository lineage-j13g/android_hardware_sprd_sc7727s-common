# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""Runs Spreadtrum's closed encoder on the model.  You need the file from the
firmware of your own phone (libomx_avcenc_hw_sprd.so in the folder $CLOSED)."""
import os,struct
import theirs
from theirs import *
from encchip import VspEnc
class ClosedEnc(Closed):
    def __init__(s,verbose=0):
        old,theirs.LIB=theirs.LIB,os.path.join(os.environ.get('CLOSED','.'),'libomx_avcenc_hw_sprd.so')
        try: Closed.__init__(s,verbose)
        finally: theirs.LIB=old
        s.vsp=VspEnc()
    def on_stub(s,uc,addr,size,ud):
        n=next(k for k,v in s.stubs.items() if v==addr)
        if n=='ioctl' and uc.reg_read(UC_ARM_REG_R1)&0xffff==0x6d02:
            uc.mem_write(uc.reg_read(UC_ARM_REG_R2),struct.pack('<I',2)); uc.reg_write(UC_ARM_REG_R0,0); return
        return Closed.on_stub(s,uc,addr,size,ud)
    def triple(s,size,dma): 
        a=s.dma(size) if dma else s.alloc(size); b=s.alloc(16); s.u.mem_write(b,struct.pack('<4I',a,a,size,0)); return b,a
    def start(s,w,h,cabac=0,rate=1500000,fps=30,gop=29,qp=(28,28),rc=1,swap=0,crop=0,prepend=0):
        s.h=s.alloc(64); s.w,s.hh=w,h
        b,_=s.triple(0x20000,0); r=s.call('H264EncPreInit',s.h,b); assert r==0,r
        e,s.extra=s.triple(0x10000+((w+15)&~15)*((h+15)&~15)*3,1); o,s.out=s.triple(1<<20,1)
        v=s.alloc(64); s.u.mem_write(v,struct.pack('<8I',0,w,h,0,swap,crop,cabac,0))
        r=s.call('H264EncInit',s.h,e,o,v); assert r==0,r
        c=s.alloc(64); s.u.mem_write(c,struct.pack('<12I',rc,rate,fps,gop,0,qp[0],qp[1],0,0,prepend,0,0))
        r=s.call('H264EncSetConf',s.h,c); assert r==0,r
        s.src=s.dma((w+15)*(h+15)*2); s.ip=s.alloc(128); s.op=s.alloc(64)
    def header(s,sps): s.vsp.log=[]; r=s.call('H264EncGenHeader',s.h,s.op,sps); return r,s.vsp.log
    def picture(s,key=0,rate=0,stride=None):
        s.vsp.log=[]
        s.u.mem_write(s.ip,struct.pack('<16I',0,0,0,s.src,s.src+((s.w+15)&~15)*((s.hh+15)&~15),0,key,0,0,0,stride or s.w,s.hh,0,0,rate,1 if rate else 0))
        s.u.mem_write(s.op,b'\0'*64); r=s.call('H264EncStrmEncode',s.h,s.ip,s.op); return r,s.vsp.log,s.rd(s.op,4)
