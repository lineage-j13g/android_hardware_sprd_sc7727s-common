#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""compare.py FILE.264...: what the closed and the open decoder tell the chip,
slice by slice.  The folder $CLOSED holds the closed library."""
import sys,glob,os,time
from collections import Counter
from theirs import *; from streams import *; import ours
REFS=[(0x1880,0x1900,0x1980),(0x18c0,0x1940,0x19c0)]
class View:
    """state of the registers at each start, with names instead of addresses"""
    def __init__(s): s.st={}; s.serial={}; s.n=-1; s.slotof={}; s.mvof={}; s.bad=[]
    def slices(s,log):
        out=[]; ops=[]
        for a in log:
            if a[0]=='go': out.append(s.snap(a[1],ops)); ops=[]
            elif a[0]=='reset': pass                     # edges.py looks at these
            elif a[0]=='done': ops.append(a)
            elif isinstance(a[0],int): s.st[a[0]]=a[1]; ops.append(a)
            else: ops.append(a)
        return out,ops
    def snap(s,pos,ops):
        st=s.st; w=dict(a for a in ops if isinstance(a[0],int)); d={'pos':pos}
        if 0x180c in w: s.n+=1; s.serial[st[0x1800]]=s.n; s.mvof[s.n]=st[0x1808]
        d['first']=0x180c in w; d['cur']=s.serial.get(st[0x1800]); d['uv']=st[0x1804]-st[0x1800]
        if s.mvof.get(d['cur'])!=st[0x1808]: s.bad.append('mv cur')
        for l in(0,1):
            have=st[0x104c]>>(20+5*l)&31; names=[]
            slots=[st[0x1068+12*l+4*(i//5)]>>(6*(i%5))&63 for i in range(15)]+[sum((st[0x1068+12*l+4*i]>>30)<<(2*i) for i in range(3))]
            for i in range(16):
                y,uv,mv=(st[r+4*i] for r in REFS[l]); n=s.serial.get(y)
                if i<have and (uv-y!=d['uv'] or s.mvof.get(n)!=mv): s.bad.append(('ref',l,i))
                if i<have: names.append((n,slots[i]!=63))
                
                if i<have: 
                    k=(n,st[0x1200+64*l+4*i]); 
                    if s.slotof.setdefault(k,slots[i])!=slots[i]: s.bad.append(('slot moved',k))
            u=[x for x in slots[:have]]; 
            d[f'refs{l}']=tuple(names); d[f'same{l}']=tuple(u.index(x) for x in u); d[f'beyond{l}']=not st[0x103c]&7 or tuple(s.serial.get(st[REFS[l][0]+4*i])==d['cur'] for i in range(have,16))
        t=st[0x103c]&7; tools=st[0x1048]
        for r,v in st.items():
            if r in(0x1018,0x1800,0x1804,0x1808,0x180c,0x1060,0x1064) or 0x1880<=r<0x1a00 or 0x1068<=r<0x1080: continue
            if 0x1288<=r<0x1388:
                if not(tools>>15&1): continue           # nobody looks at them
                if t==2 and tools>>17&3==2: continue    # implicit: the chip makes them
                l=(r-0x1288)//128; i=(r-0x1288)%128//8
                if i>=(st[0x104c]>>(20+5*l)&31): continue
            if 0x1400<=r<0x1600 and not st[0x1044]>>29&1: continue
            if 0x1200<=r<0x1280 and (r-0x1200)%64//4>=(st[0x104c]>>(20+5*((r-0x1200)//64))&31): continue
            if 0x1a00<=r<0x2200 and not tools>>14&1: continue
            if r==0x1280 and t==0: continue
            if r==0x1284 and not tools>>15&1: continue
            d[hex(r)]=v
        d['reader']=tuple(a for a in ops if a[0] in('len','off','op'))
        return d
def pair(path,limit=10**9,show=3):
    c=Closed(); c.sc=b'\0\0\1'; c.start(); o=ours.Open(); a=run(c,path,limit); b=run(o,path,limit); o.drain(); va,vb=View(),View()
    n=same=0; diffs=Counter(); ex=[]
    for i,(x,y) in enumerate(zip(a,b)):
        sa,ea=va.slices(x[2]); sb,eb=vb.slices(y[2])
        if (x[1]==0)!=(y[1]==0): diffs[f'result type {x[0]}: {x[1]} / {y[1]}']+=1
        if len(sa)!=len(sb): diffs[f'slices {len(sa)}/{len(sb)}']+=1; continue
        for p,q in zip(sa,sb):
            n+=1; k=[z for z in sorted(set(p)|set(q)) if p.get(z)!=q.get(z)]
            if k:
                for z in k: diffs[z]+=1
                if len(ex)<show: ex.append((i,x[0],[(z,p.get(z),q.get(z)) for z in k][:6]))
            else: same+=1
        if sa and ea!=eb: diffs['after']+=1; len(ex)<show and ex.append(('after',ea,eb))
    return dict(n=n,same=same,diffs=diffs,ex=ex,bad=(va.bad[:3],vb.bad[:3]),problems=o.vsp.problems[:3],c=c,o=o,pics=(va.n+1,vb.n+1))
if __name__=='__main__':
    ours.build()
    for f in sys.argv[1:]:
        t0=time.time()
        try: r=pair(f)
        except Exception as e: print(os.path.basename(f),'EXC',repr(e)[:200],flush=True); continue
        print(os.path.basename(f),r['same'],'/',r['n'],'pics',r['pics'],'shown',len(r['c'].shown),len(r['o'].shown),dict(r['diffs']) if r['diffs'] else '',r['bad'] if any(r['bad']) else '',r['problems'] or '',round(time.time()-t0,1),flush=True)
        for e in r['ex']: print('    ',str(e)[:420])
