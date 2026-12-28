#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""compare.py: the open GPS HAL against the closed one, with the same calls from
Android and the same messages from gpsd.  Three differences are on purpose: bytes
without a meaning in a position, the network state that the closed one forgets,
and a second 'session ends' at the end."""
import struct,sys
from bench import Gps; from ours import Ours; from message import *
D=lambda d: struct.unpack('<II',struct.pack('<d',d)); F=lambda f: struct.unpack('<I',struct.pack('<f',f))[0]
SIZES={'gps1':56,'gps2':8,'gps3':0x294,'gps-ni1':0x1120,'agps1':12}
class Side:
    def __init__(s,closed):
        s.closed=closed; g=s.g=(Gps if closed else Ours)(); s.ev=[]; g.handler=s.cb
        s.T=g.rd(g.callat(g.syms['gps_proxy_get_gps_interface']) if closed else g.callat(g.table()[1],g.table()[0]),10)
        cb=g.cbs('gps',9 if closed else 11); assert g.callat(s.T[1],cb)==0; s.ev.clear()
        if closed: s.inst=g.callat(g.syms['_ZN8broadcom10GpsiClient8InstanceEv'])
        s.X={}
        for n,k,c in (('gps-xtra',3,2),('agps',6,2),('gps-ni',3,2),('agps_ril',7,3)):
            e=g.callat(s.T[9],g.put(n.encode()+b'\0')); s.X[n]=g.rd(e,k); g.callat(s.X[n][1],g.put(b''.join(struct.pack('<I',g.stub(f'cb:{n}{i+1}')) for i in range(c))))
        g.sent.clear(); s.ev.clear()
        if not closed: s.connect(); g.sent.clear()
    def cb(s,n,R,S):
        g=s.g
        if n=='gps8': s.thread=(R[1],R[2]); return 1
        if n in SIZES:
            b=bytearray(g.u.mem_read(R[0],0x314 if n=='gps3' and s.closed else SIZES[n]))
            if n=='gps3' and s.closed:      # Samsung's own structure
                c=struct.unpack_from('<I',b,4)[0]; o=struct.pack('<II',0x294,c)+b''.join(struct.pack('<I',0)+bytes(b[8+24*i+4:8+24*i+20]) for i in range(32))+bytes(b[0x308:0x314]); b=bytearray(o)
            if n=='gps3':
                for i in range(32): b[8+20*i:12+20*i]=b'\0\0\0\0'
            if n in('agps1',): b[0:4]=b'\0'*4
            if n=='gps2': b[5:]=b''
            s.ev.append((n,bytes(b).hex())); return 0
        if n=='gps4': s.ev.append((n,R[0],R[1],g.cstr(R[2])[:R[3]],R[3])); return 0
        s.ev.append((n,R[0] if n in('gps5','agps_ril1','agps_ril2') else None)); return 0
    def connect(s,data=b''): s.g.feeddata=data; s.g.callat(*s.thread)
    def feed(s,cat,id,*p):
        g=s.g; b=i32(cat)+i32(id)+b''.join(p); b=pad(struct.pack('<I',len(b)+8))+b
        if not s.closed:
            g.sent.clear(); s.ev.clear(); s.connect(); k=len(g.sent); s.ev.clear(); g.sent.clear(); s.connect(b); g.sent[:k]=[]; return
        a=g.put(b); m=g.alloc(0x300); g.u.mem_write(m,b'\0'*0x300); w=lambda o,v: g.u.mem_write(m+o,struct.pack('<I',v))
        for o,v in((8,len(b)),(0xc,cat),(0x10,id),(0x214,a),(0x218,len(b)),(0x21c,len(b)),(0x220,40)): w(o,v)
        g.callat(g.syms['_ZN8broadcom10GpsiClient25%sERNS_18IpcIncomingMessageE'%('HandleGpsInterfaceMessage' if cat==1 else 'HandleGpsExtensionMessage')],s.inst,m)
    def take(s):
        r=([parse(b) for b in s.g.sent],s.ev[:]); s.g.sent.clear(); s.ev.clear(); return r
def pad(b): return b+b'\0'*(-len(b)%8)
def i32(v): return pad(struct.pack('<I',0x5245ff03))+pad(struct.pack('<i',v))
def num(v): return pad(struct.pack('<I',0x5245ff02))+struct.pack('<q',v)
def ptr(v): return pad(struct.pack('<I',0x5245ff06))+pad(struct.pack('<I',v))
def byt(b): return pad(struct.pack('<I',len(b)))+(pad(b) if b else b'')
def u32(v): return byt(struct.pack('<I',v))
def ext(d): return [num(-1),num(-1),ptr(0),u32(len(d))]+([byt(d)] if d else [])
def steps():
    t=1700000000123; tt=(t&0xffffffff,t>>32,123456,0); C=lambda s: lambda g: g.put(s.encode()+b'\0')
    def cell(ty): return lambda g: g.put(struct.pack('<HHHHHHHHI',ty,0,ty,216,30,0x1234,99,0x7777,0x12345678)+b'\0'*32) 
    def cell9(ty): return lambda g: g.put(struct.pack('<HHHHHHIHH',ty,0,ty,216,30,0x1234,0x12345678,0x1234,99)+b'\0'*32)
    loc=struct.pack('<IHxxdddfffxxxxq',0x38,0x1f,47.5,19.25,120.0,1.5,90.0,12.0,t)
    sv=struct.pack('<II',0x294,3)+b''.join(struct.pack('<Iifff',20,p,30.0+p,45.0,180.0) for p in (5,33,70))+b'\0'*20*29+struct.pack('<III',0x10,0x20,0x10)
    e=bytearray(0xb08); struct.pack_into('<h',e,0x2c,4)
    for i,(con,n,cn) in enumerate(((0,5,300),(5,7,310),(1,9,0),(3,1,200))): o=0x30+20*i; struct.pack_into('<BB',e,o+2,con,n); struct.pack_into('<h',e,o+8,cn)
    ni=struct.pack('<IiIIii',0x1120,9,1,3,30,2)+b'requestor'.ljust(0x1120-24,b'\0')
    T=lambda i,*a,st=(): ('T',i,a,st); X=lambda n,i,*a,st=(): (n,i,a,st)
    I=lambda *a: ('in',)+a
    yield from [('mode periodic',T(8,0,0,1000,0,st=(0,))),('mode single',T(8,1,1,1000,5,st=(7,))),('start',T(2)),('time',T(5,*tt,st=(50,))),('time too vague',T(5,*tt,st=(5000,))),
     ('location',T(6,*D(47.5),*D(19.25),st=(F(30.0),))),('delete all',T(7,0xffff)),('delete some',T(7,5)),
     ('xtra',X('gps-xtra',2,C('xtra data!'),10)),('open',X('agps',2,C('internet'))),('closed',X('agps',3)),('failed',X('agps',4)),('server',X('agps',5,1,C('supl.example.com'),7275)),
     ('ni respond',X('gps-ni',2,5,1)),('set id',X('agps_ril',3,1,C('id'))),('ni message',X('agps_ril',4,C('\1\5\1hallo'),8)),('network',X('agps_ril',5,1,1,0,C('wifi'))),('network off',X('agps_ril',5,0,0,0,0)),('available',X('agps_ril',6,1,C('apn'))),
     ('< location',I(1,0x100,byt(loc))),('< status',I(1,0x101,byt(struct.pack('<IHxx',8,3)))),('< satellites',I(1,0x102,byt(sv))),('< nmea',I(1,0x103,byt(struct.pack('<q',t)),num(5),byt(b'$GPGG'))),('< capabilities',I(1,0x104,u32(7))),('< need time',I(1,0x107)),('< need xtra',I(1,0x108)),
     ('< agps',I(1,0x109,byt(struct.pack('<IHHI',12,1,1,0x01020304)))),('< ni',I(1,0x10a,byt(ni))),('< need set id',I(1,0x10b,u32(1))),
     ('< extra need network',I(3,0xf,*ext(b''))),('< extra need time',I(3,0x11,*ext(b''))),('< extra ni message',I(3,0x12,*ext(b'\0\5\1hallo'))),('< extra ni',I(3,0x13,*ext(ni))),('< stay awake',I(3,0x21,*ext(b''))),('< may sleep',I(3,0x22,*ext(b''))),
     ('< extra satellites',I(3,0x10,*ext(bytes(e)))),('< satellites after it',I(1,0x102,byt(sv)))]
    for ty in(1,2,4):
        yield 'wait',None
        yield f'< need cell {ty}',I(1,0x10c,u32(1))
        yield f'cell {ty}',X('agps_ril',2,(cell(ty),cell9(ty)),20)
        yield 'wait',None
        yield f'< extra need cell {ty}',I(3,0x2a,*ext(b'\0\0\0\0'))
        yield f'cell {ty}, extra',X('agps_ril',2,(cell(ty),cell9(ty)),20)
    yield 'wait',None
    yield '< satellites, extra too old',I(1,0x102,byt(sv))
    yield 'stop',T(3)
    yield 'cleanup',T(4)
a,b=Side(1),Side(0); bad=0; n=0
for name,st in steps():
    r=[]
    for s in(a,b):
        if st is None: s.g.ms+=20000; continue
        if st[0]=='in': s.feed(*st[1:])
        else:
            tab=s.T if st[0]=='T' else s.X[st[0]]; f=lambda x: x[0 if s.closed else 1](s.g) if isinstance(x,tuple) else x(s.g) if callable(x) else x
            s.g.callat(tab[st[1]],*map(f,st[2]),stack=st[3])
        r.append(s.take())
    if not r: continue
    n+=1
    if r[0]!=r[1]: bad+=1
    print('same' if r[0]==r[1] else 'DIFFERENT',name)
    if r[0]!=r[1]: print('   closed',str(r[0])[:500]); print('   open  ',str(r[1])[:500])
print(n-bad,'of',n,'the same')
