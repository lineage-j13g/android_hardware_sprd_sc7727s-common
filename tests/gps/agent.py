#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""agent.py: the open modem agent, built for the PC and on a pseudo terminal,
against the closed one"""
import os,pty,subprocess,sys,ctypes as C,time,threading,struct,tty
from bench import *
src=os.path.dirname(os.path.abspath(__file__))+'/../../gps/agps/agent.cpp'
os.makedirs('/tmp/ag/log',exist_ok=True); open('/tmp/ag/log/log.h','w').write('#include <stdio.h>\n#include <string.h>\n#define ALOGI(...) (printf(__VA_ARGS__),puts(""))\n#define ALOGW ALOGI\n#define ALOGE ALOGI\n')
m,sl=pty.openpty(); tty.setraw(m); dev=os.ttyname(sl)
subprocess.check_call(f"sed 's#/dev/stty_w21#{dev}#; s/kAnswerMs = 5000/kAnswerMs = 700/' {src} > /tmp/ag/a.cpp && g++ -std=c++14 -Wall -Wextra -fsanitize=undefined -fno-sanitize-recover -g -shared -fPIC -I/tmp/ag -o /tmp/ag/a.so /tmp/ag/a.cpp -lpthread",shell=True)
got=[]; ts=[C.CFUNCTYPE(C.c_int,C.c_int,C.c_int,C.c_int,C.POINTER(C.c_ubyte),C.c_int),C.CFUNCTYPE(C.c_int),C.CFUNCTYPE(C.c_int,C.c_int),C.CFUNCTYPE(C.c_int),C.CFUNCTYPE(C.c_int,C.c_short),C.CFUNCTYPE(C.c_int,C.c_int,C.c_int,C.c_int,C.c_int,C.c_int,C.POINTER(C.c_ubyte),C.c_int,C.c_int,C.POINTER(C.c_ubyte))]
def by(p,n): return bytes(p[:n]).hex()
fs=[ts[0](lambda a,b,c,d,n:(got.append(('dl',a,b,c,by(d,n),n)),1)[1]),ts[1](lambda:(got.append(('end',)),1)[1]),ts[2](lambda a:(got.append(('state',a)),1)[1]),ts[3](lambda:(got.append(('nilr',)),1)[1]),ts[4](lambda a:(got.append(('reset',a)),1)[1]),ts[5](lambda a,b,c,n,e,p,n2,e2,p2:(got.append(('mtlr',a,b,c,n,e,by(p,n),n2,e2,by(p2,n2))),1)[1])]
class CB(C.Structure): _fields_=[('size',C.c_uint32)]+[(f'f{i}',t) for i,t in enumerate(ts)]
class IF(C.Structure): _fields_=[('size',C.c_uint32),('init',C.CFUNCTYPE(C.c_int,C.POINTER(CB))),('un',C.CFUNCTYPE(C.c_int)),('ul',C.CFUNCTYPE(None,C.c_int,C.c_int,C.c_int,C.c_char_p,C.c_int)),('resp',C.CFUNCTYPE(None,C.c_ulong,C.c_int,C.c_ulong))]
l=C.CDLL('/tmp/ag/a.so'); l.get_agps_cp_interface.restype=C.POINTER(IF); I=l.get_agps_cp_interface().contents; cb=CB(C.sizeof(CB),*fs); assert I.init(C.byref(cb))==0
g=Gps(os.path.join(os.environ.get('CLOSED','.'),'libsprd_agps_agent.so')); t=g.rd(g.callat(g.syms['get_agps_cp_interface']),5); cg=[]
def h(n,R,S):
    b=lambda a,k: bytes(g.u.mem_read(a,k)).hex(); sg=lambda v: v-(1<<32) if v>>31 else v
    cg.append({'c1':lambda:('dl',sg(R[0]),sg(R[1]),sg(R[2]),b(R[3],S(0)),S(0)),'c2':lambda:('end',),'c3':lambda:('state',sg(R[0])),'c4':lambda:('nilr',),'c5':lambda:('reset',sg(R[0])),'c6':lambda:('mtlr',R[0],R[1],R[2],R[3],S(0),b(S(1),R[3]),S(2),S(3),b(S(4),S(2)))}[n]()); return 1
g.handler=h; atcs=g.syms['atcs']; print('closed init',g.callat(t[1],g.cbs('c',6)),g.sent); 
bad=0
def both(name,c,o):
    global bad; r='same' if c==o else 'DIFFERENT'; bad+=c!=o; print(r,name,'' if c==o else (c,o))
for line in ('+SPAGPSDL: 1,2,3,4,"0a0B0c0D"','+SPAGPSDL: 0,0,0,2,1234','+SPAGPSEND','+SPAGPSSTATE: 2','+SPAGPSNILR','+SPAGPSMTLR: 7,1,2,3,15,"616263",2,15,"4142"','+SPAGPSRESET: 1','+SPAGPSDL: 1,2','+OTHER: 1'):
    g.callat(BASE+0x1ebd,g.put(line.encode()+b'\0')); got.clear(); os.write(m,b'\r\n'+line.encode()+b'\r\n'); time.sleep(.15); both(line,cg[:],got[:]); cg.clear()
def answer(a):
    r=b''
    while not r.endswith(b'\r'): r+=os.read(m,1000)
    seen.append(r); a and os.write(m,a)
seen=[]
def ask(name,c,o,a=b'\r\nOK\r\n'):
    seen.clear(); got.clear(); cg.clear(); g.sent.clear(); w=lambda i,v: g.u.mem_write(atcs+4*i,struct.pack('<I',v))
    w(0,5); w(8,g.put(b'OK\0')); w(7,1); c()
    th=threading.Thread(target=answer,args=(a,)); th.start(); t0=time.time(); o(); d=time.time()-t0; th.join(); both(name,(b''.join(g.sent),cg[:]),(b''.join(seen),got[:])); return d
d=bytes([1,2,0xfe,255])
ask('uplink',lambda:g.callat(t[3],1,2,0,g.put(d),stack=(4,)),lambda:I.ul(1,2,0,d,4)); ask('last uplink',lambda:g.callat(t[3],1,2,1,g.put(d),stack=(4,)),lambda:I.ul(1,2,1,d,4))
ask('respond',lambda:g.callat(t[4],3,1,77),lambda:I.resp(3,1,77)); print('refused %.1f s'%ask('refused',lambda:g.callat(t[4],3,1,77),lambda:I.resp(3,1,77),b'\r\n+CME ERROR: 3\r\n'),'no answer %.1f s'%ask('no answer',lambda:g.callat(t[4],3,1,77),lambda:I.resp(3,1,77),b''))
print('BAD' if bad else 'all the same')
