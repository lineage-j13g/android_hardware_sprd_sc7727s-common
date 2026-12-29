# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""Runs Spreadtrum's closed decoder on the model.  You need the file from the
firmware of your own phone (libomx_avcdec_hw_sprd.so in the folder $CLOSED) and the Python packages
unicorn and pyelftools."""
import os,struct,sys
from unicorn import *; from unicorn.arm_const import *
from elftools.elf.elffile import ELFFile
from chip import *
LIB=os.path.join(os.environ.get('CLOSED','.'),'libomx_avcdec_hw_sprd.so')
BASE=0x10000000; HEAP=0x20000000; STACK=0x30000000; STUB=0x40000000; IO=0x50000000; DMA=0x80000000
class Closed:
    def __init__(s,verbose=0):
        u=s.u=Uc(UC_ARCH_ARM,UC_MODE_ARM); s.verbose=verbose
        u.mem_map(BASE,0x100000); u.mem_map(HEAP,0x2000000); u.mem_map(STACK,0x100000); u.mem_map(STUB,0x10000); u.mem_map(DMA,0xc000000)
        u.reg_write(UC_ARM_REG_C1_C0_2,0xf<<20); u.reg_write(UC_ARM_REG_FPEXC,0x40000000)
        s.heap=HEAP; s.stubs={}; s.syms={}
        s.vsp=Vsp(lambda a,n: bytes(u.mem_read(a,n)))
        u.mmio_map(IO,0xa000,lambda uc,o,sz,d: s.vsp.read(o),None,lambda uc,o,sz,v,d: s.vsp.write(o,v),None)
        s.load(); u.hook_add(UC_HOOK_CODE,s.on_stub,begin=STUB,end=STUB+0xffff)
        s.freq=None; s.dmaptr=DMA; s.logs=[]
    def stub(s,name):
        if name not in s.stubs:
            a=STUB+4*len(s.stubs); s.stubs[name]=a; s.u.mem_write(a,b'\x1e\xff\x2f\xe1')
        return s.stubs[name]
    def load(s):
        e=ELFFile(open(LIB,'rb'))
        for p in e.iter_segments():
            if p['p_type']=='PT_LOAD': s.u.mem_write(BASE+p['p_vaddr'],p.data())
        ds=e.get_section_by_name('.dynsym'); s.guard=HEAP; s.u.mem_write(HEAP,struct.pack('<I',0x1234)); s.heap+=64
        for y in ds.iter_symbols():
            if y['st_shndx']!='SHN_UNDEF': s.syms[y.name]=BASE+y['st_value']
        for sec in('.rel.dyn','.rel.plt'):
            for r in e.get_section_by_name(sec).iter_relocations():
                a=BASE+r['r_offset']; t=r['r_info_type']; y=ds.get_symbol(r['r_info_sym'])
                if t==23: v=struct.unpack('<I',s.u.mem_read(a,4))[0]+BASE
                elif y['st_shndx']!='SHN_UNDEF': v=BASE+y['st_value']
                elif y.name in('__stack_chk_guard','stderr'): v=s.guard
                else: v=s.stub(y.name)
                s.u.mem_write(a,struct.pack('<I',v))
    def alloc(s,n): a=(s.heap+15)&~15; s.heap=a+n; return a
    def dma(s,n): a=(s.dmaptr+0xfff)&~0xfff; s.dmaptr=a+n; assert s.dmaptr<DMA+0xc000000; return a
    def rd(s,a,n=1): v=struct.unpack(f'<{n}I',s.u.mem_read(a,4*n)); return v[0] if n==1 else v
    def cstr(s,a):
        b=b''
        while True:
            c=bytes(s.u.mem_read(a,1)); a+=1
            if c==b'\0': return b.decode('latin1')
            b+=c
    def on_stub(s,uc,addr,size,ud):
        n=next(k for k,v in s.stubs.items() if v==addr); R=[uc.reg_read(UC_ARM_REG_R0+i) for i in range(4)]; r=0
        if n in('memcpy','__aeabi_memcpy'):
            if R[2]: uc.mem_write(R[0],bytes(uc.mem_read(R[1],R[2])))
            r=R[0]
        elif n=='memset':
            if R[2]: uc.mem_write(R[0],bytes([R[1]&255])*R[2])
            r=R[0]
        elif n=='__aeabi_memset':
            if R[1]: uc.mem_write(R[0],bytes([R[2]&255])*R[1])
        elif n=='open': r=7
        elif n=='mmap': r=IO
        elif n=='ioctl':
            c=R[1]&0xffff
            if c==0x6d07: uc.mem_write(R[2],struct.pack('<I',s.vsp.complete())); s.vsp.log.append(('done',))
            elif c==0x6d08: s.vsp.log.append(('reset',))
            elif c==0x6d01: s.freq=s.rd(R[2])
            elif c in(0x6d02,0x6d09): uc.mem_write(R[2],struct.pack('<I',0))
        elif n=='property_get': uc.mem_write(R[1],b'0\0'); r=1
        elif n=='strcmp': r=0 if s.cstr(R[0])==s.cstr(R[1]) else 1
        elif n=='__snprintf_chk': uc.mem_write(R[0],b'\0')
        elif n=='__android_log_vprint':
            s.logs.append((R[0],s.cstr(R[2])))
            if s.verbose and R[0]>=5: print('log',R[0],s.cstr(R[2]).strip())
        elif n.startswith('cb_'): r=getattr(s,n)(*R)
        elif n in('usleep','close','munmap','__cxa_atexit','getenv'): r=0
        elif n in('memcpy',): pass
        else: raise Exception('stub '+n)
        uc.reg_write(UC_ARM_REG_R0,r&0xffffffff)
    def call(s,name,*a):
        u=s.u; sp=STACK+0xf0000
        for i,v in enumerate(a[:4]): u.reg_write(UC_ARM_REG_R0+i,v&0xffffffff)
        st=a[4:]
        if st: u.mem_write(sp,struct.pack(f'<{len(st)}I',*[x&0xffffffff for x in st]))
        u.reg_write(UC_ARM_REG_SP,sp); ret=s.stub('ret'); u.reg_write(UC_ARM_REG_LR,ret)
        f=s.syms[name] if isinstance(name,str) else name
        u.emu_start(f,ret); r=u.reg_read(UC_ARM_REG_R0); return r-(1<<32) if r>>31 else r
    # ---- client
    def cb_hold(s,user,pic,*_): s.pics[pic]['holds']+=1 if pic else 0; return 0
    def cb_drop(s,user,pic,*_):
        if pic: s.pics[pic]['holds']-=1
        return 0
    def cb_mem(s,user,size,*_):
        s.memsize=size; a=s.dma(size); b=s.alloc(120); s.u.mem_write(b,struct.pack('<6I',0,0,0,0,0,0)+struct.pack('<6I',a,a,size,0,0,0))
        s.pending=b
        # nested call: H264DecMemInit is small enough to do its work here
        h=s.rd(s.h); al=(8-a%8)%8
        s.u.mem_write(h+0x90,struct.pack('<4I',0,size-al,a+al,a+al)); return 0
    def cb_info(s,user,size,addr,*_):
        a=s.dma(size); s.infosize=size; s.u.mem_write(addr,struct.pack('<I',a)); return 0
    sc=b'\0\0\0\1'
    def start(s):
        s.h=s.alloc(64); s.u.mem_write(s.h,struct.pack('<6I',0,1,s.stub('cb_hold'),s.stub('cb_drop'),s.stub('cb_mem'),s.stub('cb_info')))
        m=s.alloc(1<<20); b=s.alloc(24); s.u.mem_write(b,struct.pack('<6I',m,0,1<<20,0,0,0))
        f=s.alloc(28); s.u.mem_write(f,struct.pack('<7I',4,0,0,0,0,0,2)); s.pics={0:{'holds':0}}
        r=s.call('H264DecInit',s.h,b,f); assert r==0,r
        s.stream=s.dma(4<<20); s.inp=s.alloc(256); s.outp=s.alloc(64); s.id=0; s.picsize=4096; s.shown=[]
    def freepic(s):
        for k,p in s.pics.items():
            if k and p['holds']<=0 and p['size']>=s.picsize: p['holds']=0; return k
        k=len(s.pics)+100; s.pics[k]={'holds':0,'addr':s.dma(s.picsize),'size':s.picsize}; assert len(s.pics)<60; return k
    def unit(s,nal,needkey=0,t=0):
        d=s.sc+nal; s.u.mem_write(s.stream,d); k=s.freepic(); p=s.pics[k]; s.cur=k
        s.u.mem_write(s.inp,struct.pack('<5I',s.stream,s.stream,len(d),0,needkey)+b'\0'*4+struct.pack('<QII',t,1,0)+b'\0'*120); s.u.mem_write(s.outp,b'\0'*64)
        s.call('H264Dec_SetCurRecPic',s.h,p['addr'],p['addr'],k,s.id); s.id+=1
        r=s.call('H264DecDecode',s.h,s.inp,s.outp)
        o=s.rd(s.outp,16)
        if o[8] and o[10]: s.shown.append((o[10],o[12],o[6]))
        if nal[0]&31==7 and r==0:
            i=s.alloc(56); 
            if s.call('H264DecGetInfo',s.h,i)==0:
                v=s.rd(i,14); s.info=v; n=v[1]*v[2]*3//2
                if n!=s.picsize: s.picsize=n
        return r
