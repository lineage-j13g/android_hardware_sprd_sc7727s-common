# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""Runs a closed ARM library without its phone: which bytes does it send, which
callbacks does it make?  Needs the Python packages unicorn and pyelftools, and
the library from the firmware of your own phone in the folder $CLOSED."""
import os,struct,sys
from unicorn import *; from unicorn.arm_const import *
from elftools.elf.elffile import ELFFile
LIB=os.path.join(os.environ.get('CLOSED','.'),'gps.default.so')
BASE=0x10000000; HEAP=0x20000000; STACK=0x30000000; STUB=0x40000000
class Gps:
    def __init__(s,lib=LIB,verbose=0):
        u=s.u=Uc(UC_ARCH_ARM,UC_MODE_ARM); s.v=verbose
        u.mem_map(BASE,0x400000); u.mem_map(HEAP,0x1000000); u.mem_map(STACK,0x100000); u.mem_map(STUB,0x10000)
        u.reg_write(UC_ARM_REG_C1_C0_2,0xf<<20); u.reg_write(UC_ARM_REG_FPEXC,0x40000000)
        s.heap=HEAP+64; s.stubs={}; s.byaddr={}; s.syms={}; s.sent=[]; s.calls=[]; s.logs=[]; s.threads=[]; s.ms=1000000
        u.mem_write(HEAP,struct.pack('<I',0x1234)); s.load(lib)
        u.hook_add(UC_HOOK_CODE,s.on_stub,begin=STUB,end=STUB+0xffff)
        for n in('_ZN8broadcom12IpcNamedPipe9WriteDataEPKvj','_ZN8broadcom20IpcPipeTransportBase9WriteDataEPKvj'):
            if n in s.syms: a=s.syms[n]&~1; u.hook_add(UC_HOOK_CODE,s.on_write,begin=a,end=a)
        for a in s.inits: s.callat(a)
    def stub(s,n):
        if n not in s.stubs: a=STUB+4*len(s.stubs); s.stubs[n]=a; s.byaddr[a]=n; s.u.mem_write(a,b'\x1e\xff\x2f\xe1')
        return s.stubs[n]
    def load(s,lib):
        e=ELFFile(open(lib,'rb'))
        for p in e.iter_segments():
            if p['p_type']=='PT_LOAD': s.u.mem_write(BASE+p['p_vaddr'],p.data())
        ds=e.get_section_by_name('.dynsym')
        for y in ds.iter_symbols():
            if y['st_shndx']!='SHN_UNDEF': s.syms[y.name]=BASE+y['st_value']
        for sec in('.rel.dyn','.rel.plt'):
            for r in e.get_section_by_name(sec).iter_relocations():
                a=BASE+r['r_offset']; t=r['r_info_type']; y=ds.get_symbol(r['r_info_sym'])
                add=struct.unpack('<I',s.u.mem_read(a,4))[0] if t in(23,2) else 0
                if t==23: v=add+BASE
                elif y['st_shndx']!='SHN_UNDEF': v=BASE+y['st_value']+(add if t==2 else 0)
                elif y.name=='_ctype_':
                    tb=s.put(bytes([0]+[8 if c in b' \t\n\r\x0b\x0c' else 0 for c in range(256)])); v=s.put(struct.pack('<I',tb))
                elif y.name in('__stack_chk_guard','__sF'): v=HEAP
                else: v=s.stub(y.name)
                s.u.mem_write(a,struct.pack('<I',v))
        s.inits=[]
        i=e.get_section_by_name('.init_array')
        if i: s.inits=[x for x in struct.unpack(f'<{i["sh_size"]//4}I',s.u.mem_read(BASE+i['sh_addr'],i['sh_size'])) if x not in(0,0xffffffff)]
    def alloc(s,n): a=(s.heap+15)&~15; s.heap=a+n; return a
    def put(s,b): a=s.alloc(len(b)+16); s.u.mem_write(a,bytes(b)); return a
    def rd(s,a,n=1): v=struct.unpack(f'<{n}I',s.u.mem_read(a,4*n)); return v[0] if n==1 else v
    def cstr(s,a):
        b=b''
        while a:
            c=bytes(s.u.mem_read(a,1)); a+=1
            if c==b'\0': break
            b+=c
        return b.decode('latin1')
    def ret(s,r=0,r1=None):
        s.u.reg_write(UC_ARM_REG_R0,r&0xffffffff)
        if r1 is not None: s.u.reg_write(UC_ARM_REG_R1,r1&0xffffffff)
    def on_write(s,uc,addr,size,ud):
        a,n=uc.reg_read(UC_ARM_REG_R1),uc.reg_read(UC_ARM_REG_R2); s.sent.append(bytes(uc.mem_read(a,n))); s.ret(0); uc.reg_write(UC_ARM_REG_PC,uc.reg_read(UC_ARM_REG_LR))
    def on_stub(s,uc,addr,size,ud):
        n=s.byaddr[addr]; R=[uc.reg_read(UC_ARM_REG_R0+i) for i in range(4)]; sp=uc.reg_read(UC_ARM_REG_SP); r=0; r1=None
        S=lambda i: s.rd(sp+4*i)
        if n in('memcpy','__aeabi_memcpy','__memcpy_chk'):
            if R[2]: uc.mem_write(R[0],bytes(uc.mem_read(R[1],R[2])))
            r=R[0]
        elif n=='memset':
            if R[2]: uc.mem_write(R[0],bytes([R[1]&255])*R[2])
            r=R[0]
        elif n in('malloc','_Znwj'): r=s.alloc(R[0])
        elif n=='_ZNSt12__node_alloc11_M_allocateERj': r=s.alloc(s.rd(R[0]))
        elif n in('strcpy','__strcpy_chk'): b=s.cstr(R[1]).encode('latin1'); uc.mem_write(R[0],b+b'\0'); r=R[0]
        elif n=='strncpy': b=s.cstr(R[1]).encode('latin1')[:R[2]]; uc.mem_write(R[0],b+b'\0'*(R[2]-len(b))); r=R[0]
        elif n=='strlen': r=len(s.cstr(R[0]))
        elif n=='strnlen': r=min(R[1],len(s.cstr(R[0])))
        elif n in('strcmp','strcasecmp'): a,b=s.cstr(R[0]),s.cstr(R[1]); r=(a>b)-(a<b)
        elif n=='strdup': r=s.put(s.cstr(R[0]).encode('latin1')+b'\0')
        elif n=='strncmp': a,b=s.cstr(R[0])[:R[2]],s.cstr(R[1])[:R[2]]; r=(a>b)-(a<b)
        elif n in('isatty',): r=0
        elif n=='_ZN7android15elapsedRealtimeEv': r,r1=s.ms,0
        elif n=='clock_gettime': uc.mem_write(R[1],struct.pack('<II',s.ms//1000,s.ms%1000*1000000))
        elif n=='gettimeofday': uc.mem_write(R[0],struct.pack('<II',1700000000,0))
        elif n=='__aeabi_idiv': a,b=[x-(1<<32) if x>>31 else x for x in R[:2]]; r=int(a/b)
        elif n=='__aeabi_uidiv': r=R[0]//R[1]
        elif n=='__aeabi_uidivmod': r,r1=divmod(R[0],R[1])
        elif n=='__aeabi_idivmod': a,b=[x-(1<<32) if x>>31 else x for x in R[:2]]; q=int(a/b); r,r1=q,a-q*b
        elif n=='__aeabi_ldivmod':
            a=R[0]|R[1]<<32; b=R[2]|R[3]<<32; q=a//b; m=a%b; r,r1=q&0xffffffff,q>>32; uc.reg_write(UC_ARM_REG_R2,m&0xffffffff); uc.reg_write(UC_ARM_REG_R3,m>>32)
        elif n=='__cxa_guard_acquire': r=0 if uc.mem_read(R[0],1)[0]&1 else 1
        elif n=='__cxa_guard_release': uc.mem_write(R[0],b'\1')
        elif n=='pipe': uc.mem_write(R[0],struct.pack('<II',50,51))
        elif n=='pthread_create': s.threads.append((R[2],R[3])); uc.mem_write(R[0],struct.pack('<I',77))
        elif n=='pthread_self': r=77
        elif n=='__errno': r=HEAP+8
        elif n in('fopen',): r=0
        elif n=='__open_2': r=5
        elif n=='strtol':
            import re as _r; m=_r.match(r'\s*-?\d+',s.cstr(R[0])); r=int(m[0]) if m else 0
        elif n=='strsep':
            a=s.rd(R[0]); d=s.cstr(R[1]); r=a
            if a:
                p=a
                while (c:=bytes(uc.mem_read(p,1)))!=b'\0' and c.decode('latin1') not in d: p+=1
                if c!=b'\0': uc.mem_write(p,b'\0'); uc.mem_write(R[0],struct.pack('<I',p+1))
                else: uc.mem_write(R[0],b'\0'*4)
        elif n in('socket','connect'): r=-1
        elif n in('snprintf','vsnprintf','__sprintf_chk','sprintf','__android_log_print','__android_log_vprint'):
            r=s.printf(n,R,S)
        elif n=='write': s.sent.append(bytes(uc.mem_read(R[1],R[2]))); r=R[2]
        elif n.startswith('cb:'):
            s.calls.append((n[3:],R+[S(i) for i in range(6)])); h=getattr(s,'handler',None); r=h(n[3:],R,S) if h else 0
        elif n.startswith('pthread') or n in('__cxa_atexit','__aeabi_atexit','__cxa_finalize','fcntl','close','usleep','sleep','free','_ZdlPv','_ZNSt12__node_alloc13_M_deallocateEPvj','localtime','abort','fclose','time','strerror','ioctl'):
            if n=='abort': raise Exception('abort')
            if n=='pthread_cond_timedwait_monotonic_np': r=0
        else: raise Exception('stub '+n+' '+str([hex(x) for x in R]))
        s.ret(r or 0,r1)
    def fmt(s,f,args):
        out='';import re; i=0; k=0
        for m in re.finditer(r'%[-+ #0-9.*]*(?:hh|h|ll|l|z)?([a-zA-Z%])',f):
            out+=f[i:m.start()]; i=m.end(); c=m[1]; spec=m[0].replace('ll','').replace('l','').replace('hh','').replace('h','').replace('z','')
            if c=='%': out+='%'; continue
            if 'll' in m[0] or c in'fge': k+=k%2+0 if (k+args.off)%2 else 0; lo,hi=args(k),args(k+1); k+=2; v=lo|hi<<32; v=struct.unpack('<d',struct.pack('<Q',v))[0] if c in'fge' else v
            else: v=args(k); k+=1
            if c in'di' and v>>31 and v<1<<32: v-=1<<32
            if c=='s': v=s.cstr(v) if v else '(null)'
            if c=='p': v=hex(v); spec='%s'
            if c=='c': v=chr(v&255)
            out+=(spec.replace('u','d') if c=='u' else spec)%v
        return out+f[i:]
    def printf(s,n,R,S):
        first={'snprintf':2,'__sprintf_chk':3,'sprintf':1,'__android_log_print':2}.get(n)
        if first is None:
            fmt=s.cstr(R[2]); s.logs.append(fmt.strip()); 
            if s.v: print('LOG',fmt.strip()[:150])
            if n=='vsnprintf' and R[1]: s.u.mem_write(R[0],b'\0')
            return 0
        class A:
            off=first+1
            def __call__(z,k): j=first+1+k; return R[j] if j<4 else S(j-4)
        t=s.fmt(s.cstr(R[first]),A())
        if n=='__android_log_print': s.logs.append(t.strip()); s.v and print('LOG',t.strip()[:200]); return 0
        s.u.mem_write(R[0],t.encode('latin1')+b'\0'); return len(t)
    def callat(s,f,*a,stack=()):
        u=s.u; sp=STACK+0xf0000-4*len(stack); sp&=~7
        for i,v in enumerate(a[:4]): u.reg_write(UC_ARM_REG_R0+i,v&0xffffffff)
        if stack: u.mem_write(sp,struct.pack(f'<{len(stack)}I',*[x&0xffffffff for x in stack]))
        u.reg_write(UC_ARM_REG_SP,sp); ret=s.stub('ret'); u.reg_write(UC_ARM_REG_LR,ret); u.emu_start(f,ret,count=20000000); r=u.reg_read(UC_ARM_REG_R0); return r-(1<<32) if r>>31 else r
    def cbs(s,name,n,size=None): 
        return s.put(struct.pack('<I',size or 4*n+4)+b''.join(struct.pack('<I',s.stub(f'cb:{name}{i+1}')) for i in range(n)))
